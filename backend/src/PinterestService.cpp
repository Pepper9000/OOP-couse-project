#include "PinterestService.h"
#include "CSVRepository.h"
#include "HttpClient.h"
#include "ImageStorage.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#include <direct.h>
#endif

namespace smartwardrobe {

namespace {

constexpr const char* kRequiredScopes = "boards:read,pins:read";

std::string getEnvTrimmed(const char* name) {
    const char* raw = std::getenv(name);
    if (!raw) return "";
    return CSVRepository::trim(raw);
}

std::int64_t nowEpochSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string generateRandomHex(std::size_t numBytes = 16) {
    std::vector<unsigned char> buf(numBytes, 0);
    bool generated = false;
#ifdef _WIN32
    HCRYPTPROV hProv = 0;
    if (CryptAcquireContextA(&hProv, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        if (CryptGenRandom(hProv, static_cast<DWORD>(buf.size()), buf.data())) {
            generated = true;
        }
        CryptReleaseContext(hProv, 0);
    }
#endif
    if (!generated) {
        std::random_device rd;
        for (auto& b : buf) {
            b = static_cast<unsigned char>(rd() & 0xFF);
        }
    }

    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(buf.size() * 2);
    for (unsigned char b : buf) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

bool ensureParentDirectory(const std::string& filePath) {
    std::string norm = filePath;
    std::replace(norm.begin(), norm.end(), '\\', '/');
    auto slash = norm.rfind('/');
    if (slash == std::string::npos) return true;
    std::string dir = norm.substr(0, slash);
    if (dir.empty()) return true;

    std::string current;
    std::size_t idx = 0;
    if (dir.size() >= 2 && dir[1] == ':') {
        current = dir.substr(0, 2);
        idx = 2;
        if (idx < dir.size() && dir[idx] == '/') {
            current += '/';
            ++idx;
        }
    } else if (dir[0] == '/') {
        current = "/";
        idx = 1;
    }

    while (idx <= dir.size()) {
        auto nextSlash = dir.find('/', idx);
        std::string part = (nextSlash == std::string::npos) ? dir.substr(idx) : dir.substr(idx, nextSlash - idx);
        if (!part.empty()) {
            if (!current.empty() && current.back() != '/') current += '/';
            current += part;
#ifdef _WIN32
            DWORD attrs = GetFileAttributesA(current.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                if (_mkdir(current.c_str()) != 0) return false;
            } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                return false;
            }
#endif
        }
        if (nextSlash == std::string::npos) break;
        idx = nextSlash + 1;
    }
    return true;
}

bool protectBytes(const std::string& plaintext, std::string& outCiphertext) {
#ifdef _WIN32
    DATA_BLOB inBlob;
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));
    inBlob.cbData = static_cast<DWORD>(plaintext.size());

    DATA_BLOB outBlob;
    outBlob.pbData = nullptr;
    outBlob.cbData = 0;

