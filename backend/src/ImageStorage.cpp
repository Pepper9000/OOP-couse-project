#include "ImageStorage.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace smartwardrobe {

namespace {

std::atomic<unsigned long long> g_uploadSeq{0};

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string trimAscii(const std::string& s) {
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

bool createDirSingle(const std::string& path) {
    if (path.empty()) return false;
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return _mkdir(path.c_str()) == 0;
#else
    struct stat st;
    if (stat(path.c_str(), &st) == 0) {
        return S_ISDIR(st.st_mode);
    }
    return mkdir(path.c_str(), 0755) == 0;
#endif
}

bool createDirRecursive(const std::string& dirPath) {
    if (dirPath.empty()) return false;
    std::string norm = dirPath;
    std::replace(norm.begin(), norm.end(), '\\', '/');
    while (norm.size() > 1 && norm.back() == '/') {
        norm.pop_back();
    }

    std::string current;
    std::size_t idx = 0;
    // Handle Windows drive prefix like "C:/"
    if (norm.size() >= 2 && norm[1] == ':') {
        current = norm.substr(0, 2);
        idx = 2;
        if (idx < norm.size() && norm[idx] == '/') {
            current += '/';
            ++idx;
        }
    } else if (!norm.empty() && norm[0] == '/') {
        current = "/";
        idx = 1;
    }

    while (idx <= norm.size()) {
        auto slash = norm.find('/', idx);
        std::string part = (slash == std::string::npos) ? norm.substr(idx) : norm.substr(idx, slash - idx);
        if (!part.empty()) {
            if (!current.empty() && current.back() != '/') {
                current += '/';
            }
            current += part;
            if (!createDirSingle(current)) {
                return false;
            }
        }
        if (slash == std::string::npos) break;
        idx = slash + 1;
    }
    return true;
}

bool isValidFilenameChar(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) || c == '_' || c == '-' || c == '.';
}

std::string extractHeaderParam(const std::string& headerLine, const std::string& paramName) {
    std::string lowerLine = toLowerAscii(headerLine);
    std::string needle = toLowerAscii(paramName) + "=";
    std::size_t searchFrom = 0;
    std::size_t pos = std::string::npos;
    while (searchFrom < lowerLine.size()) {
        pos = lowerLine.find(needle, searchFrom);
        if (pos == std::string::npos) return "";
        if (pos == 0 || lowerLine[pos - 1] == ';' || lowerLine[pos - 1] == ' ' || lowerLine[pos - 1] == '\t') {
            break;
        }
        searchFrom = pos + 1;
    }
    if (pos == std::string::npos) return "";
    pos += needle.size();
    if (pos >= headerLine.size()) return "";
    if (headerLine[pos] == '"') {
        ++pos;
        std::size_t end = headerLine.find('"', pos);
        if (end == std::string::npos) return "";
        return headerLine.substr(pos, end - pos);
    }
    std::size_t end = headerLine.find_first_of("; \t\r\n", pos);
    if (end == std::string::npos) return headerLine.substr(pos);
    return headerLine.substr(pos, end - pos);
}

} // namespace

ImageStorage::ImageStorage(std::string baseUploadDir)
    : baseUploadDir_(std::move(baseUploadDir)) {}

const std::string& ImageStorage::getBaseUploadDir() const {
    return baseUploadDir_;
}

void ImageStorage::setBaseUploadDir(std::string dir) {
    baseUploadDir_ = std::move(dir);
}

bool ImageStorage::ensureDirectories(std::string* error) const {
    if (!createDirRecursive(baseUploadDir_) ||
        !createDirRecursive(baseUploadDir_ + "/clothes") ||
        !createDirRecursive(baseUploadDir_ + "/boards")) {
        if (error) {
            *error = "Failed creating upload directories under: " + baseUploadDir_;
        }
        return false;
    }
    return true;
}

