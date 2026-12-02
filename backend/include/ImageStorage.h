#pragma once

#include <cstddef>
#include <map>
#include <string>

namespace smartwardrobe {

/**
 * Handles validation, safe local storage, and safe retrieval of uploaded images
 * for wardrobe items and inspiration boards.
 */
class ImageStorage {
public:
    static constexpr std::size_t kMaxImageBytes = 5 * 1024 * 1024; // 5 MB

    struct ExtractedUpload {
        std::string imageBytes;
        std::string originalFilename;
        std::map<std::string, std::string> formFields;
        std::map<std::string, std::string> fileParts;
    };

    explicit ImageStorage(std::string baseUploadDir = "backend/data/uploads");

    const std::string& getBaseUploadDir() const;
    void setBaseUploadDir(std::string dir);

    /**
     * Ensures the upload root and subdirectories ("clothes", "boards") exist.
     */
    bool ensureDirectories(std::string* error = nullptr) const;

    /**
     * Validates image size (1..5MB) and magic bytes (JPEG, PNG, WebP).
     * On success, sets `outExtension` (e.g. ".jpg", ".png", ".webp") and `outMimeType`.
     */
    static bool validateImageBytes(
        const std::string& bytes,
        std::string& outExtension,
        std::string& outMimeType,
        std::string* error = nullptr);

    /**
     * Extracts image bytes and optional form fields from multipart/form-data,
     * JSON base64 payload, or raw image/* request body.
     */
    static bool extractUploadFromRequest(
        const std::string& contentTypeHeader,
        const std::string& body,
        ExtractedUpload& out,
        std::string* error = nullptr,
        bool requireImage = true);

    /**
     * Saves validated image bytes under `<baseUploadDir>/<category>/` using a safe
     * generated filename. Returns relative path (e.g. "clothes/item_1_...jpg").
     */
    bool saveImage(
        const std::string& category,
        int ownerId,
        const std::string& bytes,
        std::string& outRelativePath,
        std::string* error = nullptr) const;

    /**
     * Validates that a relative image path is strictly inside "clothes/" or "boards/"
     * with safe filename characters and no traversal sequences.
     */
    static bool isSafeRelativePath(const std::string& relativePath);

    /**
     * Reads a stored image safely from disk, returning its raw bytes and MIME type.
     */
    bool readImage(
        const std::string& relativePath,
        std::string& outBytes,
        std::string& outMimeType,
        std::string* error = nullptr) const;

    /**
     * Deletes a stored image safely if it exists. Ignores empty paths.
     */
    bool deleteImage(const std::string& relativePath) const;

    /**
     * Base64 encoding and decoding utilities (reused by Gemini inline_data).
     */
    static std::string base64Encode(const std::string& rawBytes);
    static bool base64Decode(const std::string& encoded, std::string& outBytes);
    static std::string mimeTypeForPath(const std::string& path);

private:
    std::string baseUploadDir_;
};

} // namespace smartwardrobe
