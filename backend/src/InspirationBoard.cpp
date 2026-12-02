#include "InspirationBoard.h"
#include "CSVRepository.h"
#include "JsonSerialization.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <utility>

namespace smartwardrobe {

namespace {

bool fileExists(const std::string& path) {
    std::ifstream f(path.c_str());
    return f.good();
}

std::string colorFamily(const std::string& colorLower) {
    if (colorLower == "blue" || colorLower == "light blue" || colorLower == "navy") {
        return "blue";
    }
    if (colorLower == "black" || colorLower == "white" || colorLower == "grey" ||
        colorLower == "gray" || colorLower == "beige" || colorLower == "brown") {
        return "neutral";
    }
    return colorLower;
}

bool containsTagIgnoreCase(const std::vector<std::string>& tags, const std::string& targetLower) {
    for (const auto& t : tags) {
        if (CSVRepository::toLower(CSVRepository::trim(t)) == targetLower) {
            return true;
        }
    }
    return false;
}

std::vector<int> deduplicateValidClothing(const WardrobeManager& wardrobe, const std::vector<int>& raw) {
    std::vector<int> clean;
    std::set<int> seen;
    for (int id : raw) {
        if (id > 0 && wardrobe.contains(id) && seen.insert(id).second) {
            clean.push_back(id);
        }
    }
    return clean;
}

std::vector<int> deduplicateValidOutfits(const OutfitManager& outfits, const std::vector<int>& raw) {
    std::vector<int> clean;
    std::set<int> seen;
    for (int id : raw) {
        if (id > 0 && outfits.findById(id) != nullptr && seen.insert(id).second) {
            clean.push_back(id);
        }
    }
    return clean;
}

} // namespace

BoardManager::BoardManager(std::string filePath)
    : filePath_(std::move(filePath)) {}

const std::string& BoardManager::getFilePath() const {
    return filePath_;
}

void BoardManager::setFilePath(std::string filePath) {
    filePath_ = std::move(filePath);
}

int BoardManager::assignNextBoardId() const {
    int maxId = 0;
    for (const auto& b : boards_) {
        if (b.id > maxId) maxId = b.id;
    }
    return maxId + 1;
}

int BoardManager::assignNextImageId(const InspirationBoard& board) {
    int maxId = 0;
    for (const auto& img : board.images) {
        if (img.id > maxId) maxId = img.id;
    }
    return maxId + 1;
}

int BoardManager::assignNextNoteId(const InspirationBoard& board) {
    int maxId = 0;
    for (const auto& n : board.notes) {
        if (n.id > maxId) maxId = n.id;
    }
    return maxId + 1;
}

InspirationBoard* BoardManager::findMutableById(int id) {
    for (auto& b : boards_) {
        if (b.id == id) return &b;
    }
    return nullptr;
}

const InspirationBoard* BoardManager::findById(int id) const {
    for (const auto& b : boards_) {
        if (b.id == id) return &b;
    }
    return nullptr;
}

const std::vector<InspirationBoard>& BoardManager::getAll() const {
    return boards_;
}

bool BoardManager::load(const WardrobeManager& wardrobe, const OutfitManager& outfits, std::string* error) {
    boards_.clear();
    if (!fileExists(filePath_)) {
        return true;
    }

    std::ifstream in(filePath_.c_str(), std::ios::binary);
    if (!in.is_open()) {
        if (error) *error = "Cannot open boards file for reading: " + filePath_;
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string raw = ss.str();
    if (CSVRepository::trim(raw).empty()) {
        return true;
    }

    nlohmann::json j;
    try {
        j = nlohmann::json::parse(raw);
    } catch (...) {
        if (error) *error = "Malformed JSON in boards file: " + filePath_;
        return false;
    }

    if (!j.is_array()) {
        if (error) *error = "Invalid boards file: expected top-level JSON array.";
        return false;
    }

    std::set<int> seenBoardIds;
    std::vector<InspirationBoard> loaded;
    for (const auto& elem : j) {
        if (!elem.is_object() || !elem.contains("id") || !elem["id"].is_number_integer() ||
            !elem.contains("name") || !elem["name"].is_string()) {
            continue;
        }
        int id = elem["id"].get<int>();
        std::string name = CSVRepository::trim(elem["name"].get<std::string>());
        if (id <= 0 || name.empty() || !seenBoardIds.insert(id).second) {
            continue;
        }

        InspirationBoard b;
        b.id = id;
        b.name = std::move(name);
        if (elem.contains("description") && elem["description"].is_string()) {
            b.description = CSVRepository::trim(elem["description"].get<std::string>());
        }

        if (elem.contains("images") && elem["images"].is_array()) {
            std::set<int> seenImgIds;
            for (const auto& imgObj : elem["images"]) {
                if (!imgObj.is_object() || !imgObj.contains("id") || !imgObj["id"].is_number_integer() ||
                    !imgObj.contains("imagePath") || !imgObj["imagePath"].is_string()) {
                    continue;
                }
                int imgId = imgObj["id"].get<int>();
                std::string imgPath = imgObj["imagePath"].get<std::string>();
                if (imgId <= 0 || !seenImgIds.insert(imgId).second || !ImageStorage::isSafeRelativePath(imgPath)) {
                    continue;
                }
                BoardImage bi;
                bi.id = imgId;
                bi.imagePath = std::move(imgPath);
                if (imgObj.contains("note") && imgObj["note"].is_string()) {
                    bi.note = CSVRepository::trim(imgObj["note"].get<std::string>());
                }
                b.images.push_back(std::move(bi));
            }
        }

        if (elem.contains("notes") && elem["notes"].is_array()) {
            std::set<int> seenNoteIds;
            for (const auto& nObj : elem["notes"]) {
                if (!nObj.is_object() || !nObj.contains("id") || !nObj["id"].is_number_integer() ||
                    !nObj.contains("text") || !nObj["text"].is_string()) {
                    continue;
                }
                int nid = nObj["id"].get<int>();
                std::string txt = CSVRepository::trim(nObj["text"].get<std::string>());
                if (nid <= 0 || txt.empty() || !seenNoteIds.insert(nid).second) {
                    continue;
                }
                b.notes.push_back(BoardNote{nid, std::move(txt)});
            }
        }

        if (elem.contains("clothingIds") && elem["clothingIds"].is_array()) {
            std::vector<int> rawIds;
            for (const auto& cid : elem["clothingIds"]) {
                if (cid.is_number_integer()) rawIds.push_back(cid.get<int>());
            }
            b.clothingIds = deduplicateValidClothing(wardrobe, rawIds);
        }

        if (elem.contains("outfitIds") && elem["outfitIds"].is_array()) {
            std::vector<int> rawIds;
            for (const auto& oid : elem["outfitIds"]) {
                if (oid.is_number_integer()) rawIds.push_back(oid.get<int>());
            }
            b.outfitIds = deduplicateValidOutfits(outfits, rawIds);
        }

        loaded.push_back(std::move(b));
    }

    boards_ = std::move(loaded);
    return true;
}

bool BoardManager::save(std::string* error) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& b : boards_) {
        nlohmann::json obj;
        obj["id"] = b.id;
        obj["name"] = b.name;
        obj["description"] = b.description;

        nlohmann::json imgs = nlohmann::json::array();
        for (const auto& img : b.images) {
            imgs.push_back({
                {"id", img.id},
                {"imagePath", img.imagePath},
                {"note", img.note}
            });
        }
        obj["images"] = std::move(imgs);

        nlohmann::json notesArr = nlohmann::json::array();
        for (const auto& n : b.notes) {
            notesArr.push_back({
                {"id", n.id},
                {"text", n.text}
            });
        }
        obj["notes"] = std::move(notesArr);
        obj["clothingIds"] = b.clothingIds;
        obj["outfitIds"] = b.outfitIds;
        arr.push_back(std::move(obj));
    }
    return CSVRepository::writeFileAtomic(filePath_, arr.dump(2), error);
}

