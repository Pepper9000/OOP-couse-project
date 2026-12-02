#include "HttpClient.h"

#include <cctype>
#include <cstdio>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <wininet.h>
#endif

namespace smartwardrobe {

namespace {

#ifdef _WIN32
struct WinInetHandle {
    HINTERNET handle = nullptr;
    ~WinInetHandle() {
        if (handle) InternetCloseHandle(handle);
    }
};
#endif

} // namespace

HttpClient::Response HttpClient::request(
    const std::string& method,
    const std::string& host,
    const std::string& path,
    const std::string& headers,
    const std::string& body,
    std::size_t maxResponseBytes,
    int connectTimeoutMs,
    int ioTimeoutMs) {

    Response res;
#ifdef _WIN32
    WinInetHandle hInternet{InternetOpenA("SmartWardrobe/1.0", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0)};
    if (!hInternet.handle) {
        res.error = "Failed to initialize HTTPS client (WinINet).";
        return res;
    }

    DWORD cTimeout = static_cast<DWORD>(connectTimeoutMs);
    DWORD rwTimeout = static_cast<DWORD>(ioTimeoutMs);
    InternetSetOptionA(hInternet.handle, INTERNET_OPTION_CONNECT_TIMEOUT, &cTimeout, sizeof(cTimeout));
    InternetSetOptionA(hInternet.handle, INTERNET_OPTION_SEND_TIMEOUT, &rwTimeout, sizeof(rwTimeout));
    InternetSetOptionA(hInternet.handle, INTERNET_OPTION_RECEIVE_TIMEOUT, &rwTimeout, sizeof(rwTimeout));

    WinInetHandle hConnect{InternetConnectA(
        hInternet.handle,
        host.c_str(),
        INTERNET_DEFAULT_HTTPS_PORT,
        nullptr,
        nullptr,
        INTERNET_SERVICE_HTTP,
        0,
        0)};
    if (!hConnect.handle) {
        res.error = "Failed to connect over HTTPS to " + host + ".";
        return res;
    }

    WinInetHandle hRequest{HttpOpenRequestA(
        hConnect.handle,
        method.c_str(),
        path.c_str(),
        nullptr,
        nullptr,
        nullptr,
        INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE,
        0)};
    if (!hRequest.handle) {
        res.error = "Failed to create HTTPS request for " + host + ".";
        return res;
    }

    const char* hdrPtr = headers.empty() ? nullptr : headers.c_str();
    DWORD hdrLen = static_cast<DWORD>(headers.size());
    void* bodyPtr = body.empty() ? nullptr : const_cast<char*>(body.data());
    DWORD bodyLen = static_cast<DWORD>(body.size());

    BOOL sent = HttpSendRequestA(hRequest.handle, hdrPtr, hdrLen, bodyPtr, bodyLen);
    if (!sent) {
        DWORD errCode = GetLastError();
        res.error = "HTTPS network error communicating with " + host + " (WinINet error " + std::to_string(errCode) + ").";
        return res;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    HttpQueryInfoA(hRequest.handle, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &statusCode, &statusSize, nullptr);

    std::string respBody;
    char buf[8192];
    DWORD bytesRead = 0;
    while (InternetReadFile(hRequest.handle, buf, sizeof(buf), &bytesRead) && bytesRead > 0) {
        if (respBody.size() + bytesRead > maxResponseBytes) {
            res.error = "Response exceeded maximum allowed byte limit.";
            return res;
        }
        respBody.append(buf, bytesRead);
    }

    res.transportOk = true;
    res.statusCode = static_cast<int>(statusCode);
    res.body = std::move(respBody);
    return res;
#else
    (void)method;
    (void)host;
    (void)path;
    (void)headers;
    (void)body;
    (void)maxResponseBytes;
    (void)connectTimeoutMs;
    (void)ioTimeoutMs;
    res.error = "HTTPS client is only implemented for Windows WinINet in this build.";
    return res;
#endif
}

bool HttpClient::parseHttpsUrl(
    const std::string& url,
    std::string& outHost,
    std::string& outPath) {

    const std::string prefix = "https://";
    if (url.rfind(prefix, 0) != 0) {
        return false;
    }
    std::size_t hostStart = prefix.size();
    std::size_t pathStart = url.find('/', hostStart);
    if (pathStart == std::string::npos) {
        outHost = url.substr(hostStart);
        outPath = "/";
    } else {
        outHost = url.substr(hostStart, pathStart - hostStart);
        outPath = url.substr(pathStart);
    }
    return !outHost.empty() && outHost.find(' ') == std::string::npos &&
           outHost.find('@') == std::string::npos && outHost.find(':') == std::string::npos;
}

std::string HttpClient::urlEncode(const std::string& value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;

    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else {
            escaped << std::uppercase << '%' << std::setw(2) << static_cast<int>(c) << std::nouppercase;
        }
    }
    return escaped.str();
}

} // namespace smartwardrobe
