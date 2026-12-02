#pragma once

#include "Outfit.h"
#include "OutfitRating.h"
#include "PinterestService.h"
#include "WardrobeManager.h"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace smartwardrobe {

struct ExtractedClothingAttributes {
    std::string type;
    std::string subtype;
    std::string color;
    std::string material;
    std::vector<std::string> occasions;
    std::vector<std::string> seasons;
    std::string notes;
};

struct PinReference {
    std::string pinId;
    std::string title;
    std::string link;
    std::string imageUrl;
    std::string note;
};

struct GarmentImagePayload {
    int clothingId = 0;
    std::string side; // "front" or "back"
    std::string label;
    std::string mimeType;
    std::string bytes;
};

struct GeminiOutfitSuggestion {
    int topId = 0;
    int bottomId = 0;
    int shoesId = 0;
    std::string outfitKey;
    int rating = 0;
    std::string title;
    std::string topDescription;
    std::string bottomDescription;
    std::string shoesDescription;
    int score = 0;
    int rankScore = 0;
    std::vector<std::string> reasons;
    std::vector<PinReference> pinRefs;
};

/**
 * Server-side Gemini API integration layer.
 * Reads GEMINI_API_KEY from environment variables only and strictly validates
 * all AI outputs against controlled wardrobe vocabulary, live item IDs,
 * occasion/season filters, and RecommendationEngine compatibility rules.
 */
class GeminiService {
public:
    struct ServiceResult {
        bool ok = false;
        int httpStatus = 200;
        std::string error;
    };

    static bool isConfigured();
    static std::string getConfiguredModel();

    static ServiceResult extractClothingAttributes(
        const std::string& imageBytes,
        const std::string& mimeType,
        const std::string& textHint,
        const std::vector<std::string>& availableOccasions,
        ExtractedClothingAttributes& outAttributes,
        const std::string& backImageBytes = "",
        const std::string& backMimeType = "");

    static ServiceResult suggestOutfits(
        const WardrobeManager& wardrobe,
        const std::string& occasion,
        const std::string& season,
        const std::string& userPrompt,
        int maxResults,
        std::vector<GeminiOutfitSuggestion>& outSuggestions,
        const OutfitRatingManager* ratings = nullptr,
        const std::vector<int>& anchorItemIds = {});

    /**
     * Generates Pinterest-inspired outfits using a free-tier Gemini model.
     * Includes garment material and optional front/back photos when available.
     * Validates all returned item IDs, optional anchor constraints, occasion/season
     * suitability, RecommendationEngine compatibility rules, and referenced Pin IDs,
     * then applies bounded rating priority adjustments.
     */
    static ServiceResult suggestPinterestInspiredOutfits(
        const WardrobeManager& wardrobe,
        const std::string& occasion,
        const std::string& season,
        const std::string& boardName,
        const std::vector<PinterestPin>& pins,
        const std::vector<PinImagePayload>& pinImages,
        const std::string& userPrompt,
        int maxResults,
        std::vector<GeminiOutfitSuggestion>& outSuggestions,
        int* outRejectedCount = nullptr,
        const OutfitRatingManager* ratings = nullptr,
        const std::vector<GarmentImagePayload>& garmentImages = {},
        const std::vector<int>& anchorItemIds = {});

    static nlohmann::json attributesToJson(const ExtractedClothingAttributes& attrs);
    static nlohmann::json suggestionsToJson(const std::vector<GeminiOutfitSuggestion>& suggestions);
};

} // namespace smartwardrobe