bool ImageStorage::validateImageBytes(
    const std::string& bytes,
    std::string& outExtension,
    std::string& outMimeType,
    std::string* error) {

    if (bytes.empty()) {
        if (error) *error = "Uploaded image is empty.";
        return false;
    }
    if (bytes.size() > kMaxImageBytes) {
        if (error) {
            *error = "Image exceeds maximum allowed size of 5 MB.";
        }
        return false;
    }

    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    std::size_t n = bytes.size();

    // JPEG: FF D8 FF
    if (n >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        outExtension = ".jpg";
        outMimeType = "image/jpeg";
        return true;
    }

    // PNG: 89 50 4E 47 0D 0A 1A 0A
    if (n >= 8 && data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47 &&
        data[4] == 0x0D && data[5] == 0x0A && data[6] == 0x1A && data[7] == 0x0A) {
        outExtension = ".png";
        outMimeType = "image/png";
        return true;
    }

    // WebP: RIFF....WEBP
    if (n >= 12 &&
        data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' &&
        data[8] == 'W' && data[9] == 'E' && data[10] == 'B' && data[11] == 'P') {
        outExtension = ".webp";
        outMimeType = "image/webp";
        return true;
    }

    if (error) {
        *error = "Unsupported image format. Only JPEG, PNG, and WebP images are allowed.";
    }
    return false;
}

bool ImageStorage::extractUploadFromRequest(
    const std::string& contentTypeHeader,
    const std::string& body,
    ExtractedUpload& out,
    std::string* error,
    bool requireImage) {

    out = ExtractedUpload{};
    std::string ctLower = toLowerAscii(contentTypeHeader);

    // 1. multipart/form-data
    if (ctLower.find("multipart/form-data") != std::string::npos) {
        std::string boundary = extractHeaderParam(contentTypeHeader, "boundary");
        if (boundary.empty()) {
            if (error) *error = "Missing multipart boundary in Content-Type header.";
            return false;
        }

        std::string delim = "--" + boundary;
        std::size_t pos = body.find(delim);
        if (pos == std::string::npos) {
            if (error) *error = "Malformed multipart payload: boundary not found.";
            return false;
        }

        while (pos != std::string::npos) {
            pos += delim.size();
            if (pos + 2 <= body.size() && body.compare(pos, 2, "--") == 0) {
                break; // Closing boundary
            }
            if (pos + 2 <= body.size() && body.compare(pos, 2, "\r\n") == 0) {
                pos += 2;
            } else if (pos < body.size() && body[pos] == '\n') {
                pos += 1;
            }

            std::size_t headerEnd = body.find("\r\n\r\n", pos);
            std::size_t headerDelimLen = 4;
            if (headerEnd == std::string::npos) {
                headerEnd = body.find("\n\n", pos);
                headerDelimLen = 2;
            }
            if (headerEnd == std::string::npos) {
                break;
            }

            std::string partHeaders = body.substr(pos, headerEnd - pos);
            std::size_t contentStart = headerEnd + headerDelimLen;

            std::size_t nextBoundary = body.find("\r\n" + delim, contentStart);
            std::size_t contentEnd = nextBoundary;
            if (nextBoundary == std::string::npos) {
                nextBoundary = body.find("\n" + delim, contentStart);
                contentEnd = nextBoundary;
            }
            if (nextBoundary == std::string::npos) {
                nextBoundary = body.find(delim, contentStart);
                contentEnd = nextBoundary;
            }
            if (contentEnd == std::string::npos) {
                if (error) *error = "Malformed multipart payload: unclosed part.";
                return false;
            }

            std::string partData = body.substr(contentStart, contentEnd - contentStart);
            std::string fieldName = extractHeaderParam(partHeaders, "name");
            std::string filename = extractHeaderParam(partHeaders, "filename");

            if (!filename.empty() || fieldName == "image" || fieldName == "file" ||
                fieldName == "frontImage" || fieldName == "backImage") {
                if (!fieldName.empty()) {
                    out.fileParts[fieldName] = partData;
                }
                if (fieldName != "backImage" &&
                    (out.imageBytes.empty() || fieldName == "image" || fieldName == "file" || fieldName == "frontImage")) {
                    out.imageBytes = std::move(partData);
                    out.originalFilename = filename;
                }
            } else if (!fieldName.empty()) {
                out.formFields[fieldName] = partData;
            }

            pos = body.find(delim, contentEnd);
        }

        if (requireImage && out.imageBytes.empty() && out.fileParts.empty()) {
            if (error) *error = "No image file provided in multipart upload.";
            return false;
        }
        return true;
    }

    // 2. JSON base64 payload: { "data": "data:image/png;base64,...", "note": "..." }
    if (ctLower.find("application/json") != std::string::npos || (!body.empty() && body[0] == '{')) {
        nlohmann::json j;
        try {
            j = nlohmann::json::parse(body);
        } catch (...) {
            if (error) *error = "Malformed JSON image upload payload.";
            return false;
        }
        if (!j.is_object() || !j.contains("data") || !j["data"].is_string()) {
            if (error) *error = "JSON upload must contain string field 'data'.";
            return false;
        }
        std::string b64 = j["data"].get<std::string>();
        auto commaPos = b64.find(",");
        if (b64.rfind("data:", 0) == 0 && commaPos != std::string::npos) {
            b64 = b64.substr(commaPos + 1);
        }
        if (!base64Decode(b64, out.imageBytes) || out.imageBytes.empty()) {
            if (error) *error = "Invalid base64 image data.";
            return false;
        }
        if (j.contains("filename") && j["filename"].is_string()) {
            out.originalFilename = j["filename"].get<std::string>();
        }
        if (j.contains("note") && j["note"].is_string()) {
            out.formFields["note"] = j["note"].get<std::string>();
        }
        if (j.contains("side") && j["side"].is_string()) {
            out.formFields["side"] = j["side"].get<std::string>();
        }
        return true;
    }

    // 3. Raw binary image upload (image/jpeg, image/png, image/webp)
    if (ctLower.find("image/") != std::string::npos) {
        if (body.empty()) {
            if (error) *error = "Empty binary image body.";
            return false;
        }
        out.imageBytes = body;
        return true;
    }

    if (error) *error = "Unsupported Content-Type for image upload. Use multipart/form-data, JSON base64, or image/*.";
    return false;
}