bool BoardManager::createBoard(
    const std::string& name,
    const std::string& description,
    InspirationBoard& outBoard,
    std::string* error) {

    std::string cleanName = CSVRepository::trim(name);
    if (cleanName.empty()) {
        if (error) *error = "Board name cannot be empty.";
        return false;
    }

    InspirationBoard board;
    board.id = assignNextBoardId();
    board.name = std::move(cleanName);
    board.description = CSVRepository::trim(description);
    boards_.push_back(board);
    outBoard = std::move(board);
    return true;
}

bool BoardManager::updateBoard(
    int boardId,
    const WardrobeManager& wardrobe,
    const OutfitManager& outfits,
    const std::string& name,
    const std::string& description,
    const std::vector<int>* clothingIds,
    const std::vector<int>* outfitIds,
    InspirationBoard& outBoard,
    std::string* error) {

    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board with ID " + std::to_string(boardId) + " not found.";
        return false;
    }

    std::string cleanName = CSVRepository::trim(name);
    if (cleanName.empty()) {
        if (error) *error = "Board name cannot be empty.";
        return false;
    }

    if (clothingIds) {
        for (int cid : *clothingIds) {
            if (cid <= 0 || !wardrobe.contains(cid)) {
                if (error) *error = "Referenced wardrobe item ID " + std::to_string(cid) + " does not exist.";
                return false;
            }
        }
    }

    if (outfitIds) {
        for (int oid : *outfitIds) {
            if (oid <= 0 || outfits.findById(oid) == nullptr) {
                if (error) *error = "Referenced saved outfit ID " + std::to_string(oid) + " does not exist.";
                return false;
            }
        }
    }

    board->name = std::move(cleanName);
    board->description = CSVRepository::trim(description);
    if (clothingIds) {
        board->clothingIds = deduplicateValidClothing(wardrobe, *clothingIds);
    }
    if (outfitIds) {
        board->outfitIds = deduplicateValidOutfits(outfits, *outfitIds);
    }

    outBoard = *board;
    return true;
}

