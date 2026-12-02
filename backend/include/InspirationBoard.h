#pragma once

#include "ImageStorage.h"
#include "SavedOutfit.h"
#include "WardrobeManager.h"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace smartwardrobe {

struct BoardImage {
    int id = 0;
    std::string imagePath;
    std::string note;
};

struct BoardNote {
    int id = 0;
    std::string text;
};

struct InspirationBoard {
    int id = 0;
    std::string name;
    std::string description;
    std::vector<BoardImage> images;
    std::vector<BoardNote> notes;
    std::vector<int> clothingIds;
    std::vector<int> outfitIds;
};

struct SimilarityQuery {
    int excludeClothingId = 0;
    std::string type;
    std::string subtype;
    std::string color;
    std::vector<std::string> occasions;
    std::vector<std::string> seasons;
    int maxResults = 8;
};

struct SimilarItemMatch {
    const Clothing* item = nullptr;
    int score = 0;
    std::vector<std::string> reasons;
};

/**
 * Manages user-created inspiration boards (local uploaded images, notes,
 * associated wardrobe items & saved outfits) and attribute-based similarity search.
 */
class BoardManager {
public:
    explicit BoardManager(std::string filePath = "backend/data/boards.json");

    const std::string& getFilePath() const;
    void setFilePath(std::string filePath);

    bool load(const WardrobeManager& wardrobe, const OutfitManager& outfits, std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;

    bool createBoard(const std::string& name, const std::string& description, InspirationBoard& outBoard, std::string* error = nullptr);
    bool updateBoard(
        int boardId,
        const WardrobeManager& wardrobe,
        const OutfitManager& outfits,
        const std::string& name,
        const std::string& description,
        const std::vector<int>* clothingIds,
        const std::vector<int>* outfitIds,
        InspirationBoard& outBoard,
        std::string* error = nullptr);
    bool deleteBoard(int boardId, const ImageStorage& imageStorage);

    bool addImage(int boardId, const std::string& relativePath, const std::string& note, BoardImage& outImage, std::string* error = nullptr);
    bool updateImageNote(int boardId, int imageId, const std::string& note, BoardImage& outImage, std::string* error = nullptr);
    bool removeImage(int boardId, int imageId, const ImageStorage& imageStorage, std::string* error = nullptr);

    bool addNote(int boardId, const std::string& text, BoardNote& outNote, std::string* error = nullptr);
    bool removeNote(int boardId, int noteId, std::string* error = nullptr);

    bool attachClothingItem(int boardId, const WardrobeManager& wardrobe, int clothingId, std::string* error = nullptr);
    bool detachClothingItem(int boardId, int clothingId, std::string* error = nullptr);

    bool attachOutfit(int boardId, const OutfitManager& outfits, int outfitId, std::string* error = nullptr);
    bool detachOutfit(int boardId, int outfitId, std::string* error = nullptr);

    bool removeClothingReference(int clothingId);
    bool removeOutfitReference(int outfitId);

    const InspirationBoard* findById(int id) const;
    const std::vector<InspirationBoard>& getAll() const;

    static nlohmann::json boardToJson(
        const InspirationBoard& board,
        const WardrobeManager& wardrobe,
        const OutfitManager& outfits);
    static nlohmann::json boardsToJson(
        const std::vector<InspirationBoard>& boards,
        const WardrobeManager& wardrobe,
        const OutfitManager& outfits);

    /**
     * Finds wardrobe items similar to a target clothing item or attribute query
     * using category, subtype, color family, occasion, and season tags.
     */
    static std::vector<SimilarItemMatch> findSimilarItems(
        const WardrobeManager& wardrobe,
        const SimilarityQuery& query);

    static nlohmann::json similarMatchesToJson(const std::vector<SimilarItemMatch>& matches);

private:
    std::string filePath_;
    std::vector<InspirationBoard> boards_;

    int assignNextBoardId() const;
    static int assignNextImageId(const InspirationBoard& board);
    static int assignNextNoteId(const InspirationBoard& board);
    InspirationBoard* findMutableById(int id);
};

} // namespace smartwardrobe
