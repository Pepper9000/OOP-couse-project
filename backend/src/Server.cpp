#include "Server.h"
#include "ClothingFactory.h"
#include "GeminiService.h"
#include "JsonSerialization.h"
#include "RecommendationEngine.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace smartwardrobe {

namespace {

constexpr std::size_t kMaxHttpBodyBytes = 11 * 1024 * 1024; // 11 MB HTTP body limit (accommodates atomic create/edit with front+back 5 MB images or 5 MB base64 uploads)

bool fileExists(const std::string& path) {
    std::ifstream f(path.c_str());
    return f.good();
}

std::string readFileContent(const std::string& path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!in.is_open()) return "";
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool waitForSocketRead(SOCKET s, long timeoutSec, long timeoutUsec = 0) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    timeval tv;
    tv.tv_sec = timeoutSec;
    tv.tv_usec = timeoutUsec;
    int res = select(0, &fds, nullptr, nullptr, &tv);
    return res > 0 && FD_ISSET(s, &fds);
}

std::string buildHttpResponse(int statusCode, const std::string& statusText,
                              const std::string& contentType, const std::string& body,
                              const std::string& extraHeaders = "") {
    std::ostringstream res;
    res << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n";
    res << "Content-Type: " << contentType << "\r\n";
    res << "Content-Length: " << body.size() << "\r\n";
    res << "Access-Control-Allow-Origin: *\r\n";
    res << "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n";
    res << "Access-Control-Allow-Headers: Content-Type, Authorization, X-Requested-With\r\n";
    if (!extraHeaders.empty()) {
        res << extraHeaders;
    }
    res << "Connection: close\r\n\r\n";
    res << body;
    return res.str();
}

std::string buildJsonResponse(int statusCode, const std::string& statusText, const nlohmann::json& j) {
    return buildHttpResponse(statusCode, statusText, "application/json; charset=utf-8", j.dump());
}

std::string buildErrorResponse(int statusCode, const std::string& statusText, const std::string& message) {
    nlohmann::json j;
    j["error"] = message;
    return buildJsonResponse(statusCode, statusText, j);
}

std::map<std::string, std::string> parseHeaders(const std::string& headerBlock) {
    std::map<std::string, std::string> map;
    std::istringstream stream(headerBlock);
    std::string line;
    bool first = true;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (first) {
            first = false;
            continue;
        }
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = CSVRepository::toLower(CSVRepository::trim(line.substr(0, colon)));
        std::string val = CSVRepository::trim(line.substr(colon + 1));
        map[key] = val;
    }
    return map;
}

std::string getHeader(const std::map<std::string, std::string>& headers, const std::string& keyLower) {
    auto it = headers.find(keyLower);
    return (it == headers.end()) ? "" : it->second;
}

