#pragma once

#include <cstddef>
#include <string>

namespace smartwardrobe {

/**
 * Lightweight Windows WinINet HTTPS client for server-side API integrations
 * (Gemini API and Pinterest API v5).
 */
class HttpClient {
public:
    struct Response {
        bool transportOk = false;
        int statusCode = 0;
        std::string body;
        std::string error;
    };

    /**
     * Performs an HTTPS request to host:443 + path.
     * `headers` should contain CRLF-separated header lines if non-empty.
     */
    static Response request(
        const std::string& method,
        const std::string& host,
        const std::string& path,
        const std::string& headers,
        const std::string& body,
        std::size_t maxResponseBytes = 4 * 1024 * 1024,
        int connectTimeoutMs = 10000,
        int ioTimeoutMs = 30000);

    /**
     * Parses an https:// URL into host and path, and executes a GET request
     * when the host satisfies an allowed-host check.
     */
    static bool parseHttpsUrl(
        const std::string& url,
        std::string& outHost,
        std::string& outPath);

    static std::string urlEncode(const std::string& value);
};

} // namespace smartwardrobe
