#pragma once

#include "WardrobeManager.h"

#include <map>
#include <string>
#include <vector>

namespace smartwardrobe {

/**
 * Persists and evaluates 1-5 star outfit ratings keyed by a canonical,
 * sorted clothing item ID key (e.g. "1|5|9").
 */
class OutfitRatingManager {
public:
    explicit OutfitRatingManager(std::string filePath = "backend/data/ratings.csv");

    const std::string& getFilePath() const;
    void setFilePath(std::string filePath);

    static std::string makeKey(int topId, int bottomId, int shoesId);
    static std::string makeKey(const std::vector<int>& itemIds);

    /**
     * Bounded score adjustment for a 1-5 star rating.
     * Unrated (0) and 3-star ratings return 0 (never penalizing unrated outfits).
     */
    static int priorityDeltaForRating(int rating);
    static std::string ratingReasonText(int rating);

    bool load(const WardrobeManager& wardrobe, std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;

    bool setRating(
        const WardrobeManager& wardrobe,
        const std::vector<int>& itemIds,
        int rating,
        std::string& outKey,
        std::string* error = nullptr);

    bool clearRating(const std::string& key);
    int getRating(const std::string& key) const;
    const std::map<std::string, int>& getAll() const;

    bool removeClothingReference(int clothingId);

private:
    struct RatingEntry {
        int rating = 0;
        std::string updatedAt;
    };

    std::string filePath_;
    std::map<std::string, int> ratings_;
    std::map<std::string, std::string> updatedAts_;

    static std::string currentTimestampIso();
    static bool keyReferencesItem(const std::string& key, int clothingId);
    static bool parseKeyIds(const std::string& key, std::vector<int>& outIds);
};

} // namespace smartwardrobe
