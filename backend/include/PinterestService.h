#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace smartwardrobe {

struct PinterestBoardSummary {
    std::string id;
    std::string name;
    std::string description;
    int pinCount = 0;
    std::string privacy;
    std::string imageUrl;
};

struct PinterestPin {
    std::string id;
    std::string title;
    std::string description;
    std::string altText;
    std::string link;
    std::string dominantColor;
    std::string mediaType;
    std::string imageUrl;
};

struct PinImagePayload {
    std::string pinId;
    std::string title;
    std::string mimeType;
    std::string bytes;
};

/**
 * Pinterest API v5 OAuth 2.0 client and board/Pin reader.
 * Reads app credentials from environment variables only, requests minimal
 * read scopes ("boards:read,pins:read"), and persists OAuth tokens encrypted
 * via Windows DPAPI in a gitignored local path.
 */
class PinterestService {
public:
    struct ServiceResult {
        bool ok = false;
        int httpStatus = 200;
        std::string error;
    };

    struct Status {
        bool configured = false;
        bool connected = false;
        bool hasRefreshToken = false;
        std::int64_t expiresAt = 0;
        std::string scope;
        std::string redirectUri;
        bool sandbox = false;
    };

    explicit PinterestService(std::string tokenFilePath = "backend/data/.secrets/pinterest_tokens.dpapi",
                              int defaultPort = 18080);

    void setTokenFilePath(std::string path);
    const std::string& getTokenFilePath() const;
    void setDefaultPort(int port);

    static bool isConfigured();
    static bool useSandbox();
    std::string getRedirectUri() const;

    /**
     * Loads encrypted OAuth tokens from disk (if present).
     */
    bool loadStoredTokens();

    Status getStatus() const;

    /**
     * Generates an OAuth 2.0 authorization URL with CSRF state for boards:read,pins:read.
     */
    ServiceResult createAuthorizationUrl(std::string& outAuthUrl);

    /**
     * Validates state and exchanges an authorization code for access + refresh tokens.
     */
    ServiceResult handleOAuthCallback(const std::string& code, const std::string& state);

    /**
     * Refreshes the access token using the stored refresh token.
     */
    ServiceResult refreshAccessToken();

    /**
     * Clears in-memory tokens and deletes the encrypted token file.
     */
    bool disconnect();

    /**
     * Lists boards from Pinterest API v5 (GET /v5/boards).
     */
    ServiceResult listBoards(std::vector<PinterestBoardSummary>& outBoards);

    /**
     * Lists Pins on a selected board (GET /v5/boards/{board_id}/pins).
     */
    ServiceResult listBoardPins(
        const std::string& boardId,
        std::vector<PinterestPin>& outPins,
        int pageSize = 25);

    /**
     * Safely downloads up to `maxImages` Pin thumbnail images from *.pinimg.com
     * within strict byte limits and magic-byte validation. Failures are non-fatal;
     * text metadata remains available and skipped count is reported when requested.
     */
    static std::vector<PinImagePayload> fetchSafePinImages(
        const std::vector<PinterestPin>& pins,
        std::size_t maxImages = 4,
        std::size_t maxPerImageBytes = 1536 * 1024,
        std::size_t maxTotalRawBytes = 1650 * 1024,
        int* outSkippedCount = nullptr);

    static bool isValidBoardId(const std::string& boardId);

private:
    struct TokenBundle {
        std::string accessToken;
        std::string refreshToken;
        std::string tokenType;
        std::string scope;
        std::int64_t expiresAt = 0;
    };

    std::string tokenFilePath_;
    int defaultPort_;
    TokenBundle tokens_;
    std::string pendingState_;
    std::int64_t pendingStateExpiresAt_ = 0;

    std::string getApiHost() const;
    ServiceResult ensureValidAccessToken();
    ServiceResult exchangeTokenForm(const std::string& formBody);
    ServiceResult callPinterestGet(const std::string& path, std::string& outJsonBody);
    bool saveStoredTokens() const;
};

} // namespace smartwardrobe