bool BoardManager::deleteBoard(int boardId, const ImageStorage& imageStorage) {
    auto it = std::find_if(boards_.begin(), boards_.end(), [boardId](const InspirationBoard& b) {
        return b.id == boardId;
    });
    if (it == boards_.end()) return false;

    for (const auto& img : it->images) {
        imageStorage.deleteImage(img.imagePath);
    }
    boards_.erase(it);
    return true;
}

bool BoardManager::addImage(
    int boardId,
    const std::string& relativePath,
    const std::string& note,
    BoardImage& outImage,
    std::string* error) {

    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board with ID " + std::to_string(boardId) + " not found.";
        return false;
    }
    if (!ImageStorage::isSafeRelativePath(relativePath)) {
        if (error) *error = "Invalid image path.";
        return false;
    }

    BoardImage img;
    img.id = assignNextImageId(*board);
    img.imagePath = relativePath;
    img.note = CSVRepository::trim(note);
    board->images.push_back(img);
    outImage = std::move(img);
    return true;
}

bool BoardManager::updateImageNote(
    int boardId,
    int imageId,
    const std::string& note,
    BoardImage& outImage,
    std::string* error) {

    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    for (auto& img : board->images) {
        if (img.id == imageId) {
            img.note = CSVRepository::trim(note);
            outImage = img;
            return true;
        }
    }
    if (error) *error = "Board image not found.";
    return false;
}

bool BoardManager::removeImage(
    int boardId,
    int imageId,
    const ImageStorage& imageStorage,
    std::string* error) {

    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    auto it = std::find_if(board->images.begin(), board->images.end(), [imageId](const BoardImage& img) {
        return img.id == imageId;
    });
    if (it == board->images.end()) {
        if (error) *error = "Board image not found.";
        return false;
    }
    imageStorage.deleteImage(it->imagePath);
    board->images.erase(it);
    return true;
}

bool BoardManager::addNote(int boardId, const std::string& text, BoardNote& outNote, std::string* error) {
    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    std::string clean = CSVRepository::trim(text);
    if (clean.empty()) {
        if (error) *error = "Note text cannot be empty.";
        return false;
    }
    BoardNote n{assignNextNoteId(*board), std::move(clean)};
    board->notes.push_back(n);
    outNote = std::move(n);
    return true;
}

bool BoardManager::removeNote(int boardId, int noteId, std::string* error) {
    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    auto it = std::find_if(board->notes.begin(), board->notes.end(), [noteId](const BoardNote& n) {
        return n.id == noteId;
    });
    if (it == board->notes.end()) {
        if (error) *error = "Board note not found.";
        return false;
    }
    board->notes.erase(it);
    return true;
}