bool ImageStorage::saveImage(
    const std::string& category,
    int ownerId,
    const std::string& bytes,
    std::string& outRelativePath,
    std::string* error) const {

    if (category != "clothes" && category != "boards") {
        if (error) *error = "Invalid image storage category.";
        return false;
    }

    std::string ext, mime;
    if (!validateImageBytes(bytes, ext, mime, error)) {
        return false;
    }

    if (!ensureDirectories(error)) {
        return false;
    }

    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    unsigned long long seq = ++g_uploadSeq;

    std::string prefix = (category == "clothes") ? "item_" : "board_";
    std::string filename = prefix + std::to_string(ownerId) + "_" + std::to_string(nowMs) + "_" + std::to_string(seq) + ext;
    std::string relPath = category + "/" + filename;
    std::string fullPath = baseUploadDir_ + "/" + relPath;

    std::ofstream out(fullPath.c_str(), std::ios::binary);
    if (!out.is_open()) {
        if (error) *error = "Cannot open upload destination file for writing.";
        return false;
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out.good()) {
        if (error) *error = "Failed writing uploaded image to disk.";
        out.close();
        std::remove(fullPath.c_str());
        return false;
    }
    out.close();
    if (out.fail()) {
        if (error) *error = "Failed finalizing uploaded image file.";
        std::remove(fullPath.c_str());
        return false;
    }

    outRelativePath = std::move(relPath);
    return true;
}

