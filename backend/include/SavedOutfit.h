#pragma once

#include "WardrobeManager.h"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace smartwardrobe {

/**
 * Represents a user-created custom outfit referencing existing WardrobeManager item IDs.
 * Never duplicates Clothing records; stores ID references only.
 */
struct SavedOutfit {
    int id = 0;
    std::string name;
    std::vector<int> itemIds;
    std::vector<std::string> occasions;
    std::string notes;
};

/**
 * Manages CRUD, reference integrity against WardrobeManager, occasion filtering,
 * and CSV persistence for custom SavedOutfit records.
 */
class OutfitManager {
public:
    explicit OutfitManager(std::string filePath = "backend/data/outfits.csv");

    const std::string& getFilePath() const;
    void setFilePath(std::string filePath);

    bool load(const WardrobeManager& wardrobe, std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;

    bool createOutfit(
        const WardrobeManager& wardrobe,
        const std::string& name,
        const std::vector<int>& itemIds,
        const std::vector<std::string>& occasions,
        const std::string& notes,
        SavedOutfit& outCreated,
        std::string* error = nullptr);

    bool updateOutfit(
        const WardrobeManager& wardrobe,
        int id,
        const std::string& name,
        const std::vector<int>& itemIds,
        const std::vector<std::string>& occasions,
        const std::string& notes,
        SavedOutfit& outUpdated,
        std::string* error = nullptr);

    bool deleteOutfit(int id);
    const SavedOutfit* findById(int id) const;
    std::vector<SavedOutfit> getAll(const std::string& occasionFilter = "") const;
    std::size_t size() const;

    /**
     * Removes a deleted clothing item ID from all saved outfits to prevent
     * dangling or corrupted references. Returns true if any outfit changed.
     */
    bool removeClothingReference(int clothingId);

    /**
     * Propagates occasion renames or deletions across saved outfits.
     */
    bool renameOccasionReference(const std::string& oldName, const std::string& newName);
    bool removeOccasionReference(const std::string& occasionName);

    static nlohmann::json outfitToJson(const SavedOutfit& outfit, const WardrobeManager& wardrobe);
    static nlohmann::json outfitsToJson(const std::vector<SavedOutfit>& outfits, const WardrobeManager& wardrobe);

private:
    std::string filePath_;
    std::vector<SavedOutfit> outfits_;

    int assignNextId() const;
    static bool validateAndDeduplicateItems(
        const WardrobeManager& wardrobe,
        const std::vector<int>& rawItemIds,
        std::vector<int>& outCleanIds,
        std::string* error);
    static std::vector<std::string> normalizeOccasions(const std::vector<std::string>& rawOccasions);
};

} // namespace smartwardrobe