bool BoardManager::attachClothingItem(int boardId, const WardrobeManager& wardrobe, int clothingId, std::string* error) {
    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    if (!wardrobe.contains(clothingId)) {
        if (error) *error = "Wardrobe item ID " + std::to_string(clothingId) + " not found.";
        return false;
    }
    if (std::find(board->clothingIds.begin(), board->clothingIds.end(), clothingId) == board->clothingIds.end()) {
        board->clothingIds.push_back(clothingId);
    }
    return true;
}

bool BoardManager::detachClothingItem(int boardId, int clothingId, std::string* error) {
    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    auto it = std::remove(board->clothingIds.begin(), board->clothingIds.end(), clothingId);
    if (it == board->clothingIds.end()) {
        if (error) *error = "Item is not attached to this board.";
        return false;
    }
    board->clothingIds.erase(it, board->clothingIds.end());
    return true;
}

bool BoardManager::attachOutfit(int boardId, const OutfitManager& outfits, int outfitId, std::string* error) {
    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    if (outfits.findById(outfitId) == nullptr) {
        if (error) *error = "Saved outfit ID " + std::to_string(outfitId) + " not found.";
        return false;
    }
    if (std::find(board->outfitIds.begin(), board->outfitIds.end(), outfitId) == board->outfitIds.end()) {
        board->outfitIds.push_back(outfitId);
    }
    return true;
}

bool BoardManager::detachOutfit(int boardId, int outfitId, std::string* error) {
    InspirationBoard* board = findMutableById(boardId);
    if (!board) {
        if (error) *error = "Board not found.";
        return false;
    }
    auto it = std::remove(board->outfitIds.begin(), board->outfitIds.end(), outfitId);
    if (it == board->outfitIds.end()) {
        if (error) *error = "Outfit is not attached to this board.";
        return false;
    }
    board->outfitIds.erase(it, board->outfitIds.end());
    return true;
}

bool BoardManager::removeClothingReference(int clothingId) {
    bool changed = false;
    for (auto& b : boards_) {
        auto it = std::remove(b.clothingIds.begin(), b.clothingIds.end(), clothingId);
        if (it != b.clothingIds.end()) {
            b.clothingIds.erase(it, b.clothingIds.end());
            changed = true;
        }
    }
    return changed;
}

bool BoardManager::removeOutfitReference(int outfitId) {
    bool changed = false;
    for (auto& b : boards_) {
        auto it = std::remove(b.outfitIds.begin(), b.outfitIds.end(), outfitId);
        if (it != b.outfitIds.end()) {
            b.outfitIds.erase(it, b.outfitIds.end());
            changed = true;
        }
    }
    return changed;
}

nlohmann::json BoardManager::boardToJson(
    const InspirationBoard& board,
    const WardrobeManager& wardrobe,
    const OutfitManager& outfits) {

    nlohmann::json j;
    j["id"] = board.id;
    j["name"] = board.name;
    j["description"] = board.description;

    nlohmann::json imgs = nlohmann::json::array();
    for (const auto& img : board.images) {
        imgs.push_back({
            {"id", img.id},
            {"imagePath", img.imagePath},
            {"imageUrl", "/api/images/" + img.imagePath},
            {"note", img.note}
        });
    }
    j["images"] = std::move(imgs);

    nlohmann::json notesArr = nlohmann::json::array();
    for (const auto& n : board.notes) {
        notesArr.push_back({
            {"id", n.id},
            {"text", n.text}
        });
    }
    j["notes"] = std::move(notesArr);

    nlohmann::json cleanClothingIds = nlohmann::json::array();
    nlohmann::json resolvedClothing = nlohmann::json::array();
    for (int cid : board.clothingIds) {
        const Clothing* c = wardrobe.findById(cid);
        if (c) {
            cleanClothingIds.push_back(cid);
            resolvedClothing.push_back(JsonSerialization::clothingToJson(*c));
        }
    }
    j["clothingIds"] = std::move(cleanClothingIds);
    j["items"] = std::move(resolvedClothing);

    nlohmann::json cleanOutfitIds = nlohmann::json::array();
    nlohmann::json resolvedOutfits = nlohmann::json::array();
    for (int oid : board.outfitIds) {
        const SavedOutfit* o = outfits.findById(oid);
        if (o) {
            cleanOutfitIds.push_back(oid);
            resolvedOutfits.push_back(OutfitManager::outfitToJson(*o, wardrobe));
        }
    }
    j["outfitIds"] = std::move(cleanOutfitIds);
    j["outfits"] = std::move(resolvedOutfits);

    return j;
}