bool ImageStorage::isSafeRelativePath(const std::string& relativePath) {
    if (relativePath.empty() || relativePath.size() > 160) {
        return false;
    }
    if (relativePath.find("..") != std::string::npos ||
        relativePath.find('\\') != std::string::npos ||
        relativePath.find(':') != std::string::npos ||
        relativePath.find('\0') != std::string::npos) {
        return false;
    }

    std::string filename;
    if (relativePath.rfind("clothes/", 0) == 0) {
        filename = relativePath.substr(8);
    } else if (relativePath.rfind("boards/", 0) == 0) {
        filename = relativePath.substr(7);
    } else {
        return false;
    }

    if (filename.empty() || filename.front() == '.' || filename.find('/') != std::string::npos) {
        return false;
    }

    for (char c : filename) {
        if (!isValidFilenameChar(c)) {
            return false;
        }
    }

    return !mimeTypeForPath(filename).empty();
}

std::string ImageStorage::mimeTypeForPath(const std::string& path) {
    std::string lower = toLowerAscii(path);
    auto dot = lower.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = lower.substr(dot);
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".png") return "image/png";
    if (ext == ".webp") return "image/webp";
    return "";
}

bool ImageStorage::readImage(
    const std::string& relativePath,
    std::string& outBytes,
    std::string& outMimeType,
    std::string* error) const {

    if (!isSafeRelativePath(relativePath)) {
        if (error) *error = "Invalid image path.";
        return false;
    }

    std::string mime = mimeTypeForPath(relativePath);
    if (mime.empty()) {
        if (error) *error = "Unsupported image file extension.";
        return false;
    }

    std::string fullPath = baseUploadDir_ + "/" + relativePath;
    std::ifstream in(fullPath.c_str(), std::ios::binary);
    if (!in.is_open()) {
        if (error) *error = "Image not found.";
        return false;
    }

    std::ostringstream ss;
    ss << in.rdbuf();
    outBytes = ss.str();
    if (outBytes.empty()) {
        if (error) *error = "Image file is empty.";
        return false;
    }
    outMimeType = std::move(mime);
    return true;
}

bool ImageStorage::deleteImage(const std::string& relativePath) const {
    if (relativePath.empty() || !isSafeRelativePath(relativePath)) {
        return false;
    }
    std::string fullPath = baseUploadDir_ + "/" + relativePath;
    return std::remove(fullPath.c_str()) == 0;
}

std::string ImageStorage::base64Encode(const std::string& rawBytes) {
    static const char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((rawBytes.size() + 2) / 3) * 4);

    std::size_t i = 0;
    const auto* bytes = reinterpret_cast<const unsigned char*>(rawBytes.data());
    while (i < rawBytes.size()) {
        unsigned int a = bytes[i++];
        bool hasB = i < rawBytes.size();
        unsigned int b = hasB ? bytes[i++] : 0;
        bool hasC = i < rawBytes.size();
        unsigned int c = hasC ? bytes[i++] : 0;

        unsigned int triple = (a << 16) | (b << 8) | c;
        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back(hasB ? kTable[(triple >> 6) & 0x3F] : '=');
        out.push_back(hasC ? kTable[triple & 0x3F] : '=');
    }
    return out;
}

bool ImageStorage::base64Decode(const std::string& encoded, std::string& outBytes) {
    outBytes.clear();
    static int decodeTable[256];
    static bool initialized = false;
    if (!initialized) {
        std::fill(std::begin(decodeTable), std::end(decodeTable), -1);
        const std::string chars =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int idx = 0; idx < 64; ++idx) {
            decodeTable[static_cast<unsigned char>(chars[idx])] = idx;
        }
        initialized = true;
    }

    unsigned int val = 0;
    int valb = -8;
    for (unsigned char c : encoded) {
        if (std::isspace(c) || c == '=') continue;
        int d = decodeTable[c];
        if (d == -1) return false;
        val = (val << 6) + static_cast<unsigned int>(d);
        valb += 6;
        if (valb >= 0) {
            outBytes.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return true;
}

} // namespace smartwardrobe