    if (!CryptProtectData(&inBlob, L"SmartWardrobePinterestOAuth", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }
    outCiphertext.assign(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
#else
    (void)plaintext;
    (void)outCiphertext;
    return false;
#endif
}

bool unprotectBytes(const std::string& ciphertext, std::string& outPlaintext) {
#ifdef _WIN32
    DATA_BLOB inBlob;
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(ciphertext.data()));
    inBlob.cbData = static_cast<DWORD>(ciphertext.size());

    DATA_BLOB outBlob;
    outBlob.pbData = nullptr;
    outBlob.cbData = 0;

    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }
    outPlaintext.assign(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    volatile unsigned char* p = reinterpret_cast<volatile unsigned char*>(outBlob.pbData);
    for (DWORD i = 0; i < outBlob.cbData; ++i) {
        p[i] = 0;
    }
    LocalFree(outBlob.pbData);
    return true;
#else
    (void)ciphertext;
    (void)outPlaintext;
    return false;
#endif
}

bool isAllowedPinterestImageHost(const std::string& host) {
    std::string low = CSVRepository::toLower(host);
    if (low == "i.pinimg.com") return true;
    const std::string suffix = ".pinimg.com";
    return low.size() > suffix.size() &&
           low.compare(low.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string pickBestPinImageUrl(const nlohmann::json& pinObj) {
    if (!pinObj.contains("media") || !pinObj["media"].is_object()) return "";
    const auto& media = pinObj["media"];
    if (!media.contains("images") || !media["images"].is_object()) return "";
    const auto& images = media["images"];

    static const char* kPreferredKeys[] = {"600x", "400x300", "1200x", "originals", "150x150"};
    for (const char* key : kPreferredKeys) {
        if (images.contains(key) && images[key].is_object() &&
            images[key].contains("url") && images[key]["url"].is_string()) {
            return images[key]["url"].get<std::string>();
        }
    }
    for (auto it = images.begin(); it != images.end(); ++it) {
        if (it.value().is_object() && it.value().contains("url") && it.value()["url"].is_string()) {
            return it.value()["url"].get<std::string>();
        }
    }
    return "";
}

std::string extractPinterestApiError(const std::string& body, int statusCode) {
    std::string msg = "Pinterest API returned HTTP " + std::to_string(statusCode);
    try {
        auto j = nlohmann::json::parse(body);
        if (j.is_object()) {
            if (j.contains("message") && j["message"].is_string()) {
                msg += ": " + j["message"].get<std::string>();
            } else if (j.contains("error_description") && j["error_description"].is_string()) {
                msg += ": " + j["error_description"].get<std::string>();
            } else if (j.contains("error") && j["error"].is_string()) {
                msg += ": " + j["error"].get<std::string>();
            }
        }
    } catch (...) {
    }
    return msg;
}

} // namespace

PinterestService::PinterestService(std::string tokenFilePath, int defaultPort)
    : tokenFilePath_(std::move(tokenFilePath)),
      defaultPort_(defaultPort) {}

void PinterestService::setTokenFilePath(std::string path) {
    tokenFilePath_ = std::move(path);
}

const std::string& PinterestService::getTokenFilePath() const {
    return tokenFilePath_;
}

void PinterestService::setDefaultPort(int port) {
    defaultPort_ = port;
}

bool PinterestService::isConfigured() {
    return !getEnvTrimmed("PINTEREST_CLIENT_ID").empty() &&
           !getEnvTrimmed("PINTEREST_CLIENT_SECRET").empty();
}

bool PinterestService::useSandbox() {
    std::string val = CSVRepository::toLower(getEnvTrimmed("PINTEREST_USE_SANDBOX"));
    return val == "1" || val == "true" || val == "yes";
}

std::string PinterestService::getApiHost() const {
    return useSandbox() ? "api-sandbox.pinterest.com" : "api.pinterest.com";
}

std::string PinterestService::getRedirectUri() const {
    std::string envUri = getEnvTrimmed("PINTEREST_REDIRECT_URI");
    if (!envUri.empty()) return envUri;
    return "http://localhost:" + std::to_string(defaultPort_) + "/api/pinterest/callback";
}

bool PinterestService::isValidBoardId(const std::string& boardId) {
    if (boardId.empty() || boardId.size() > 128) return false;
    for (unsigned char c : boardId) {
        if (!std::isalnum(c) && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

bool PinterestService::loadStoredTokens() {
    tokens_ = TokenBundle{};
    std::ifstream in(tokenFilePath_.c_str(), std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string encrypted = ss.str();
    if (encrypted.empty()) return false;

    std::string plaintext;
    if (!unprotectBytes(encrypted, plaintext)) {
        return false;
    }

    try {
        auto j = nlohmann::json::parse(plaintext);
        if (!j.is_object()) return false;
        tokens_.accessToken = j.value("access_token", "");
        tokens_.refreshToken = j.value("refresh_token", "");
        tokens_.tokenType = j.value("token_type", "bearer");
        tokens_.scope = j.value("scope", "");
        tokens_.expiresAt = j.value("expires_at", static_cast<std::int64_t>(0));
        return !tokens_.accessToken.empty();
    } catch (...) {
        tokens_ = TokenBundle{};
        return false;
    }
}

bool PinterestService::saveStoredTokens() const {
    if (!ensureParentDirectory(tokenFilePath_)) {
        return false;
    }
    nlohmann::json j = {
        {"access_token", tokens_.accessToken},
        {"refresh_token", tokens_.refreshToken},
        {"token_type", tokens_.tokenType},
        {"scope", tokens_.scope},
        {"expires_at", tokens_.expiresAt}
    };
    std::string ciphertext;
    if (!protectBytes(j.dump(), ciphertext)) {
        return false;
    }
    return CSVRepository::writeFileAtomic(tokenFilePath_, ciphertext, nullptr);
}

PinterestService::Status PinterestService::getStatus() const {
    Status s;
    s.configured = isConfigured();
    s.connected = !tokens_.accessToken.empty();
    s.hasRefreshToken = !tokens_.refreshToken.empty();
    s.expiresAt = tokens_.expiresAt;
    s.scope = tokens_.scope;
    s.redirectUri = getRedirectUri();
    s.sandbox = useSandbox();
    return s;
}

PinterestService::ServiceResult PinterestService::createAuthorizationUrl(std::string& outAuthUrl) {
    outAuthUrl.clear();
    if (!isConfigured()) {
        return ServiceResult{false, 503,
            "Pinterest OAuth is not configured on the server. Set PINTEREST_CLIENT_ID and PINTEREST_CLIENT_SECRET."};
    }

    pendingState_ = generateRandomHex(16);
    pendingStateExpiresAt_ = nowEpochSeconds() + 600; // 10 minutes

    std::string clientId = getEnvTrimmed("PINTEREST_CLIENT_ID");
    std::string redirectUri = getRedirectUri();

    outAuthUrl = "https://www.pinterest.com/oauth/?client_id=" + HttpClient::urlEncode(clientId) +
                 "&redirect_uri=" + HttpClient::urlEncode(redirectUri) +
                 "&response_type=code" +
                 "&scope=" + HttpClient::urlEncode(kRequiredScopes) +
                 "&state=" + HttpClient::urlEncode(pendingState_);

    return ServiceResult{true, 200, ""};
}

PinterestService::ServiceResult PinterestService::exchangeTokenForm(const std::string& formBody) {
    std::string clientId = getEnvTrimmed("PINTEREST_CLIENT_ID");
    std::string clientSecret = getEnvTrimmed("PINTEREST_CLIENT_SECRET");
    if (clientId.empty() || clientSecret.empty()) {
        return ServiceResult{false, 503,
            "Pinterest OAuth credentials (PINTEREST_CLIENT_ID / PINTEREST_CLIENT_SECRET) are not configured."};
    }

    std::string basicCreds = ImageStorage::base64Encode(clientId + ":" + clientSecret);
    std::string headers =
        "Authorization: Basic " + basicCreds + "\r\n"
        "Content-Type: application/x-www-form-urlencoded\r\n";

    auto httpRes = HttpClient::request(
        "POST",
        getApiHost(),
        "/v5/oauth/token",
        headers,
        formBody);
    if (!httpRes.transportOk) {
        return ServiceResult{false, 502, httpRes.error};
    }

    if (httpRes.statusCode < 200 || httpRes.statusCode >= 300) {
        int code = (httpRes.statusCode == 401 || httpRes.statusCode == 400) ? httpRes.statusCode : 502;
        return ServiceResult{false, code, extractPinterestApiError(httpRes.body, httpRes.statusCode)};
    }

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(httpRes.body);
    } catch (...) {
        return ServiceResult{false, 502, "Received malformed JSON from Pinterest token endpoint."};
    }

    if (!parsed.is_object() || !parsed.contains("access_token") || !parsed["access_token"].is_string()) {
        return ServiceResult{false, 502, "Pinterest token response did not include an access token."};
    }

    tokens_.accessToken = parsed["access_token"].get<std::string>();
    if (parsed.contains("refresh_token") && parsed["refresh_token"].is_string() &&
        !parsed["refresh_token"].get<std::string>().empty()) {
        tokens_.refreshToken = parsed["refresh_token"].get<std::string>();
    }
    tokens_.tokenType = parsed.value("token_type", "bearer");
    if (parsed.contains("scope") && parsed["scope"].is_string()) {
        tokens_.scope = parsed["scope"].get<std::string>();
    } else if (tokens_.scope.empty()) {
        tokens_.scope = kRequiredScopes;
    }
    std::int64_t expiresIn = parsed.value("expires_in", static_cast<std::int64_t>(3600));
    tokens_.expiresAt = nowEpochSeconds() + std::max<std::int64_t>(60, expiresIn);

    if (!saveStoredTokens()) {
        return ServiceResult{false, 500, "Failed saving encrypted Pinterest OAuth tokens locally."};
    }
    return ServiceResult{true, 200, ""};
}

PinterestService::ServiceResult PinterestService::handleOAuthCallback(
    const std::string& code,
    const std::string& state) {

    if (!isConfigured()) {
        return ServiceResult{false, 503, "Pinterest OAuth credentials are not configured on the server."};
    }
    if (CSVRepository::trim(code).empty()) {
        return ServiceResult{false, 400, "Missing OAuth authorization code."};
    }
    if (pendingState_.empty() || nowEpochSeconds() > pendingStateExpiresAt_ || state != pendingState_) {
        pendingState_.clear();
        return ServiceResult{false, 400, "Invalid or expired OAuth state parameter. Please start Pinterest connection again."};
    }
    pendingState_.clear();
    pendingStateExpiresAt_ = 0;

    std::string form =
        "grant_type=authorization_code"
        "&code=" + HttpClient::urlEncode(code) +
        "&redirect_uri=" + HttpClient::urlEncode(getRedirectUri());

    return exchangeTokenForm(form);
}

PinterestService::ServiceResult PinterestService::refreshAccessToken() {
    if (tokens_.refreshToken.empty()) {
        return ServiceResult{false, 401, "No Pinterest refresh token is available. Reconnect your Pinterest account."};
    }
    std::string form =
        "grant_type=refresh_token"
        "&refresh_token=" + HttpClient::urlEncode(tokens_.refreshToken);
    return exchangeTokenForm(form);
}

bool PinterestService::disconnect() {
    tokens_ = TokenBundle{};
    pendingState_.clear();
    pendingStateExpiresAt_ = 0;
    std::remove(tokenFilePath_.c_str());
    return true;
}

PinterestService::ServiceResult PinterestService::ensureValidAccessToken() {
    if (tokens_.accessToken.empty()) {
        return ServiceResult{false, 401, "Pinterest account is not connected. Connect Pinterest first."};
    }
    if (tokens_.expiresAt > 0 && nowEpochSeconds() + 60 >= tokens_.expiresAt) {
        if (!tokens_.refreshToken.empty()) {
            return refreshAccessToken();
        }
        return ServiceResult{false, 401, "Pinterest access token expired. Reconnect your Pinterest account."};
    }
    return ServiceResult{true, 200, ""};
}

PinterestService::ServiceResult PinterestService::callPinterestGet(
    const std::string& path,
    std::string& outJsonBody) {

    ServiceResult tokenCheck = ensureValidAccessToken();
    if (!tokenCheck.ok) {
        return tokenCheck;
    }

    auto execute = [&](const std::string& accessTok) {
        std::string headers = "Authorization: Bearer " + accessTok + "\r\n";
        return HttpClient::request("GET", getApiHost(), path, headers, "");
    };

    HttpClient::Response httpRes = execute(tokens_.accessToken);
    if (!httpRes.transportOk) {
        return ServiceResult{false, 502, httpRes.error};
    }

    if (httpRes.statusCode == 401 && !tokens_.refreshToken.empty()) {
        ServiceResult ref = refreshAccessToken();
        if (ref.ok) {
            httpRes = execute(tokens_.accessToken);
            if (!httpRes.transportOk) {
                return ServiceResult{false, 502, httpRes.error};
            }
        }
    }

    if (httpRes.statusCode < 200 || httpRes.statusCode >= 300) {
        int code = (httpRes.statusCode == 401 || httpRes.statusCode == 403 ||
                    httpRes.statusCode == 404 || httpRes.statusCode == 429)
                       ? httpRes.statusCode
                       : 502;
        return ServiceResult{false, code, extractPinterestApiError(httpRes.body, httpRes.statusCode)};
    }

    outJsonBody = std::move(httpRes.body);
    return ServiceResult{true, 200, ""};
}

PinterestService::ServiceResult PinterestService::listBoards(std::vector<PinterestBoardSummary>& outBoards) {
    outBoards.clear();
    std::string body;
    ServiceResult res = callPinterestGet("/v5/boards?page_size=50", body);
    if (!res.ok) return res;

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(body);
    } catch (...) {
        return ServiceResult{false, 502, "Received malformed JSON from Pinterest boards endpoint."};
    }

    if (!parsed.is_object() || !parsed.contains("items") || !parsed["items"].is_array()) {
        return ServiceResult{false, 502, "Pinterest boards response missing 'items' array."};
    }

    for (const auto& item : parsed["items"]) {
        if (!item.is_object()) continue;
        std::string id = item.value("id", "");
        std::string name = CSVRepository::trim(item.value("name", ""));
        if (id.empty() || name.empty()) continue;

        PinterestBoardSummary b;
        b.id = std::move(id);
        b.name = std::move(name);
        if (item.contains("description") && item["description"].is_string()) {
            b.description = CSVRepository::trim(item["description"].get<std::string>());
        }
        b.pinCount = item.value("pin_count", 0);
        if (item.contains("privacy") && item["privacy"].is_string()) {
            b.privacy = item["privacy"].get<std::string>();
        }
        if (item.contains("media") && item["media"].is_object() &&
            item["media"].contains("image_cover_url") && item["media"]["image_cover_url"].is_string()) {
            b.imageUrl = item["media"]["image_cover_url"].get<std::string>();
        }
        outBoards.push_back(std::move(b));
    }

    return ServiceResult{true, 200, ""};
}

PinterestService::ServiceResult PinterestService::listBoardPins(
    const std::string& boardId,
    std::vector<PinterestPin>& outPins,
    int pageSize) {

    outPins.clear();
    if (!isValidBoardId(boardId)) {
        return ServiceResult{false, 400, "Invalid Pinterest board ID."};
    }

    int clampedSize = std::max(1, std::min(50, pageSize));
    std::string path = "/v5/boards/" + boardId + "/pins?page_size=" + std::to_string(clampedSize);

    std::string body;
    ServiceResult res = callPinterestGet(path, body);
    if (!res.ok) return res;

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(body);
    } catch (...) {
        return ServiceResult{false, 502, "Received malformed JSON from Pinterest pins endpoint."};
    }

    if (!parsed.is_object() || !parsed.contains("items") || !parsed["items"].is_array()) {
        return ServiceResult{false, 502, "Pinterest pins response missing 'items' array."};
    }

    for (const auto& item : parsed["items"]) {
        if (!item.is_object()) continue;
        PinterestPin pin;
        pin.id = item.value("id", "");
        if (pin.id.empty()) continue;
        if (item.contains("title") && item["title"].is_string()) {
            pin.title = CSVRepository::trim(item["title"].get<std::string>());
        }
        if (item.contains("description") && item["description"].is_string()) {
            pin.description = CSVRepository::trim(item["description"].get<std::string>());
        }
        if (item.contains("alt_text") && item["alt_text"].is_string()) {
            pin.altText = CSVRepository::trim(item["alt_text"].get<std::string>());
        }
        if (item.contains("link") && item["link"].is_string()) {
            pin.link = CSVRepository::trim(item["link"].get<std::string>());
        }
        if (item.contains("dominant_color") && item["dominant_color"].is_string()) {
            pin.dominantColor = CSVRepository::trim(item["dominant_color"].get<std::string>());
        }
        if (item.contains("media") && item["media"].is_object() &&
            item["media"].contains("media_type") && item["media"]["media_type"].is_string()) {
            pin.mediaType = item["media"]["media_type"].get<std::string>();
        }
        pin.imageUrl = pickBestPinImageUrl(item);
        outPins.push_back(std::move(pin));
    }

    return ServiceResult{true, 200, ""};
}

std::vector<PinImagePayload> PinterestService::fetchSafePinImages(
    const std::vector<PinterestPin>& pins,
    std::size_t maxImages,
    std::size_t maxPerImageBytes,
    std::size_t maxTotalRawBytes,
    int* outSkippedCount) {

    std::vector<PinImagePayload> out;
    std::size_t totalBytes = 0;
    int skipped = 0;

    for (const auto& pin : pins) {
        if (pin.imageUrl.empty()) continue;
        if (out.size() >= maxImages) {
            ++skipped;
            continue;
        }

        std::string host, path;
        if (!HttpClient::parseHttpsUrl(pin.imageUrl, host, path) || !isAllowedPinterestImageHost(host)) {
            ++skipped;
            continue;
        }

        auto res = HttpClient::request(
            "GET", host, path, "", "", maxPerImageBytes, 6000, 10000);
        if (!res.transportOk || res.statusCode < 200 || res.statusCode >= 300) {
            ++skipped;
            continue;
        }
        if (res.body.size() > maxPerImageBytes || totalBytes + res.body.size() > maxTotalRawBytes) {
            ++skipped;
            continue;
        }

        std::string ext, mime;
        if (!ImageStorage::validateImageBytes(res.body, ext, mime, nullptr)) {
            ++skipped;
            continue;
        }

        totalBytes += res.body.size();
        out.push_back(PinImagePayload{pin.id, pin.title, mime, std::move(res.body)});
    }
    if (outSkippedCount) {
        *outSkippedCount = skipped;
    }
    return out;
}

} // namespace smartwardrobe