nlohmann::json BoardManager::boardsToJson(
    const std::vector<InspirationBoard>& boards,
    const WardrobeManager& wardrobe,
    const OutfitManager& outfits) {

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& b : boards) {
        arr.push_back(boardToJson(b, wardrobe, outfits));
    }
    return arr;
}

std::vector<SimilarItemMatch> BoardManager::findSimilarItems(
    const WardrobeManager& wardrobe,
    const SimilarityQuery& query) {

    std::string qType = CSVRepository::toLower(CSVRepository::trim(query.type));
    std::string qSubtype = CSVRepository::toLower(CSVRepository::trim(query.subtype));
    std::string qColor = CSVRepository::toLower(CSVRepository::trim(query.color));
    std::string qFamily = qColor.empty() ? "" : colorFamily(qColor);

    std::vector<std::string> qOccasions;
    for (const auto& o : query.occasions) {
        std::string t = CSVRepository::toLower(CSVRepository::trim(o));
        if (!t.empty()) qOccasions.push_back(t);
    }
    std::vector<std::string> qSeasons;
    for (const auto& s : query.seasons) {
        std::string t = CSVRepository::toLower(CSVRepository::trim(s));
        if (!t.empty()) qSeasons.push_back(t);
    }

    std::vector<SimilarItemMatch> matches;
    for (const auto& itemPtr : wardrobe.getItems()) {
        if (!itemPtr) continue;
        const Clothing* item = itemPtr.get();
        if (query.excludeClothingId > 0 && item->getId() == query.excludeClothingId) {
            continue;
        }

        int score = 0;
        std::vector<std::string> reasons;

        std::string iType = CSVRepository::toLower(item->getType());
        std::string iSubtype = CSVRepository::toLower(item->getSubtype());
        std::string iColor = CSVRepository::toLower(item->getColor());

        if (!qType.empty() && iType == qType) {
            score += 30;
            reasons.push_back("Same category (" + item->getType() + ")");
        }
        if (!qSubtype.empty() && iSubtype == qSubtype) {
            score += 25;
            reasons.push_back("Same subtype (" + item->getSubtype() + ")");
        }
        if (!qColor.empty()) {
            if (iColor == qColor) {
                score += 25;
                reasons.push_back("Exact color match (" + item->getColor() + ")");
            } else if (!qFamily.empty() && colorFamily(iColor) == qFamily) {
                score += 12;
                reasons.push_back("Same color family (" + item->getColor() + ")");
            }
        }

        int occBonus = 0;
        for (const auto& qOcc : qOccasions) {
            if (containsTagIgnoreCase(item->getOccasions(), qOcc)) {
                occBonus += 10;
                reasons.push_back("Shared occasion (" + qOcc + ")");
            }
        }
        score += std::min(occBonus, 20);

        int seaBonus = 0;
        for (const auto& qSea : qSeasons) {
            if (containsTagIgnoreCase(item->getSeasons(), qSea) ||
                containsTagIgnoreCase(item->getSeasons(), "all season")) {
                seaBonus += 8;
                reasons.push_back("Compatible season (" + qSea + ")");
            }
        }
        score += std::min(seaBonus, 16);

        if (score > 0) {
            matches.push_back(SimilarItemMatch{item, std::min(100, score), std::move(reasons)});
        }
    }

    std::sort(matches.begin(), matches.end(), [](const SimilarItemMatch& a, const SimilarItemMatch& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.item->getId() < b.item->getId();
    });

    if (query.maxResults > 0 && static_cast<int>(matches.size()) > query.maxResults) {
        matches.resize(static_cast<std::size_t>(query.maxResults));
    }

    return matches;
}

nlohmann::json BoardManager::similarMatchesToJson(const std::vector<SimilarItemMatch>& matches) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& m : matches) {
        if (!m.item) continue;
        nlohmann::json obj;
        obj["score"] = m.score;
        obj["reasons"] = m.reasons;
        obj["item"] = JsonSerialization::clothingToJson(*m.item);
        arr.push_back(std::move(obj));
    }
    return arr;
}

} // namespace smartwardrobe