std::string urlDecode(const std::string& encoded) {
    std::string out;
    out.reserve(encoded.size());
    for (std::size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '%' && i + 2 < encoded.size()) {
            char hex[3] = {encoded[i + 1], encoded[i + 2], '\0'};
            char* endPtr = nullptr;
            long val = std::strtol(hex, &endPtr, 16);
            if (endPtr == hex + 2) {
                out.push_back(static_cast<char>(val));
                i += 2;
                continue;
            }
        } else if (encoded[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(encoded[i]);
    }
    return out;
}

std::string getQueryParam(const std::string& queryString, const std::string& key) {
    if (queryString.empty()) return "";
    std::istringstream ss(queryString);
    std::string pair;
    while (std::getline(ss, pair, '&')) {
        auto eq = pair.find('=');
        std::string k = urlDecode(eq == std::string::npos ? pair : pair.substr(0, eq));
        if (k == key) {
            return (eq == std::string::npos) ? "" : urlDecode(pair.substr(eq + 1));
        }
    }
    return "";
}

bool parsePositiveIntStrict(const std::string& s, int& outVal) {
    if (s.empty()) return false;
    try {
        std::size_t pos = 0;
        int val = std::stoi(s, &pos);
        if (pos != s.size() || val <= 0) return false;
        outVal = val;
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<int> parseIntArray(const nlohmann::json& j, const std::string& key) {
    std::vector<int> result;
    if (!j.contains(key) || !j[key].is_array()) return result;
    for (const auto& elem : j[key]) {
        if (elem.is_number_integer()) {
            result.push_back(elem.get<int>());
        }
    }
    return result;
}

std::vector<std::string> parseStringArray(const nlohmann::json& j, const std::string& key) {
    std::vector<std::string> result;
    if (!j.contains(key)) return result;
    if (j[key].is_array()) {
        for (const auto& elem : j[key]) {
            if (elem.is_string()) {
                std::string t = CSVRepository::trim(elem.get<std::string>());
                if (!t.empty()) result.push_back(std::move(t));
            }
        }
    } else if (j[key].is_string()) {
        result = CSVRepository::splitTags(j[key].get<std::string>());
    }
    return result;
}

std::string escapeHtml(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::size_t base64EncodedLength(std::size_t rawBytes) {
    return ((rawBytes + 2) / 3) * 4;
}

bool validateExistingStoredImage(
    const ImageStorage& storage,
    const std::string& relPath,
    std::string* error) {
    std::string bytes, pathMime;
    if (!storage.readImage(relPath, bytes, pathMime, error)) {
        return false;
    }
    std::string ext, detectedMime;
    if (!ImageStorage::validateImageBytes(bytes, ext, detectedMime, error)) {
        return false;
    }
    if (pathMime != detectedMime) {
        if (error) {
            *error = "Referenced image content does not match its file extension.";
        }
        return false;
    }
    return true;
}

bool parseClothingRequestBody(
    const std::string& contentTypeHeader,
    const std::string& body,
    nlohmann::json& outJson,
    std::string& outFrontBytes,
    std::string& outBackBytes,
    std::string* error) {

    outFrontBytes.clear();
    outBackBytes.clear();

    std::string ctLower = CSVRepository::toLower(contentTypeHeader);
    if (ctLower.find("multipart/form-data") != std::string::npos) {
        ImageStorage::ExtractedUpload upload;
        if (!ImageStorage::extractUploadFromRequest(contentTypeHeader, body, upload, error, false)) {
            return false;
        }

        std::string rawMeta;
        auto metaIt = upload.formFields.find("item");
        if (metaIt == upload.formFields.end()) {
            metaIt = upload.formFields.find("metadata");
        }
        if (metaIt != upload.formFields.end()) {
            rawMeta = metaIt->second;
        }

        if (rawMeta.empty()) {
            if (error) *error = "Multipart clothing request missing 'item' JSON metadata.";
            return false;
        }
        try {
            outJson = nlohmann::json::parse(rawMeta);
        } catch (...) {
            if (error) *error = "Malformed 'item' JSON metadata in multipart request.";
            return false;
        }

        auto frontIt = upload.fileParts.find("frontImage");
        if (frontIt != upload.fileParts.end() && !frontIt->second.empty()) {
            outFrontBytes = frontIt->second;
        } else if (!upload.imageBytes.empty()) {
            outFrontBytes = std::move(upload.imageBytes);
        }

        auto backIt = upload.fileParts.find("backImage");
        if (backIt != upload.fileParts.end() && !backIt->second.empty()) {
            outBackBytes = backIt->second;
        }
        return true;
    }

    try {
        outJson = nlohmann::json::parse(body);
    } catch (...) {
        if (error) *error = "Malformed JSON payload";
        return false;
    }
    return true;
}

} // namespace

Server::Server(WardrobeManager& manager, std::string dataFilePath, int port)
    : manager_(manager),
      dataFilePath_(std::move(dataFilePath)),
      port_(port) {
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
    configureStoragePaths();
}

Server::~Server() {
    stop();
    WSACleanup();
}

void Server::configureStoragePaths() {
    std::string norm = dataFilePath_;
    std::replace(norm.begin(), norm.end(), '\\', '/');

    auto slashPos = norm.rfind('/');
    std::string dir = (slashPos == std::string::npos) ? "." : norm.substr(0, slashPos);
    std::string filename = (slashPos == std::string::npos) ? norm : norm.substr(slashPos + 1);

    std::string stem = filename;
    auto dotPos = stem.rfind('.');
    if (dotPos != std::string::npos) {
        stem = stem.substr(0, dotPos);
    }

    pinterestService_.setDefaultPort(port_);

    if (filename == "wardrobe.csv" || stem.empty()) {
        outfitManager_.setFilePath(dir + "/outfits.csv");
        occasionManager_.setFilePath(dir + "/occasions.csv");
        boardManager_.setFilePath(dir + "/boards.json");
        ratingManager_.setFilePath(dir + "/ratings.csv");
        imageStorage_.setBaseUploadDir(dir + "/uploads");
        pinterestService_.setTokenFilePath(dir + "/.secrets/pinterest_tokens.dpapi");
    } else {
        // Keep isolated test wardrobe data files separate from default user storage
        outfitManager_.setFilePath(dir + "/" + stem + "_outfits.csv");
        occasionManager_.setFilePath(dir + "/" + stem + "_occasions.csv");
        boardManager_.setFilePath(dir + "/" + stem + "_boards.json");
        ratingManager_.setFilePath(dir + "/" + stem + "_ratings.csv");
        imageStorage_.setBaseUploadDir(dir + "/" + stem + "_uploads");
        pinterestService_.setTokenFilePath(dir + "/.secrets/" + stem + "_pinterest_tokens.dpapi");
    }
}

bool Server::initPersistence(std::string* error) {
    configureStoragePaths();

    if (fileExists(dataFilePath_)) {
        if (!CSVRepository::load(dataFilePath_, manager_, error)) {
            if (error) {
                *error = "Failed loading configured data file: " + *error;
            }
            return false;
        }
        std::cout << "[Server] Loaded " << manager_.size() << " items from " << dataFilePath_ << std::endl;
    } else {
        // If configured data file does not exist, check starter seed data file first (image-backed items)
        const std::string seedPath = "backend/data/sample_wardrobe_seed.csv";
        if (fileExists(seedPath)) {
            if (!CSVRepository::load(seedPath, manager_, error)) {
                if (error) {
                    *error = "Failed loading starter wardrobe seed data: " + *error;
                }
                return false;
            }
            std::cout << "[Server] Seeded " << manager_.size() << " items from " << seedPath << std::endl;
            if (!persistWardrobe(error)) {
                if (error) {
                    *error = "Failed persisting initial seeded data: " + *error;
                }
                return false;
            }
        } else {
            std::cout << "[Server] Starting with empty wardrobe (no existing or seed data file found)." << std::endl;
        }
    }

    std::string subErr;
    imageStorage_.ensureDirectories(&subErr);

    if (!occasionManager_.load(manager_, &subErr)) {
        std::cerr << "[Server] Warning loading occasions: " << subErr << std::endl;
    }
    if (!outfitManager_.load(manager_, &subErr)) {
        std::cerr << "[Server] Warning loading outfits: " << subErr << std::endl;
    }
    if (!boardManager_.load(manager_, outfitManager_, &subErr)) {
        std::cerr << "[Server] Warning loading boards: " << subErr << std::endl;
    }
    if (!ratingManager_.load(manager_, &subErr)) {
        std::cerr << "[Server] Warning loading outfit ratings: " << subErr << std::endl;
    }
    pinterestService_.loadStoredTokens();

    return true;
}

bool Server::persistWardrobe(std::string* error) {
    std::string tempPath = dataFilePath_ + ".tmp";
    if (!CSVRepository::save(manager_, tempPath, error)) {
        return false;
    }
    std::remove(dataFilePath_.c_str());
    if (std::rename(tempPath.c_str(), dataFilePath_.c_str()) != 0) {
        if (error) {
            *error = "Failed replacing destination data file with updated state";
        }
        std::remove(tempPath.c_str());
        return false;
    }
    return true;
}

int Server::assignNextId() const {
    int maxId = 0;
    for (const auto& item : manager_.getItems()) {
        if (item && item->getId() > maxId) {
            maxId = item->getId();
        }
    }
    return maxId + 1;
}

bool Server::run() {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        std::cerr << "[Server] Failed creating socket: " << WSAGetLastError() << std::endl;
        return false;
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 127.0.0.1
    addr.sin_port = htons(static_cast<u_short>(port_));

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        int err = WSAGetLastError();
        std::cerr << "[Server] Failed to bind to port " << port_ << " (Error " << err << "). Port may be occupied." << std::endl;
        closesocket(s);
        return false;
    }

    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        std::cerr << "[Server] Failed to listen on socket: " << WSAGetLastError() << std::endl;
        closesocket(s);
        return false;
    }

    listenSocket_ = static_cast<uintptr_t>(s);
    running_ = true;

    std::cout << "[Server] Smart Wardrobe HTTP server listening on http://localhost:" << port_ << std::endl;

    while (running_) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(s, &readSet);

        timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 250000; // 250ms timeout for responsive stop()

        int sel = select(0, &readSet, nullptr, nullptr, &tv);
        if (sel == SOCKET_ERROR) {
            if (!running_) break;
            std::cerr << "[Server] Select error: " << WSAGetLastError() << std::endl;
            break;
        }

        if (sel > 0 && FD_ISSET(s, &readSet)) {
            sockaddr_in clientAddr;
            int clientLen = sizeof(clientAddr);
            SOCKET clientSocket = accept(s, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
            if (clientSocket != INVALID_SOCKET) {
                handleClient(static_cast<uintptr_t>(clientSocket));
            }
        }
    }

    if (listenSocket_ != 0) {
        closesocket(static_cast<SOCKET>(listenSocket_));
        listenSocket_ = 0;
    }

    std::cout << "[Server] Stopped listening on port " << port_ << std::endl;
    return true;
}

void Server::stop() {
    running_ = false;
    if (listenSocket_ != 0) {
        closesocket(static_cast<SOCKET>(listenSocket_));
        listenSocket_ = 0;
    }
}

void Server::handleClient(uintptr_t clientSocket) {
    SOCKET s = static_cast<SOCKET>(clientSocket);

    // Apply socket receive/send timeouts to guard blocking I/O calls
    DWORD timeoutMs = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    std::string rawRequest;
    char buffer[8192];
    int bytesReceived = 0;

    // Read initial headers with non-blocking select readiness check
    while (waitForSocketRead(s, 3, 0)) {
        bytesReceived = recv(s, buffer, sizeof(buffer), 0);
        if (bytesReceived <= 0) {
            break;
        }
        rawRequest.append(buffer, bytesReceived);
        if (rawRequest.find("\r\n\r\n") != std::string::npos ||
            rawRequest.find("\n\n") != std::string::npos) {
            break;
        }
        if (rawRequest.size() > 65536) {
            break;
        }
    }

    if (rawRequest.empty()) {
        closesocket(s);
        return;
    }

    // Determine header end position and delimiter length (supporting CRLF and LF)
    std::size_t headerEndPos = rawRequest.find("\r\n\r\n");
    std::size_t headerDelimLen = 4;
    if (headerEndPos == std::string::npos) {
        headerEndPos = rawRequest.find("\n\n");
        headerDelimLen = 2;
    }

    std::string response;
    bool payloadTooLarge = false;

    // Check for Content-Length to read remainder of body if necessary
    if (headerEndPos != std::string::npos) {
        std::string headers = rawRequest.substr(0, headerEndPos);
        std::string headersLower = CSVRepository::toLower(headers);
        std::size_t clPos = headersLower.find("content-length:");
        if (clPos != std::string::npos) {
            std::size_t valStart = headersLower.find_first_not_of(" \t", clPos + 15);
            std::size_t valEnd = headersLower.find_first_of("\r\n", valStart);
            if (valStart != std::string::npos) {
                std::size_t len = (valEnd == std::string::npos) ? std::string::npos : (valEnd - valStart);
                try {
                    std::size_t expectedLen = std::stoul(headersLower.substr(valStart, len));
                    if (expectedLen > kMaxHttpBodyBytes) {
                        payloadTooLarge = true;
                        response = buildErrorResponse(413, "Payload Too Large",
                            "Request body exceeds maximum allowed size (11 MB request limit, 5 MB per image limit).");
                    } else {
                        std::size_t currentBodyLen = rawRequest.size() - (headerEndPos + headerDelimLen);
                        while (currentBodyLen < expectedLen && waitForSocketRead(s, 5, 0)) {
                            int toRead = static_cast<int>(std::min<std::size_t>(sizeof(buffer), expectedLen - currentBodyLen));
                            int more = recv(s, buffer, toRead, 0);
                            if (more <= 0) break;
                            rawRequest.append(buffer, more);
                            currentBodyLen += more;
                        }
                        if (currentBodyLen > expectedLen) {
                            rawRequest.resize(headerEndPos + headerDelimLen + expectedLen);
                        }
                    }
                } catch (...) {
                    // Ignore malformed Content-Length value
                }
            }
        }
    }

    if (!payloadTooLarge) {
        response = processRequest(rawRequest);
    }

    int totalSent = 0;
    int toSend = static_cast<int>(response.size());
    while (totalSent < toSend) {
        int sent = send(s, response.data() + totalSent, toSend - totalSent, 0);
        if (sent <= 0) break;
        totalSent += sent;
    }
    shutdown(s, SD_SEND);
    closesocket(s);
}

std::string Server::processRequest(const std::string& rawRequest) {
    if (rawRequest.empty()) {
        return buildErrorResponse(400, "Bad Request", "Empty request");
    }

    std::istringstream reqStream(rawRequest);
    std::string method, path, version;
    reqStream >> method >> path >> version;

    if (method.empty() || path.empty()) {
        return buildErrorResponse(400, "Bad Request", "Malformed request line");
    }

    // CORS preflight handling
    if (method == "OPTIONS") {
        return buildHttpResponse(200, "OK", "text/plain", "");
    }

    // Split headers & body
    std::string headerBlock;
    std::string body;
    auto bodyPos = rawRequest.find("\r\n\r\n");
    if (bodyPos != std::string::npos) {
        headerBlock = rawRequest.substr(0, bodyPos);
        body = rawRequest.substr(bodyPos + 4);
    } else {
        bodyPos = rawRequest.find("\n\n");
        if (bodyPos != std::string::npos) {
            headerBlock = rawRequest.substr(0, bodyPos);
            body = rawRequest.substr(bodyPos + 2);
        } else {
            headerBlock = rawRequest;
        }
    }
    auto headers = parseHeaders(headerBlock);

    // Split routePath and queryString
    std::string routePath = path;
    std::string queryString;
    auto qPos = routePath.find('?');
    if (qPos != std::string::npos) {
        queryString = routePath.substr(qPos + 1);
        routePath = routePath.substr(0, qPos);
    }

    // 1. Health check
    if (method == "GET" && routePath == "/api/health") {
        auto pStatus = pinterestService_.getStatus();
        nlohmann::json res;
        res["status"] = "ok";
        res["service"] = "Smart Wardrobe Backend";
        res["itemCount"] = manager_.size();
        res["savedOutfitCount"] = outfitManager_.size();
        res["boardCount"] = boardManager_.getAll().size();
        res["aiConfigured"] = GeminiService::isConfigured();
        res["pinterestConfigured"] = pStatus.configured;
        res["pinterestConnected"] = pStatus.connected;
        return buildJsonResponse(200, "OK", res);
    }

    // 2. Uploaded image serving (GET /api/images/{category}/{filename})
    if (method == "GET" && routePath.rfind("/api/images/", 0) == 0) {
        std::string relPath = routePath.substr(12);
        std::string imgBytes, mimeType, imgErr;
        if (!imageStorage_.readImage(relPath, imgBytes, mimeType, &imgErr)) {
            return buildErrorResponse(404, "Not Found", imgErr);
        }
        return buildHttpResponse(
            200, "OK", mimeType, imgBytes,
            "X-Content-Type-Options: nosniff\r\nCache-Control: public, max-age=3600\r\n");
    }

    // 3. Clothes routes
    if (routePath == "/api/clothes" || routePath.rfind("/api/clothes/", 0) == 0) {
        return handleClothesRoutes(method, routePath, queryString, headers, body);
    }

    // 4. Outfits routes (both recommendation & custom saved outfits)
    if (routePath == "/api/outfits" || routePath.rfind("/api/outfits/", 0) == 0) {
        return handleOutfitsRoutes(method, routePath, queryString, body);
    }

    // 5. Occasions routes
    if (routePath == "/api/occasions" || routePath.rfind("/api/occasions/", 0) == 0) {
        return handleOccasionsRoutes(method, routePath, body);
    }

    // 6. Inspiration boards routes
    if (routePath == "/api/boards" || routePath.rfind("/api/boards/", 0) == 0) {
        return handleBoardsRoutes(method, routePath, headers, body);
    }

    // 7. Gemini AI routes
    if (routePath.rfind("/api/ai/", 0) == 0) {
        return handleAiRoutes(method, routePath, headers, body);
    }

    // 8. Pinterest OAuth + API v5 routes
    if (routePath.rfind("/api/pinterest/", 0) == 0) {
        return handlePinterestRoutes(method, routePath, queryString);
    }

    // 8. Static file serving (frontend direct access)
    if (method == "GET") {
        if (routePath == "/" || routePath == "/index.html") {
            std::string content = readFileContent("index.html");
            if (!content.empty()) {
                return buildHttpResponse(200, "OK", "text/html; charset=utf-8", content);
            }
        } else if (routePath == "/style.css") {
            std::string content = readFileContent("style.css");
            if (!content.empty()) {
                return buildHttpResponse(200, "OK", "text/css; charset=utf-8", content);
            }
        } else if (routePath == "/app.js") {
            std::string content = readFileContent("app.js");
            if (!content.empty()) {
                return buildHttpResponse(200, "OK", "application/javascript; charset=utf-8", content);
            }
        } else if (routePath == "/favicon.svg") {
            std::string content = readFileContent("favicon.svg");
            if (!content.empty()) {
                return buildHttpResponse(200, "OK", "image/svg+xml; charset=utf-8", content,
                    "X-Content-Type-Options: nosniff\r\nCache-Control: public, max-age=86400\r\n");
            }
        } else if (routePath == "/favicon.ico") {
            std::string content = readFileContent("favicon.ico");
            if (!content.empty()) {
                return buildHttpResponse(200, "OK", "image/x-icon", content,
                    "X-Content-Type-Options: nosniff\r\nCache-Control: public, max-age=86400\r\n");
            }
        }
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + path);
}

std::string Server::handleClothesRoutes(
    const std::string& method,
    const std::string& routePath,
    const std::string& queryString,
    const std::map<std::string, std::string>& headers,
    const std::string& body) {

    // GET /api/clothes
    if (method == "GET" && routePath == "/api/clothes") {
        nlohmann::json res = JsonSerialization::clothingListToJson(manager_.getAllItems());
        return buildJsonResponse(200, "OK", res);
    }

    // POST /api/clothes (supports JSON or atomic multipart/form-data with optional frontImage/backImage)
    if (method == "POST" && routePath == "/api/clothes") {
        nlohmann::json jBody;
        std::string frontBytes, backBytes, parseErr;
        if (!parseClothingRequestBody(getHeader(headers, "content-type"), body, jBody, frontBytes, backBytes, &parseErr)) {
            return buildErrorResponse(400, "Bad Request", parseErr);
        }

        int newId = assignNextId();
        std::string err;
        auto item = JsonSerialization::jsonToClothing(jBody, newId, &err);
        if (!item) {
            return buildErrorResponse(400, "Bad Request", err);
        }

        if (frontBytes.empty() && item->getFrontImagePath().empty()) {
            return buildErrorResponse(400, "Bad Request", "Front photo is required when creating a new clothing item.");
        }

        std::string imgErr;
        if (!frontBytes.empty()) {
            std::string ext, mime;
            if (!ImageStorage::validateImageBytes(frontBytes, ext, mime, &imgErr)) {
                return buildErrorResponse(400, "Bad Request", "Front photo error: " + imgErr);
            }
        } else if (!validateExistingStoredImage(imageStorage_, item->getFrontImagePath(), &imgErr)) {
            return buildErrorResponse(400, "Bad Request", "Front photo error: " + imgErr);
        }

        if (!backBytes.empty()) {
            std::string ext, mime;
            if (!ImageStorage::validateImageBytes(backBytes, ext, mime, &imgErr)) {
                return buildErrorResponse(400, "Bad Request", "Back photo error: " + imgErr);
            }
        } else if (!item->getBackImagePath().empty() &&
                   !validateExistingStoredImage(imageStorage_, item->getBackImagePath(), &imgErr)) {
            return buildErrorResponse(400, "Bad Request", "Back photo error: " + imgErr);
        }

        if (manager_.hasDuplicate(*item)) {
            return buildErrorResponse(409, "Conflict",
                "A duplicate clothing item already exists with category '" +
                item->getType() + "', subtype '" + item->getSubtype() +
                "', and color '" + item->getColor() + "'.");
        }

        std::string savedFrontPath, savedBackPath, saveErr;
        if (!frontBytes.empty()) {
            if (!imageStorage_.saveImage("clothes", newId, frontBytes, savedFrontPath, &saveErr)) {
                return buildErrorResponse(400, "Bad Request", "Front photo error: " + saveErr);
            }
            item->setFrontImagePath(savedFrontPath);
        }
        if (!backBytes.empty()) {
            if (!imageStorage_.saveImage("clothes", newId, backBytes, savedBackPath, &saveErr)) {
                if (!savedFrontPath.empty()) imageStorage_.deleteImage(savedFrontPath);
                return buildErrorResponse(400, "Bad Request", "Back photo error: " + saveErr);
            }
            item->setBackImagePath(savedBackPath);
        }

        nlohmann::json itemJson = JsonSerialization::clothingToJson(*item);

        if (!manager_.addItem(std::move(item))) {
            if (!savedFrontPath.empty()) imageStorage_.deleteImage(savedFrontPath);
            if (!savedBackPath.empty()) imageStorage_.deleteImage(savedBackPath);
            return buildErrorResponse(500, "Internal Server Error", "Failed to add item to wardrobe");
        }

        std::string persistErr;
        if (!persistWardrobe(&persistErr)) {
            manager_.removeItem(newId);
            if (!savedFrontPath.empty()) imageStorage_.deleteImage(savedFrontPath);
            if (!savedBackPath.empty()) imageStorage_.deleteImage(savedBackPath);
            return buildErrorResponse(500, "Internal Server Error", "Failed persisting wardrobe: " + persistErr);
        }

        return buildJsonResponse(201, "Created", itemJson);
    }

    // POST /api/clothes/similar
    if (method == "POST" && routePath == "/api/clothes/similar") {
        nlohmann::json jBody;
        try {
            jBody = body.empty() ? nlohmann::json::object() : nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }

        SimilarityQuery q;
        q.excludeClothingId = jBody.value("excludeClothingId", 0);
        q.type = jBody.value("type", "");
        q.subtype = jBody.value("subtype", "");
        q.color = jBody.value("color", "");
        q.occasions = parseStringArray(jBody, "occasions");
        q.seasons = parseStringArray(jBody, "seasons");
        q.maxResults = jBody.value("maxResults", 8);

        auto matches = BoardManager::findSimilarItems(manager_, q);
        nlohmann::json res;
        res["matches"] = BoardManager::similarMatchesToJson(matches);
        return buildJsonResponse(200, "OK", res);
    }

    // Routes starting with /api/clothes/{id}...
    if (routePath.rfind("/api/clothes/", 0) == 0) {
        std::string rest = routePath.substr(13);
        auto slash = rest.find('/');
        std::string idStr = (slash == std::string::npos) ? rest : rest.substr(0, slash);
        std::string subPath = (slash == std::string::npos) ? "" : rest.substr(slash);

        int id = 0;
        if (!parsePositiveIntStrict(idStr, id)) {
            return buildErrorResponse(400, "Bad Request", "Invalid clothing ID in path");
        }

        // GET /api/clothes/{id}/similar
        if (method == "GET" && subPath == "/similar") {
            const Clothing* source = manager_.findById(id);
            if (!source) {
                return buildErrorResponse(404, "Not Found", "Item with ID " + std::to_string(id) + " not found");
            }
            SimilarityQuery q;
            q.excludeClothingId = id;
            q.type = source->getType();
            q.subtype = source->getSubtype();
            q.color = source->getColor();
            q.occasions = source->getOccasions();
            q.seasons = source->getSeasons();
            q.maxResults = 8;

            auto matches = BoardManager::findSimilarItems(manager_, q);
            nlohmann::json res;
            res["sourceId"] = id;
            res["matches"] = BoardManager::similarMatchesToJson(matches);
            return buildJsonResponse(200, "OK", res);
        }

        // POST /api/clothes/{id}/image (supports ?side=front|back or /image/front, /image/back)
        if (method == "POST" && (subPath == "/image" || subPath == "/image/front" || subPath == "/image/back")) {
            Clothing* existing = manager_.findById(id);
            if (!existing) {
                return buildErrorResponse(404, "Not Found", "Item with ID " + std::to_string(id) + " not found");
            }

            std::string side = "front";
            if (subPath == "/image/back") {
                side = "back";
            } else {
                std::string qSide = CSVRepository::toLower(CSVRepository::trim(getQueryParam(queryString, "side")));
                if (!qSide.empty()) side = qSide;
            }

            ImageStorage::ExtractedUpload upload;
            std::string extractErr;
            if (!ImageStorage::extractUploadFromRequest(getHeader(headers, "content-type"), body, upload, &extractErr)) {
                return buildErrorResponse(400, "Bad Request", extractErr);
            }

            auto fSideIt = upload.formFields.find("side");
            if (subPath == "/image" && fSideIt != upload.formFields.end()) {
                std::string fSide = CSVRepository::toLower(CSVRepository::trim(fSideIt->second));
                if (!fSide.empty()) side = fSide;
            }
            if (side != "front" && side != "back") {
                return buildErrorResponse(400, "Bad Request", "Image side must be 'front' or 'back'.");
            }

            std::string uploadBytes;
            if (side == "back") {
                auto backIt = upload.fileParts.find("backImage");
                if (backIt != upload.fileParts.end() && !backIt->second.empty()) {
                    uploadBytes = backIt->second;
                }
            }
            if (uploadBytes.empty()) {
                uploadBytes = upload.imageBytes;
            }
            if (uploadBytes.empty() && !upload.fileParts.empty()) {
                uploadBytes = upload.fileParts.begin()->second;
            }

            std::string newRelPath;
            std::string saveErr;
            if (!imageStorage_.saveImage("clothes", id, uploadBytes, newRelPath, &saveErr)) {
                return buildErrorResponse(400, "Bad Request", saveErr);
            }

            std::string oldRelPath = (side == "back") ? existing->getBackImagePath() : existing->getFrontImagePath();
            if (side == "back") {
                existing->setBackImagePath(newRelPath);
            } else {
                existing->setFrontImagePath(newRelPath);
            }

            std::string persistErr;
            if (!persistWardrobe(&persistErr)) {
                if (side == "back") existing->setBackImagePath(oldRelPath);
                else existing->setFrontImagePath(oldRelPath);
                imageStorage_.deleteImage(newRelPath);
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting wardrobe image path: " + persistErr);
            }

            if (!oldRelPath.empty() && oldRelPath != newRelPath) {
                imageStorage_.deleteImage(oldRelPath);
            }

            return buildJsonResponse(200, "OK", JsonSerialization::clothingToJson(*existing));
        }

        // DELETE /api/clothes/{id}/image (supports ?side=front|back|all or /image/front, /image/back)
        if (method == "DELETE" && (subPath == "/image" || subPath == "/image/front" || subPath == "/image/back")) {
            Clothing* existing = manager_.findById(id);
            if (!existing) {
                return buildErrorResponse(404, "Not Found", "Item with ID " + std::to_string(id) + " not found");
            }

            std::string side = "front";
            if (subPath == "/image/back") {
                side = "back";
            } else {
                std::string qSide = CSVRepository::toLower(CSVRepository::trim(getQueryParam(queryString, "side")));
                if (!qSide.empty()) side = qSide;
            }
            if (side != "front" && side != "back" && side != "all") {
                return buildErrorResponse(400, "Bad Request", "Image side must be 'front', 'back', or 'all'.");
            }

            std::string oldFront = existing->getFrontImagePath();
            std::string oldBack = existing->getBackImagePath();
            if (side == "front" || side == "all") existing->setFrontImagePath("");
            if (side == "back" || side == "all") existing->setBackImagePath("");

            std::string persistErr;
            if (!persistWardrobe(&persistErr)) {
                existing->setFrontImagePath(oldFront);
                existing->setBackImagePath(oldBack);
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting image removal: " + persistErr);
            }

            if ((side == "front" || side == "all") && !oldFront.empty()) {
                imageStorage_.deleteImage(oldFront);
            }
            if ((side == "back" || side == "all") && !oldBack.empty()) {
                imageStorage_.deleteImage(oldBack);
            }
            return buildJsonResponse(200, "OK", JsonSerialization::clothingToJson(*existing));
        }

        // PUT /api/clothes/{id} (supports JSON or atomic multipart/form-data with optional frontImage/backImage)
        if (method == "PUT" && subPath.empty()) {
            const Clothing* existing = manager_.findById(id);
            if (!existing) {
                return buildErrorResponse(404, "Not Found", "Item with ID " + std::to_string(id) + " not found");
            }

            nlohmann::json jBody;
            std::string uploadedFrontBytes, uploadedBackBytes, parseErr;
            if (!parseClothingRequestBody(getHeader(headers, "content-type"), body, jBody, uploadedFrontBytes, uploadedBackBytes, &parseErr)) {
                return buildErrorResponse(400, "Bad Request", parseErr);
            }

            std::string oldFrontPath = existing->getFrontImagePath();
            std::string oldBackPath = existing->getBackImagePath();
            std::string oldMaterial = existing->getMaterial();
            bool oldFavorite = existing->isFavorite();

            std::string err;
            auto newItem = JsonSerialization::jsonToClothing(jBody, id, &err);
            if (!newItem) {
                return buildErrorResponse(400, "Bad Request", err);
            }

            // Preserve existing paths/material/favorite unless caller explicitly supplied them
            if (!jBody.contains("frontImagePath") && !jBody.contains("imagePath")) {
                newItem->setFrontImagePath(oldFrontPath);
            }
            if (!jBody.contains("backImagePath")) {
                newItem->setBackImagePath(oldBackPath);
            }
            if (!jBody.contains("material")) {
                newItem->setMaterial(oldMaterial);
            }
            if (!jBody.contains("favorite") && !jBody.contains("isFavorite")) {
                newItem->setFavorite(oldFavorite);
            }

            if (manager_.hasDuplicate(*newItem, id)) {
                return buildErrorResponse(409, "Conflict",
                    "A duplicate clothing item already exists with category '" +
                    newItem->getType() + "', subtype '" + newItem->getSubtype() +
                    "', and color '" + newItem->getColor() + "'.");
            }

            // Save any newly uploaded images BEFORE modifying manager_ or removing old images
            std::string newlySavedFront, newlySavedBack, saveErr;
            if (!uploadedFrontBytes.empty()) {
                if (!imageStorage_.saveImage("clothes", id, uploadedFrontBytes, newlySavedFront, &saveErr)) {
                    return buildErrorResponse(400, "Bad Request", "Front photo error: " + saveErr);
                }
                newItem->setFrontImagePath(newlySavedFront);
            }
            if (!uploadedBackBytes.empty()) {
                if (!imageStorage_.saveImage("clothes", id, uploadedBackBytes, newlySavedBack, &saveErr)) {
                    if (!newlySavedFront.empty()) imageStorage_.deleteImage(newlySavedFront);
                    return buildErrorResponse(400, "Bad Request", "Back photo error: " + saveErr);
                }
                newItem->setBackImagePath(newlySavedBack);
            }

            std::string newFrontPath = newItem->getFrontImagePath();
            std::string newBackPath = newItem->getBackImagePath();
            nlohmann::json updatedJson = JsonSerialization::clothingToJson(*newItem);

            if (!manager_.updateItem(std::move(newItem))) {
                if (!newlySavedFront.empty()) imageStorage_.deleteImage(newlySavedFront);
                if (!newlySavedBack.empty()) imageStorage_.deleteImage(newlySavedBack);
                return buildErrorResponse(500, "Internal Server Error", "Failed updating item");
            }

            std::string persistErr;
            if (!persistWardrobe(&persistErr)) {
                if (!newlySavedFront.empty()) imageStorage_.deleteImage(newlySavedFront);
                if (!newlySavedBack.empty()) imageStorage_.deleteImage(newlySavedBack);
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting update: " + persistErr);
            }

            if (!oldFrontPath.empty() && oldFrontPath != newFrontPath) {
                imageStorage_.deleteImage(oldFrontPath);
            }
            if (!oldBackPath.empty() && oldBackPath != newBackPath) {
                imageStorage_.deleteImage(oldBackPath);
            }

            return buildJsonResponse(200, "OK", updatedJson);
        }

        // POST /api/clothes/{id}/favorite (or PUT) - persist clothing favorite state
        if ((method == "POST" || method == "PUT") && subPath == "/favorite") {
            Clothing* existing = manager_.findById(id);
            if (!existing) {
                return buildErrorResponse(404, "Not Found", "Item with ID " + std::to_string(id) + " not found");
            }

            bool nextFavorite = !existing->isFavorite();
            if (!body.empty()) {
                nlohmann::json jFav;
                try {
                    jFav = nlohmann::json::parse(body);
                } catch (...) {
                    return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
                }
                if (!jFav.is_object()) {
                    return buildErrorResponse(400, "Bad Request", "Expected JSON object");
                }
                if (jFav.contains("favorite")) {
                    if (!jFav["favorite"].is_boolean()) {
                        return buildErrorResponse(400, "Bad Request", "'favorite' must be a boolean");
                    }
                    nextFavorite = jFav["favorite"].get<bool>();
                } else if (jFav.contains("isFavorite")) {
                    if (!jFav["isFavorite"].is_boolean()) {
                        return buildErrorResponse(400, "Bad Request", "'isFavorite' must be a boolean");
                    }
                    nextFavorite = jFav["isFavorite"].get<bool>();
                }
            }

            bool prevFavorite = existing->isFavorite();
            existing->setFavorite(nextFavorite);
            std::string persistErr;
            if (!persistWardrobe(&persistErr)) {
                existing->setFavorite(prevFavorite);
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting favorite status: " + persistErr);
            }
            return buildJsonResponse(200, "OK", JsonSerialization::clothingToJson(*existing));
        }

        // DELETE /api/clothes/{id}
        if (method == "DELETE" && subPath.empty()) {
            const Clothing* existing = manager_.findById(id);
            if (!existing) {
                return buildErrorResponse(404, "Not Found", "Item with ID " + std::to_string(id) + " not found");
            }
            std::string oldFrontPath = existing->getFrontImagePath();
            std::string oldBackPath = existing->getBackImagePath();

            if (!manager_.removeItem(id)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed removing item");
            }

            std::string persistErr;
            if (!persistWardrobe(&persistErr)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting deletion: " + persistErr);
            }

            if (!oldFrontPath.empty()) {
                imageStorage_.deleteImage(oldFrontPath);
            }
            if (!oldBackPath.empty()) {
                imageStorage_.deleteImage(oldBackPath);
            }

            // Prune deleted clothing ID from saved outfits, inspiration boards, and outfit ratings
            if (outfitManager_.removeClothingReference(id)) {
                outfitManager_.save();
            }
            if (boardManager_.removeClothingReference(id)) {
                boardManager_.save();
            }
            if (ratingManager_.removeClothingReference(id)) {
                ratingManager_.save();
            }

            nlohmann::json res;
            res["success"] = true;
            res["deleted"] = id;
            return buildJsonResponse(200, "OK", res);
        }
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + routePath);
}

std::string Server::handleOutfitsRoutes(
    const std::string& method,
    const std::string& routePath,
    const std::string& queryString,
    const std::string& body) {

    // POST /api/outfits/generate (deterministic rule-based recommendation engine)
    if (method == "POST" && routePath == "/api/outfits/generate") {
        nlohmann::json jBody;
        try {
            jBody = body.empty() ? nlohmann::json::object() : nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }

        RecommendationCriteria criteria = JsonSerialization::parseCriteria(jBody);
        if (criteria.maxResults <= 0 || criteria.maxResults > 20) {
            criteria.maxResults = 10;
        }
        for (int anchorId : criteria.anchorItemIds) {
            if (!manager_.findById(anchorId)) {
                return buildErrorResponse(400, "Bad Request",
                    "Selected anchor item #" + std::to_string(anchorId) + " was not found in your wardrobe.");
            }
        }
        std::vector<Outfit> outfits = RecommendationEngine::recommend(manager_, criteria, &ratingManager_);

        nlohmann::json res;
        res["source"] = "rule-based";
        res["anchorItemIds"] = criteria.anchorItemIds;
        res["outfits"] = JsonSerialization::outfitsToJson(outfits);
        return buildJsonResponse(200, "OK", res);
    }

    // POST /api/outfits/generate-inspired (Pinterest board + Gemini primary generator)
    if (method == "POST" && routePath == "/api/outfits/generate-inspired") {
        nlohmann::json jBody;
        try {
            jBody = body.empty() ? nlohmann::json::object() : nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }
        if (!jBody.is_object()) {
            return buildErrorResponse(400, "Bad Request", "Expected JSON object");
        }

        std::string boardId = CSVRepository::trim(jBody.value("boardId", ""));
        std::string boardName = CSVRepository::trim(jBody.value("boardName", ""));
        std::string occasion = CSVRepository::trim(jBody.value("occasion", ""));
        std::string season = CSVRepository::trim(jBody.value("season", ""));
        std::string userPrompt = CSVRepository::trim(jBody.value("prompt", ""));
        bool includePinImages = jBody.value("includePinImages", true);
        bool includeGarmentImages = jBody.value("includeGarmentImages", true);
        int maxResults = jBody.value("maxResults", 4);
        if (maxResults <= 0 || maxResults > 8) {
            maxResults = 4;
        }
        std::vector<int> anchorItemIds = parseIntArray(jBody, "anchorItemIds");
        if (anchorItemIds.empty()) {
            anchorItemIds = parseIntArray(jBody, "itemIds");
        }
        for (int anchorId : anchorItemIds) {
            const Clothing* item = manager_.findById(anchorId);
            if (!item) {
                return buildJsonResponse(400, "Bad Request", {
                    {"error", "Selected anchor item #" + std::to_string(anchorId) + " was not found in your wardrobe."},
                    {"fallbackAvailable", true},
                    {"source", "error"}
                });
            }
            if (!occasion.empty() && !RecommendationEngine::matchesTag(item->getOccasions(), occasion, false)) {
                return buildJsonResponse(422, "Unprocessable Entity", {
                    {"error", "Selected anchor item '" + item->getColor() + " " + item->getSubtype() + "' does not match the selected occasion (" + occasion + ")."},
                    {"fallbackAvailable", true},
                    {"source", "error"}
                });
            }
            if (!season.empty() && !RecommendationEngine::matchesTag(item->getSeasons(), season, true)) {
                return buildJsonResponse(422, "Unprocessable Entity", {
                    {"error", "Selected anchor item '" + item->getColor() + " " + item->getSubtype() + "' does not match the selected season (" + season + ")."},
                    {"fallbackAvailable", true},
                    {"source", "error"}
                });
            }
        }

        if (boardId.empty()) {
            return buildJsonResponse(400, "Bad Request", {
                {"error", "Select a connected Pinterest board first."},
                {"fallbackAvailable", true},
                {"source", "error"}
            });
        }

        std::vector<PinterestPin> pins;
        auto pinRes = pinterestService_.listBoardPins(boardId, pins, 25);
        if (!pinRes.ok) {
            return buildJsonResponse(pinRes.httpStatus, "Error", {
                {"error", pinRes.error},
                {"fallbackAvailable", true},
                {"source", "error"}
            });
        }
        if (pins.empty()) {
            return buildJsonResponse(400, "Bad Request", {
                {"error", "The selected Pinterest board has no Pins. Choose another board or use the rule-based fallback."},
                {"fallbackAvailable", true},
                {"source", "error"}
            });
        }

        constexpr std::size_t kMaxCombinedEncodedImageBytes = 4200 * 1024; // ~4.2 MB base64 combined Pin + garment photos
        constexpr std::size_t kMaxPinImages = 4;
        constexpr std::size_t kMaxSinglePinBytes = 1536 * 1024;

        int pinImagesAvailable = 0;
        for (const auto& p : pins) {
            if (!p.imageUrl.empty()) ++pinImagesAvailable;
        }

        int pinImagesSkipped = 0;
        std::vector<PinImagePayload> pinImages;
        if (includePinImages) {
            std::size_t maxPinRawBytes = includeGarmentImages ? (1650 * 1024) : (2800 * 1024);
            pinImages = PinterestService::fetchSafePinImages(
                pins, kMaxPinImages, kMaxSinglePinBytes, maxPinRawBytes, &pinImagesSkipped);
        }

        std::size_t encodedImageBytesUsed = 0;
        for (const auto& pImg : pinImages) {
            encodedImageBytesUsed += base64EncodedLength(pImg.bytes.size());
        }

        // Prioritize garments appearing in top validated candidate outfits rather than wardrobe insertion order
        RecommendationCriteria candCrit;
        candCrit.occasion = occasion;
        candCrit.season = season;
        candCrit.maxResults = 8;
        candCrit.anchorItemIds = anchorItemIds;
        auto rankedCandidates = RecommendationEngine::recommend(manager_, candCrit, &ratingManager_);
        if (!anchorItemIds.empty() && rankedCandidates.empty()) {
            return buildJsonResponse(422, "Unprocessable Entity", {
                {"error", "No compatible outfit exists in your wardrobe using your selected anchor items for this occasion and season."},
                {"fallbackAvailable", true},
                {"source", "error"}
            });
        }

        std::vector<const Clothing*> candidateItems;
        std::set<int> seenCandidateIds;
        auto pushUniqueCandidateItem = [&](const Clothing* item) {
            if (item && seenCandidateIds.insert(item->getId()).second) {
                candidateItems.push_back(item);
            }
        };
        for (const auto& cand : rankedCandidates) {
            pushUniqueCandidateItem(cand.getTop());
            pushUniqueCandidateItem(cand.getBottom());
            pushUniqueCandidateItem(cand.getShoes());
        }
        if (candidateItems.empty()) {
            for (const auto& itemPtr : manager_.getItems()) {
                if (!itemPtr) continue;
                if (!occasion.empty() && !RecommendationEngine::matchesTag(itemPtr->getOccasions(), occasion, false)) continue;
                if (!season.empty() && !RecommendationEngine::matchesTag(itemPtr->getSeasons(), season, true)) continue;
                pushUniqueCandidateItem(itemPtr.get());
            }
        }

        int garmentImagesAvailable = 0;
        for (const Clothing* item : candidateItems) {
            std::string tmpBytes, tmpMime;
            if (!item->getFrontImagePath().empty() &&
                imageStorage_.readImage(item->getFrontImagePath(), tmpBytes, tmpMime, nullptr)) {
                ++garmentImagesAvailable;
            }
            if (!item->getBackImagePath().empty() &&
                imageStorage_.readImage(item->getBackImagePath(), tmpBytes, tmpMime, nullptr)) {
                ++garmentImagesAvailable;
            }
        }

        std::vector<GarmentImagePayload> garmentImages;
        int garmentImagesSkipped = 0;
        if (includeGarmentImages) {
            constexpr std::size_t kMaxGarmentImages = 6;
            constexpr std::size_t kMaxSingleGarmentBytes = 1200 * 1024;

            auto tryAddGarmentPhoto = [&](const Clothing* item, const std::string& relPath, const std::string& side) {
                if (relPath.empty()) return;
                std::string bytes, mime;
                if (!imageStorage_.readImage(relPath, bytes, mime, nullptr)) return;

                std::size_t encLen = base64EncodedLength(bytes.size());
                if (garmentImages.size() >= kMaxGarmentImages ||
                    bytes.size() > kMaxSingleGarmentBytes ||
                    encodedImageBytesUsed + encLen > kMaxCombinedEncodedImageBytes) {
                    ++garmentImagesSkipped;
                    return;
                }
                encodedImageBytesUsed += encLen;
                garmentImages.push_back(GarmentImagePayload{
                    item->getId(), side, item->getColor() + " " + item->getSubtype(), mime, std::move(bytes)
                });
            };

            // Pass 1: attach front photos across top candidate items first; Pass 2: back photos within budget
            for (const Clothing* item : candidateItems) {
                tryAddGarmentPhoto(item, item->getFrontImagePath(), "front");
            }
            for (const Clothing* item : candidateItems) {
                tryAddGarmentPhoto(item, item->getBackImagePath(), "back");
            }
        }

        std::vector<GeminiOutfitSuggestion> suggestions;
        int rejectedCount = 0;
        auto aiRes = GeminiService::suggestPinterestInspiredOutfits(
            manager_, occasion, season, boardName, pins, pinImages, userPrompt, maxResults,
            suggestions, &rejectedCount, &ratingManager_, garmentImages, anchorItemIds);
        if (!aiRes.ok) {
            return buildJsonResponse(aiRes.httpStatus, "Error", {
                {"error", aiRes.error},
                {"fallbackAvailable", true},
                {"source", "error"}
            });
        }

        std::string accessNote = "Sent " + std::to_string(pins.size()) + " Pin text entries";
        if (includePinImages) {
            accessNote += ", " + std::to_string(pinImages.size()) + " Pin images";
            if (pinImagesSkipped > 0) {
                accessNote += " (" + std::to_string(pinImagesSkipped) + " skipped due to image/payload limits)";
            }
        } else {
            accessNote += " (Pin images disabled by user)";
        }
        if (includeGarmentImages) {
            accessNote += ", and " + std::to_string(garmentImages.size()) + " candidate garment photos";
            if (garmentImagesSkipped > 0) {
                accessNote += " (" + std::to_string(garmentImagesSkipped) + " skipped due to image/payload limits)";
            }
        } else {
            accessNote += " (garment photos disabled by user)";
        }
        accessNote += " from board '" + (boardName.empty() ? boardId : boardName) + "' to Gemini.";

        return buildJsonResponse(200, "OK", {
            {"source", "gemini+pinterest"},
            {"model", GeminiService::getConfiguredModel()},
            {"boardId", boardId},
            {"boardName", boardName},
            {"rejectedCandidates", rejectedCount},
            {"inspirationAccess", {
                {"totalPins", pins.size()},
                {"textPinsUsed", pins.size()},
                {"pinImagesAvailable", pinImagesAvailable},
                {"pinImagesUsed", pinImages.size()},
                {"pinImagesSkipped", pinImagesSkipped},
                {"garmentImagesAvailable", garmentImagesAvailable},
                {"garmentImagesUsed", garmentImages.size()},
                {"garmentImagesSkipped", garmentImagesSkipped},
                {"encodedImageBytesUsed", encodedImageBytesUsed},
                {"maxEncodedImageBytes", kMaxCombinedEncodedImageBytes},
                {"note", accessNote}
            }},
            {"outfits", GeminiService::suggestionsToJson(suggestions)}
        });
    }

    // Outfit Ratings routes: GET/POST/PUT/DELETE /api/outfits/ratings
    if (routePath == "/api/outfits/ratings") {
        if (method == "GET") {
            return buildJsonResponse(200, "OK", {{"ratings", ratingManager_.getAll()}});
        }

        if (method == "POST" || method == "PUT") {
            nlohmann::json jBody;
            try {
                jBody = nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }
            if (!jBody.is_object()) {
                return buildErrorResponse(400, "Bad Request", "Expected JSON object");
            }

            std::vector<int> itemIds = parseIntArray(jBody, "itemIds");
            if (itemIds.empty()) {
                int topId = jBody.value("topId", 0);
                int bottomId = jBody.value("bottomId", 0);
                int shoesId = jBody.value("shoesId", 0);
                if (topId > 0) itemIds.push_back(topId);
                if (bottomId > 0) itemIds.push_back(bottomId);
                if (shoesId > 0) itemIds.push_back(shoesId);
            }

            if (!jBody.contains("rating") || !jBody["rating"].is_number_integer()) {
                return buildErrorResponse(400, "Bad Request", "Missing or invalid integer 'rating' (expected 1-5).");
            }
            int rating = jBody["rating"].get<int>();

            std::string outfitKey, err;
            if (!ratingManager_.setRating(manager_, itemIds, rating, outfitKey, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            if (!ratingManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting outfit rating: " + err);
            }
            return buildJsonResponse(200, "OK", {
                {"outfitKey", outfitKey},
                {"rating", rating},
                {"priorityDelta", OutfitRatingManager::priorityDeltaForRating(rating)}
            });
        }

        if (method == "DELETE") {
            std::string key = getQueryParam(queryString, "key");
            if (key.empty() && !body.empty()) {
                try {
                    auto jBody = nlohmann::json::parse(body);
                    if (jBody.is_object()) {
                        if (jBody.contains("key") && jBody["key"].is_string()) {
                            key = jBody["key"].get<std::string>();
                        } else {
                            key = OutfitRatingManager::makeKey(parseIntArray(jBody, "itemIds"));
                        }
                    }
                } catch (...) {
                    return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
                }
            }
            if (key.empty()) {
                return buildErrorResponse(400, "Bad Request", "Provide 'key' or 'itemIds' to clear rating.");
            }
            bool removed = ratingManager_.clearRating(key);
            if (removed) {
                ratingManager_.save();
            }
            return buildJsonResponse(200, "OK", {{"cleared", removed}, {"outfitKey", key}});
        }
    }

    // GET /api/outfits?occasion=...
    if (method == "GET" && routePath == "/api/outfits") {
        std::string occasionFilter = getQueryParam(queryString, "occasion");
        auto list = outfitManager_.getAll(occasionFilter);
        nlohmann::json arr = OutfitManager::outfitsToJson(list, manager_);
        for (auto& oJson : arr) {
            std::string key = oJson.value("outfitKey", "");
            oJson["rating"] = ratingManager_.getRating(key);
        }
        nlohmann::json res;
        res["outfits"] = std::move(arr);
        return buildJsonResponse(200, "OK", res);
    }

    // POST /api/outfits
    if (method == "POST" && routePath == "/api/outfits") {
        nlohmann::json jBody;
        try {
            jBody = nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }
        if (!jBody.is_object()) {
            return buildErrorResponse(400, "Bad Request", "Expected JSON object");
        }

        std::string name = jBody.value("name", "");
        std::vector<int> itemIds = parseIntArray(jBody, "itemIds");
        std::vector<std::string> occasions = parseStringArray(jBody, "occasions");
        std::string notes = jBody.value("notes", "");

        SavedOutfit created;
        std::string err;
        if (!outfitManager_.createOutfit(manager_, name, itemIds, occasions, notes, created, &err)) {
            return buildErrorResponse(400, "Bad Request", err);
        }
        if (!outfitManager_.save(&err)) {
            outfitManager_.deleteOutfit(created.id);
            return buildErrorResponse(500, "Internal Server Error", "Failed persisting outfit: " + err);
        }
        nlohmann::json createdJson = OutfitManager::outfitToJson(created, manager_);
        createdJson["rating"] = ratingManager_.getRating(createdJson.value("outfitKey", ""));
        return buildJsonResponse(201, "Created", createdJson);
    }

    // /api/outfits/{id}
    if (routePath.rfind("/api/outfits/", 0) == 0) {
        std::string idStr = routePath.substr(13);
        int id = 0;
        if (!parsePositiveIntStrict(idStr, id)) {
            return buildErrorResponse(400, "Bad Request", "Invalid outfit ID in path");
        }

        if (method == "GET") {
            const SavedOutfit* found = outfitManager_.findById(id);
            if (!found) {
                return buildErrorResponse(404, "Not Found", "Saved outfit with ID " + std::to_string(id) + " not found");
            }
            nlohmann::json j = OutfitManager::outfitToJson(*found, manager_);
            j["rating"] = ratingManager_.getRating(j.value("outfitKey", ""));
            return buildJsonResponse(200, "OK", j);
        }

        if (method == "PUT") {
            if (!outfitManager_.findById(id)) {
                return buildErrorResponse(404, "Not Found", "Saved outfit with ID " + std::to_string(id) + " not found");
            }
            nlohmann::json jBody;
            try {
                jBody = nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }
            if (!jBody.is_object()) {
                return buildErrorResponse(400, "Bad Request", "Expected JSON object");
            }

            std::string name = jBody.value("name", "");
            std::vector<int> itemIds = parseIntArray(jBody, "itemIds");
            std::vector<std::string> occasions = parseStringArray(jBody, "occasions");
            std::string notes = jBody.value("notes", "");

            SavedOutfit updated;
            std::string err;
            if (!outfitManager_.updateOutfit(manager_, id, name, itemIds, occasions, notes, updated, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            if (!outfitManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting outfit update: " + err);
            }
            nlohmann::json updatedJson = OutfitManager::outfitToJson(updated, manager_);
            updatedJson["rating"] = ratingManager_.getRating(updatedJson.value("outfitKey", ""));
            return buildJsonResponse(200, "OK", updatedJson);
        }

        if (method == "DELETE") {
            if (!outfitManager_.deleteOutfit(id)) {
                return buildErrorResponse(404, "Not Found", "Saved outfit with ID " + std::to_string(id) + " not found");
            }
            std::string err;
            if (!outfitManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting outfit deletion: " + err);
            }
            if (boardManager_.removeOutfitReference(id)) {
                boardManager_.save();
            }
            nlohmann::json res;
            res["success"] = true;
            res["deleted"] = id;
            return buildJsonResponse(200, "OK", res);
        }
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + routePath);
}

void Server::propagateOccasionRename(const std::string& oldName, const std::string& newName) {
    std::string oldLower = CSVRepository::toLower(CSVRepository::trim(oldName));
    std::vector<int> idsToCheck;
    for (const auto& itemPtr : manager_.getItems()) {
        if (itemPtr) idsToCheck.push_back(itemPtr->getId());
    }

    bool wardrobeChanged = false;
    for (int id : idsToCheck) {
        const Clothing* item = manager_.findById(id);
        if (!item) continue;
        Clothing::TagList updatedOccs = item->getOccasions();
        bool touched = false;
        for (auto& occ : updatedOccs) {
            if (CSVRepository::toLower(CSVRepository::trim(occ)) == oldLower) {
                occ = newName;
                touched = true;
            }
        }
        if (touched) {
            auto replacement = ClothingFactory::create(
                item->getType(), item->getSubtype(), item->getId(),
                item->getColor(), std::move(updatedOccs), item->getSeasons());
            if (replacement) {
                replacement->setFrontImagePath(item->getFrontImagePath());
                replacement->setBackImagePath(item->getBackImagePath());
                replacement->setMaterial(item->getMaterial());
                manager_.updateItem(std::move(replacement));
                wardrobeChanged = true;
            }
        }
    }
    if (wardrobeChanged) {
        persistWardrobe();
    }
    if (outfitManager_.renameOccasionReference(oldName, newName)) {
        outfitManager_.save();
    }
}

void Server::propagateOccasionDelete(const std::string& occasionName) {
    std::string targetLower = CSVRepository::toLower(CSVRepository::trim(occasionName));
    std::string fallbackOcc = occasionManager_.getAll().empty() ? "Casual" : occasionManager_.getAll().front();

    std::vector<int> idsToCheck;
    for (const auto& itemPtr : manager_.getItems()) {
        if (itemPtr) idsToCheck.push_back(itemPtr->getId());
    }

    bool wardrobeChanged = false;
    for (int id : idsToCheck) {
        const Clothing* item = manager_.findById(id);
        if (!item) continue;
        Clothing::TagList updatedOccs;
        bool touched = false;
        for (const auto& occ : item->getOccasions()) {
            if (CSVRepository::toLower(CSVRepository::trim(occ)) == targetLower) {
                touched = true;
            } else {
                updatedOccs.push_back(occ);
            }
        }
        if (touched) {
            if (updatedOccs.empty()) {
                updatedOccs.push_back(fallbackOcc);
            }
            auto replacement = ClothingFactory::create(
                item->getType(), item->getSubtype(), item->getId(),
                item->getColor(), std::move(updatedOccs), item->getSeasons());
            if (replacement) {
                replacement->setFrontImagePath(item->getFrontImagePath());
                replacement->setBackImagePath(item->getBackImagePath());
                replacement->setMaterial(item->getMaterial());
                manager_.updateItem(std::move(replacement));
                wardrobeChanged = true;
            }
        }
    }
    if (wardrobeChanged) {
        persistWardrobe();
    }
    if (outfitManager_.removeOccasionReference(occasionName)) {
        outfitManager_.save();
    }
}

std::string Server::handleOccasionsRoutes(
    const std::string& method,
    const std::string& routePath,
    const std::string& body) {

    // GET /api/occasions
    if (method == "GET" && routePath == "/api/occasions") {
        nlohmann::json res;
        res["occasions"] = occasionManager_.getAll();
        return buildJsonResponse(200, "OK", res);
    }

    // POST /api/occasions
    if (method == "POST" && routePath == "/api/occasions") {
        nlohmann::json jBody;
        try {
            jBody = nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }
        std::string name = jBody.is_object() ? jBody.value("name", "") : "";
        std::string canonical;
        std::string err;
        if (!occasionManager_.addOccasion(name, canonical, &err)) {
            int code = (err.find("already exists") != std::string::npos) ? 409 : 400;
            return buildErrorResponse(code, code == 409 ? "Conflict" : "Bad Request", err);
        }
        if (!occasionManager_.save(&err)) {
            return buildErrorResponse(500, "Internal Server Error", "Failed persisting occasions: " + err);
        }
        nlohmann::json res;
        res["name"] = canonical;
        res["occasions"] = occasionManager_.getAll();
        return buildJsonResponse(201, "Created", res);
    }

    // PUT /api/occasions  { "oldName": "...", "newName": "..." }
    if (method == "PUT" && routePath == "/api/occasions") {
        nlohmann::json jBody;
        try {
            jBody = nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }
        std::string oldName = jBody.is_object() ? jBody.value("oldName", "") : "";
        std::string newName = jBody.is_object() ? jBody.value("newName", "") : "";
        std::string err;
        if (!occasionManager_.renameOccasion(oldName, newName, &err)) {
            int code = (err.find("not found") != std::string::npos) ? 404 :
                       (err.find("already exists") != std::string::npos ? 409 : 400);
            return buildErrorResponse(code, "Error", err);
        }
        if (!occasionManager_.save(&err)) {
            return buildErrorResponse(500, "Internal Server Error", "Failed persisting occasions: " + err);
        }
        propagateOccasionRename(oldName, CSVRepository::trim(newName));
        nlohmann::json res;
        res["occasions"] = occasionManager_.getAll();
        return buildJsonResponse(200, "OK", res);
    }

    // DELETE /api/occasions/{name}
    if (method == "DELETE" && routePath.rfind("/api/occasions/", 0) == 0) {
        std::string rawName = routePath.substr(15);
        std::string name = urlDecode(rawName);
        std::string err;
        if (!occasionManager_.deleteOccasion(name, &err)) {
            int code = (err.find("not found") != std::string::npos) ? 404 : 400;
            return buildErrorResponse(code, code == 404 ? "Not Found" : "Bad Request", err);
        }
        if (!occasionManager_.save(&err)) {
            return buildErrorResponse(500, "Internal Server Error", "Failed persisting occasions: " + err);
        }
        propagateOccasionDelete(name);
        nlohmann::json res;
        res["success"] = true;
        res["occasions"] = occasionManager_.getAll();
        return buildJsonResponse(200, "OK", res);
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + routePath);
}

std::string Server::handleBoardsRoutes(
    const std::string& method,
    const std::string& routePath,
    const std::map<std::string, std::string>& headers,
    const std::string& body) {

    // GET /api/boards
    if (method == "GET" && routePath == "/api/boards") {
        nlohmann::json res;
        res["boards"] = BoardManager::boardsToJson(boardManager_.getAll(), manager_, outfitManager_);
        return buildJsonResponse(200, "OK", res);
    }

    // POST /api/boards
    if (method == "POST" && routePath == "/api/boards") {
        nlohmann::json jBody;
        try {
            jBody = nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }
        std::string name = jBody.is_object() ? jBody.value("name", "") : "";
        std::string desc = jBody.is_object() ? jBody.value("description", "") : "";
        InspirationBoard created;
        std::string err;
        if (!boardManager_.createBoard(name, desc, created, &err)) {
            return buildErrorResponse(400, "Bad Request", err);
        }
        if (!boardManager_.save(&err)) {
            return buildErrorResponse(500, "Internal Server Error", "Failed persisting boards: " + err);
        }
        return buildJsonResponse(201, "Created", BoardManager::boardToJson(created, manager_, outfitManager_));
    }

    if (routePath.rfind("/api/boards/", 0) == 0) {
        std::string rest = routePath.substr(12);
        auto slash1 = rest.find('/');
        std::string idStr = (slash1 == std::string::npos) ? rest : rest.substr(0, slash1);
        std::string sub = (slash1 == std::string::npos) ? "" : rest.substr(slash1);

        int boardId = 0;
        if (!parsePositiveIntStrict(idStr, boardId)) {
            return buildErrorResponse(400, "Bad Request", "Invalid board ID in path");
        }

        // GET /api/boards/{id}
        if (method == "GET" && sub.empty()) {
            const InspirationBoard* b = boardManager_.findById(boardId);
            if (!b) return buildErrorResponse(404, "Not Found", "Board not found");
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // PUT /api/boards/{id}
        if (method == "PUT" && sub.empty()) {
            if (!boardManager_.findById(boardId)) {
                return buildErrorResponse(404, "Not Found", "Board not found");
            }
            nlohmann::json jBody;
            try {
                jBody = nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }
            std::string name = jBody.value("name", "");
            std::string desc = jBody.value("description", "");
            std::vector<int> cIds, oIds;
            const std::vector<int>* cPtr = nullptr;
            const std::vector<int>* oPtr = nullptr;
            if (jBody.contains("clothingIds")) {
                cIds = parseIntArray(jBody, "clothingIds");
                cPtr = &cIds;
            }
            if (jBody.contains("outfitIds")) {
                oIds = parseIntArray(jBody, "outfitIds");
                oPtr = &oIds;
            }
            InspirationBoard updated;
            std::string err;
            if (!boardManager_.updateBoard(boardId, manager_, outfitManager_, name, desc, cPtr, oPtr, updated, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board: " + err);
            }
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(updated, manager_, outfitManager_));
        }

        // DELETE /api/boards/{id}
        if (method == "DELETE" && sub.empty()) {
            if (!boardManager_.deleteBoard(boardId, imageStorage_)) {
                return buildErrorResponse(404, "Not Found", "Board not found");
            }
            std::string err;
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board deletion: " + err);
            }
            return buildJsonResponse(200, "OK", {{"success", true}, {"deleted", boardId}});
        }

        // POST /api/boards/{id}/images
        if (method == "POST" && sub == "/images") {
            if (!boardManager_.findById(boardId)) {
                return buildErrorResponse(404, "Not Found", "Board not found");
            }
            ImageStorage::ExtractedUpload upload;
            std::string err;
            if (!ImageStorage::extractUploadFromRequest(getHeader(headers, "content-type"), body, upload, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            std::string relPath;
            if (!imageStorage_.saveImage("boards", boardId, upload.imageBytes, relPath, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            std::string note;
            auto noteIt = upload.formFields.find("note");
            if (noteIt != upload.formFields.end()) {
                note = noteIt->second;
            }
            BoardImage img;
            if (!boardManager_.addImage(boardId, relPath, note, img, &err)) {
                imageStorage_.deleteImage(relPath);
                return buildErrorResponse(400, "Bad Request", err);
            }
            if (!boardManager_.save(&err)) {
                imageStorage_.deleteImage(relPath);
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board image: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(201, "Created", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // PUT/DELETE /api/boards/{id}/images/{imageId}
        if (sub.rfind("/images/", 0) == 0) {
            int imageId = 0;
            if (!parsePositiveIntStrict(sub.substr(8), imageId)) {
                return buildErrorResponse(400, "Bad Request", "Invalid image ID");
            }
            if (method == "PUT") {
                nlohmann::json jBody;
                try {
                    jBody = nlohmann::json::parse(body);
                } catch (...) {
                    return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
                }
                BoardImage outImg;
                std::string err;
                if (!boardManager_.updateImageNote(boardId, imageId, jBody.value("note", ""), outImg, &err)) {
                    return buildErrorResponse(404, "Not Found", err);
                }
                if (!boardManager_.save(&err)) {
                    return buildErrorResponse(500, "Internal Server Error", "Failed persisting note: " + err);
                }
                const InspirationBoard* b = boardManager_.findById(boardId);
                return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
            }
            if (method == "DELETE") {
                std::string err;
                if (!boardManager_.removeImage(boardId, imageId, imageStorage_, &err)) {
                    return buildErrorResponse(404, "Not Found", err);
                }
                if (!boardManager_.save(&err)) {
                    return buildErrorResponse(500, "Internal Server Error", "Failed persisting image deletion: " + err);
                }
                const InspirationBoard* b = boardManager_.findById(boardId);
                return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
            }
        }

        // POST /api/boards/{id}/notes
        if (method == "POST" && sub == "/notes") {
            nlohmann::json jBody;
            try {
                jBody = nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }
            BoardNote note;
            std::string err;
            if (!boardManager_.addNote(boardId, jBody.value("text", ""), note, &err)) {
                int code = (err.find("not found") != std::string::npos) ? 404 : 400;
                return buildErrorResponse(code, code == 404 ? "Not Found" : "Bad Request", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting note: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(201, "Created", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // DELETE /api/boards/{id}/notes/{noteId}
        if (method == "DELETE" && sub.rfind("/notes/", 0) == 0) {
            int noteId = 0;
            if (!parsePositiveIntStrict(sub.substr(7), noteId)) {
                return buildErrorResponse(400, "Bad Request", "Invalid note ID");
            }
            std::string err;
            if (!boardManager_.removeNote(boardId, noteId, &err)) {
                return buildErrorResponse(404, "Not Found", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting note deletion: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // POST /api/boards/{id}/items
        if (method == "POST" && sub == "/items") {
            nlohmann::json jBody;
            try {
                jBody = nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }
            int clothingId = jBody.value("clothingId", 0);
            std::string err;
            if (!boardManager_.attachClothingItem(boardId, manager_, clothingId, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board item: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // DELETE /api/boards/{id}/items/{clothingId}
        if (method == "DELETE" && sub.rfind("/items/", 0) == 0) {
            int clothingId = 0;
            if (!parsePositiveIntStrict(sub.substr(7), clothingId)) {
                return buildErrorResponse(400, "Bad Request", "Invalid clothing ID");
            }
            std::string err;
            if (!boardManager_.detachClothingItem(boardId, clothingId, &err)) {
                return buildErrorResponse(404, "Not Found", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board item removal: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // POST /api/boards/{id}/outfits
        if (method == "POST" && sub == "/outfits") {
            nlohmann::json jBody;
            try {
                jBody = nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }
            int outfitId = jBody.value("outfitId", 0);
            std::string err;
            if (!boardManager_.attachOutfit(boardId, outfitManager_, outfitId, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board outfit: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }

        // DELETE /api/boards/{id}/outfits/{outfitId}
        if (method == "DELETE" && sub.rfind("/outfits/", 0) == 0) {
            int outfitId = 0;
            if (!parsePositiveIntStrict(sub.substr(9), outfitId)) {
                return buildErrorResponse(400, "Bad Request", "Invalid outfit ID");
            }
            std::string err;
            if (!boardManager_.detachOutfit(boardId, outfitId, &err)) {
                return buildErrorResponse(404, "Not Found", err);
            }
            if (!boardManager_.save(&err)) {
                return buildErrorResponse(500, "Internal Server Error", "Failed persisting board outfit removal: " + err);
            }
            const InspirationBoard* b = boardManager_.findById(boardId);
            return buildJsonResponse(200, "OK", BoardManager::boardToJson(*b, manager_, outfitManager_));
        }
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + routePath);
}

std::string Server::handleAiRoutes(
    const std::string& method,
    const std::string& routePath,
    const std::map<std::string, std::string>& headers,
    const std::string& body) {

    // GET /api/ai/status
    if (method == "GET" && routePath == "/api/ai/status") {
        return buildJsonResponse(200, "OK", {
            {"configured", GeminiService::isConfigured()},
            {"model", GeminiService::getConfiguredModel()},
            {"provider", "gemini"}
        });
    }

    // POST /api/ai/extract-attributes
    if (method == "POST" && routePath == "/api/ai/extract-attributes") {
        std::string ct = CSVRepository::toLower(getHeader(headers, "content-type"));
        std::string imgBytes, mimeType, backImgBytes, backMimeType, textHint;

        if (ct.find("multipart/form-data") != std::string::npos || ct.find("image/") != std::string::npos) {
            ImageStorage::ExtractedUpload upload;
            std::string err;
            if (!ImageStorage::extractUploadFromRequest(getHeader(headers, "content-type"), body, upload, &err)) {
                return buildErrorResponse(400, "Bad Request", err);
            }

            std::string frontCandidate;
            auto frontIt = upload.fileParts.find("frontImage");
            if (frontIt != upload.fileParts.end() && !frontIt->second.empty()) {
                frontCandidate = frontIt->second;
            } else if (!upload.imageBytes.empty()) {
                frontCandidate = std::move(upload.imageBytes);
            }
            if (!frontCandidate.empty()) {
                std::string ext;
                if (!ImageStorage::validateImageBytes(frontCandidate, ext, mimeType, &err)) {
                    return buildErrorResponse(400, "Bad Request", err);
                }
                imgBytes = std::move(frontCandidate);
            }

            auto backIt = upload.fileParts.find("backImage");
            if (backIt != upload.fileParts.end() && !backIt->second.empty()) {
                std::string backExt;
                if (!ImageStorage::validateImageBytes(backIt->second, backExt, backMimeType, &err)) {
                    return buildErrorResponse(400, "Bad Request", err);
                }
                backImgBytes = backIt->second;
            }

            if (imgBytes.empty() && backImgBytes.empty()) {
                return buildErrorResponse(400, "Bad Request", "No image file provided in multipart upload.");
            }

            auto hintIt = upload.formFields.find("description");
            if (hintIt != upload.formFields.end()) textHint = hintIt->second;
            auto hintIt2 = upload.formFields.find("hint");
            if (textHint.empty() && hintIt2 != upload.formFields.end()) textHint = hintIt2->second;
        } else {
            nlohmann::json jBody;
            try {
                jBody = body.empty() ? nlohmann::json::object() : nlohmann::json::parse(body);
            } catch (...) {
                return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
            }

            if (jBody.contains("data") && jBody["data"].is_string()) {
                ImageStorage::ExtractedUpload upload;
                std::string err;
                if (!ImageStorage::extractUploadFromRequest("application/json", body, upload, &err)) {
                    return buildErrorResponse(400, "Bad Request", err);
                }
                std::string ext;
                if (!ImageStorage::validateImageBytes(upload.imageBytes, ext, mimeType, &err)) {
                    return buildErrorResponse(400, "Bad Request", err);
                }
                imgBytes = std::move(upload.imageBytes);
            }
            if (jBody.contains("backData") && jBody["backData"].is_string()) {
                nlohmann::json backPayload = {{"data", jBody["backData"]}};
                ImageStorage::ExtractedUpload backUpload;
                std::string err;
                if (!ImageStorage::extractUploadFromRequest("application/json", backPayload.dump(), backUpload, &err)) {
                    return buildErrorResponse(400, "Bad Request", err);
                }
                std::string backExt;
                if (!ImageStorage::validateImageBytes(backUpload.imageBytes, backExt, backMimeType, &err)) {
                    return buildErrorResponse(400, "Bad Request", err);
                }
                backImgBytes = std::move(backUpload.imageBytes);
            }
            if (imgBytes.empty() && backImgBytes.empty() && jBody.contains("clothingId") && jBody["clothingId"].is_number_integer()) {
                int cid = jBody["clothingId"].get<int>();
                const Clothing* item = manager_.findById(cid);
                if (!item) {
                    return buildErrorResponse(404, "Not Found", "Clothing item not found");
                }
                if (!item->getFrontImagePath().empty()) {
                    imageStorage_.readImage(item->getFrontImagePath(), imgBytes, mimeType, nullptr);
                }
                if (!item->getBackImagePath().empty()) {
                    imageStorage_.readImage(item->getBackImagePath(), backImgBytes, backMimeType, nullptr);
                }
            }

            textHint = jBody.value("description", jBody.value("hint", ""));
        }

        ExtractedClothingAttributes attrs;
        auto result = GeminiService::extractClothingAttributes(
            imgBytes, mimeType, textHint, occasionManager_.getAll(), attrs, backImgBytes, backMimeType);
        if (!result.ok) {
            return buildJsonResponse(result.httpStatus, "Error", {
                {"error", result.error},
                {"fallbackAvailable", true}
            });
        }

        return buildJsonResponse(200, "OK", {
            {"attributes", GeminiService::attributesToJson(attrs)}
        });
    }

    // POST /api/ai/suggest-outfits
    if (method == "POST" && routePath == "/api/ai/suggest-outfits") {
        nlohmann::json jBody;
        try {
            jBody = body.empty() ? nlohmann::json::object() : nlohmann::json::parse(body);
        } catch (...) {
            return buildErrorResponse(400, "Bad Request", "Malformed JSON payload");
        }

        std::string occasion = jBody.value("occasion", "");
        std::string season = jBody.value("season", "");
        std::string userPrompt = jBody.value("prompt", "");
        int maxResults = jBody.value("maxResults", 4);
        std::vector<int> anchorItemIds = parseIntArray(jBody, "anchorItemIds");
        if (anchorItemIds.empty()) {
            anchorItemIds = parseIntArray(jBody, "itemIds");
        }

        std::vector<GeminiOutfitSuggestion> suggestions;
        auto result = GeminiService::suggestOutfits(
            manager_, occasion, season, userPrompt, maxResults, suggestions, &ratingManager_, anchorItemIds);
        if (!result.ok) {
            return buildJsonResponse(result.httpStatus, "Error", {
                {"error", result.error},
                {"fallbackAvailable", true}
            });
        }

        return buildJsonResponse(200, "OK", {
            {"outfits", GeminiService::suggestionsToJson(suggestions)}
        });
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + routePath);
}

std::string Server::handlePinterestRoutes(
    const std::string& method,
    const std::string& routePath,
    const std::string& queryString) {

    // GET /api/pinterest/status
    if (method == "GET" && routePath == "/api/pinterest/status") {
        auto s = pinterestService_.getStatus();
        return buildJsonResponse(200, "OK", {
            {"configured", s.configured},
            {"connected", s.connected},
            {"hasRefreshToken", s.hasRefreshToken},
            {"expiresAt", s.expiresAt},
            {"scope", s.scope},
            {"redirectUri", s.redirectUri},
            {"sandbox", s.sandbox}
        });
    }

    // GET /api/pinterest/auth-url or POST /api/pinterest/connect
    if ((method == "GET" && routePath == "/api/pinterest/auth-url") ||
        (method == "POST" && routePath == "/api/pinterest/connect")) {
        std::string authUrl;
        auto res = pinterestService_.createAuthorizationUrl(authUrl);
        if (!res.ok) {
            return buildErrorResponse(res.httpStatus, "Error", res.error);
        }
        return buildJsonResponse(200, "OK", {{"authUrl", authUrl}});
    }

    // GET /api/pinterest/callback
    if (method == "GET" && routePath == "/api/pinterest/callback") {
        std::string oauthErr = getQueryParam(queryString, "error");
        std::string oauthErrDesc = getQueryParam(queryString, "error_description");
        if (!oauthErr.empty()) {
            std::string msg = oauthErrDesc.empty() ? oauthErr : (oauthErr + ": " + oauthErrDesc);
            std::string html =
                "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Pinterest Connection Failed</title></head>"
                "<body style='font-family:system-ui,sans-serif;padding:2rem;max-width:520px;margin:auto;'>"
                "<h2>Pinterest connection cancelled or failed</h2>"
                "<p>" + escapeHtml(msg) + "</p>"
                "<p><a href='/'>Return to Smart Wardrobe</a></p>"
                "<script>if(window.opener){window.opener.postMessage({type:'pinterest-oauth',ok:false},window.location.origin);}</script>"
                "</body></html>";
            return buildHttpResponse(400, "Bad Request", "text/html; charset=utf-8", html);
        }

        std::string code = getQueryParam(queryString, "code");
        std::string state = getQueryParam(queryString, "state");
        auto res = pinterestService_.handleOAuthCallback(code, state);
        if (!res.ok) {
            std::string html =
                "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Pinterest OAuth Error</title></head>"
                "<body style='font-family:system-ui,sans-serif;padding:2rem;max-width:520px;margin:auto;'>"
                "<h2>Could not complete Pinterest authorization</h2>"
                "<p>" + escapeHtml(res.error) + "</p>"
                "<p><a href='/'>Return to Smart Wardrobe</a></p>"
                "<script>if(window.opener){window.opener.postMessage({type:'pinterest-oauth',ok:false},window.location.origin);}</script>"
                "</body></html>";
            return buildHttpResponse(res.httpStatus, "Error", "text/html; charset=utf-8", html);
        }

        std::string html =
            "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Pinterest Connected</title></head>"
            "<body style='font-family:system-ui,sans-serif;padding:2rem;max-width:520px;margin:auto;'>"
            "<h2>Pinterest connected</h2>"
            "<p>Smart Wardrobe can now read your boards and Pins (`boards:read`, `pins:read`). You can close this window.</p>"
            "<p><a href='/'>Return to Smart Wardrobe</a></p>"
            "<script>if(window.opener){window.opener.postMessage({type:'pinterest-oauth',ok:true},window.location.origin);window.close();}</script>"
            "</body></html>";
        return buildHttpResponse(200, "OK", "text/html; charset=utf-8", html);
    }

    // POST /api/pinterest/refresh
    if (method == "POST" && routePath == "/api/pinterest/refresh") {
        auto res = pinterestService_.refreshAccessToken();
        if (!res.ok) {
            return buildErrorResponse(res.httpStatus, "Error", res.error);
        }
        auto s = pinterestService_.getStatus();
        return buildJsonResponse(200, "OK", {
            {"connected", s.connected},
            {"expiresAt", s.expiresAt},
            {"scope", s.scope}
        });
    }

    // POST /api/pinterest/disconnect
    if (method == "POST" && routePath == "/api/pinterest/disconnect") {
        pinterestService_.disconnect();
        return buildJsonResponse(200, "OK", {{"connected", false}});
    }

    // GET /api/pinterest/boards
    if (method == "GET" && routePath == "/api/pinterest/boards") {
        std::vector<PinterestBoardSummary> boards;
        auto res = pinterestService_.listBoards(boards);
        if (!res.ok) {
            return buildErrorResponse(res.httpStatus, "Error", res.error);
        }
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& b : boards) {
            arr.push_back({
                {"id", b.id},
                {"name", b.name},
                {"description", b.description},
                {"pinCount", b.pinCount},
                {"privacy", b.privacy},
                {"imageUrl", b.imageUrl}
            });
        }
        return buildJsonResponse(200, "OK", {{"boards", arr}});
    }

    // GET /api/pinterest/boards/{boardId}/pins
    if (method == "GET" && routePath.rfind("/api/pinterest/boards/", 0) == 0) {
        std::string rest = routePath.substr(22);
        auto slash = rest.find('/');
        if (slash != std::string::npos && rest.substr(slash) == "/pins") {
            std::string boardId = rest.substr(0, slash);
            std::vector<PinterestPin> pins;
            auto res = pinterestService_.listBoardPins(boardId, pins, 25);
            if (!res.ok) {
                return buildErrorResponse(res.httpStatus, "Error", res.error);
            }
            std::size_t imageCount = 0;
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& p : pins) {
                if (!p.imageUrl.empty()) ++imageCount;
                arr.push_back({
                    {"id", p.id},
                    {"title", p.title},
                    {"description", p.description},
                    {"altText", p.altText},
                    {"link", p.link},
                    {"dominantColor", p.dominantColor},
                    {"mediaType", p.mediaType},
                    {"imageUrl", p.imageUrl}
                });
            }
            return buildJsonResponse(200, "OK", {
                {"boardId", boardId},
                {"pins", arr},
                {"accessSummary", {
                    {"totalPins", pins.size()},
                    {"pinsWithImages", imageCount},
                    {"maxImagesSentToGemini", 4}
                }}
            });
        }
    }

    return buildErrorResponse(404, "Not Found", "Endpoint not found: " + method + " " + routePath);
}

} // namespace smartwardrobe
