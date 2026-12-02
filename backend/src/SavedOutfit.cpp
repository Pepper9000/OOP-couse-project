#include "SavedOutfit.h"
#include "CSVRepository.h"
#include "JsonSerialization.h"
#include "OutfitRating.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <utility>

namespace smartwardrobe {

namespace {

bool fileExists(const std::string& path) {
    std::ifstream f(path.c_str());
    return f.good();
}

std::string joinInts(const std::vector<int>& ids) {
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) out += "|";
        out += std::to_string(ids[i]);
    }
    return out;
}

std::vector<int> splitInts(const std::string& field) {
    std::vector<int> out;
    auto parts = CSVRepository::splitTags(field);
    for (const auto& p : parts) {
        std::string t = CSVRepository::trim(p);
        if (t.empty()) continue;
        try {
            std::size_t pos = 0;
            int val = std::stoi(t, &pos);
            if (pos == t.size() && val > 0) {
                out.push_back(val);
            }
        } catch (...) {
            // Skip malformed integer token cleanly
        }
    }
    return out;
}

bool hasTagIgnoreCase(const std::vector<std::string>& tags, const std::string& target) {
    std::string t = CSVRepository::toLower(CSVRepository::trim(target));
    if (t.empty()) return true;
    for (const auto& tag : tags) {
        if (CSVRepository::toLower(CSVRepository::trim(tag)) == t) {
            return true;
        }
    }
    return false;
}

} // namespace

OutfitManager::OutfitManager(std::string filePath)
    : filePath_(std::move(filePath)) {}

const std::string& OutfitManager::getFilePath() const {
    return filePath_;
}

void OutfitManager::setFilePath(std::string filePath) {
    filePath_ = std::move(filePath);
}

int OutfitManager::assignNextId() const {
    int maxId = 0;
    for (const auto& o : outfits_) {
        if (o.id > maxId) maxId = o.id;
    }
    return maxId + 1;
}

std::vector<std::string> OutfitManager::normalizeOccasions(const std::vector<std::string>& rawOccasions) {
    std::vector<std::string> clean;
    std::set<std::string> seenLower;
    for (const auto& occ : rawOccasions) {
        std::string t = CSVRepository::trim(occ);
        if (t.empty()) continue;
        std::string low = CSVRepository::toLower(t);
        if (seenLower.insert(low).second) {
            clean.push_back(std::move(t));
        }
    }
    return clean;
}

bool OutfitManager::validateAndDeduplicateItems(
    const WardrobeManager& wardrobe,
    const std::vector<int>& rawItemIds,
    std::vector<int>& outCleanIds,
    std::string* error) {

    outCleanIds.clear();
    std::set<int> seen;
    for (int id : rawItemIds) {
        if (id <= 0) {
            if (error) *error = "Outfit item IDs must be positive integers.";
            return false;
        }
        if (!wardrobe.contains(id)) {
            if (error) *error = "Referenced wardrobe item ID " + std::to_string(id) + " does not exist.";
            return false;
        }
        if (seen.insert(id).second) {
            outCleanIds.push_back(id);
        }
    }
    if (outCleanIds.empty()) {
        if (error) *error = "An outfit must include at least one valid wardrobe item.";
        return false;
    }
    return true;
}

bool OutfitManager::load(const WardrobeManager& wardrobe, std::string* error) {
    outfits_.clear();
    if (!fileExists(filePath_)) {
        return true;
    }

    CSVTable table;
    if (!CSVRepository::parseCSVFile(filePath_, table, error)) {
        return false;
    }

    const auto& header = table.records[0];
    int idIdx = -1, nameIdx = -1, itemsIdx = -1, occIdx = -1, notesIdx = -1;
    for (std::size_t i = 0; i < header.size(); ++i) {
        std::string col = CSVRepository::toLower(CSVRepository::trim(header[i]));
        if (col == "id") idIdx = static_cast<int>(i);
        else if (col == "name") nameIdx = static_cast<int>(i);
        else if (col == "item_ids" || col == "items") itemsIdx = static_cast<int>(i);
        else if (col == "occasions" || col == "occasion") occIdx = static_cast<int>(i);
        else if (col == "notes" || col == "note") notesIdx = static_cast<int>(i);
    }

    if (idIdx == -1 || nameIdx == -1 || itemsIdx == -1) {
        if (error) *error = "Invalid outfits CSV header: missing required columns (id, name, item_ids).";
        return false;
    }

    std::set<int> seenIds;
    std::vector<SavedOutfit> loaded;
    for (std::size_t i = 1; i < table.records.size(); ++i) {
        const auto& row = table.records[i];
        int lineNum = table.recordLines[i];
        if (row.size() != header.size()) {
            if (error) *error = "Outfits CSV line " + std::to_string(lineNum) + ": column count mismatch.";
            return false;
        }

        int id = 0;
        try {
            std::size_t pos = 0;
            std::string idStr = CSVRepository::trim(row[idIdx]);
            id = std::stoi(idStr, &pos);
            if (pos != idStr.size() || id <= 0) throw std::runtime_error("bad id");
        } catch (...) {
            if (error) *error = "Outfits CSV line " + std::to_string(lineNum) + ": invalid outfit ID.";
            return false;
        }
        if (!seenIds.insert(id).second) {
            if (error) *error = "Outfits CSV line " + std::to_string(lineNum) + ": duplicate outfit ID.";
            return false;
        }

        std::string name = CSVRepository::trim(row[nameIdx]);
        if (name.empty()) {
            if (error) *error = "Outfits CSV line " + std::to_string(lineNum) + ": outfit name cannot be empty.";
            return false;
        }

        SavedOutfit outfit;
        outfit.id = id;
        outfit.name = std::move(name);

        std::vector<int> rawIds = splitInts(row[itemsIdx]);
        std::set<int> seenItemIds;
        for (int itemId : rawIds) {
            if (wardrobe.contains(itemId)) {
                if (seenItemIds.insert(itemId).second) {
                    outfit.itemIds.push_back(itemId);
                }
            } else {
                std::cerr << "[OutfitManager] Warning: Outfit #" << id
                          << " skipped missing wardrobe item ID " << itemId << std::endl;
            }
        }

        if (occIdx != -1) {
            outfit.occasions = normalizeOccasions(CSVRepository::splitTags(row[occIdx]));
        }
        if (notesIdx != -1) {
            outfit.notes = CSVRepository::trim(row[notesIdx]);
        }

        loaded.push_back(std::move(outfit));
    }

    outfits_ = std::move(loaded);
    return true;
}

bool OutfitManager::save(std::string* error) const {
    std::ostringstream out;
    out << "id,name,item_ids,occasions,notes\n";
    for (const auto& o : outfits_) {
        out << o.id << ","
            << CSVRepository::escapeCSVField(o.name) << ","
            << CSVRepository::escapeCSVField(joinInts(o.itemIds)) << ","
            << CSVRepository::escapeCSVField(CSVRepository::joinTags(o.occasions)) << ","
            << CSVRepository::escapeCSVField(o.notes) << "\n";
    }
    return CSVRepository::writeFileAtomic(filePath_, out.str(), error);
}

bool OutfitManager::createOutfit(
    const WardrobeManager& wardrobe,
    const std::string& name,
    const std::vector<int>& itemIds,
    const std::vector<std::string>& occasions,
    const std::string& notes,
    SavedOutfit& outCreated,
    std::string* error) {

    std::string cleanName = CSVRepository::trim(name);
    if (cleanName.empty()) {
        if (error) *error = "Outfit name cannot be empty.";
        return false;
    }

    std::vector<int> cleanIds;
    if (!validateAndDeduplicateItems(wardrobe, itemIds, cleanIds, error)) {
        return false;
    }

    SavedOutfit outfit;
    outfit.id = assignNextId();
    outfit.name = std::move(cleanName);
    outfit.itemIds = std::move(cleanIds);
    outfit.occasions = normalizeOccasions(occasions);
    outfit.notes = CSVRepository::trim(notes);

    outfits_.push_back(outfit);
    outCreated = std::move(outfit);
    return true;
}

bool OutfitManager::updateOutfit(
    const WardrobeManager& wardrobe,
    int id,
    const std::string& name,
    const std::vector<int>& itemIds,
    const std::vector<std::string>& occasions,
    const std::string& notes,
    SavedOutfit& outUpdated,
    std::string* error) {

    auto it = std::find_if(outfits_.begin(), outfits_.end(), [id](const SavedOutfit& o) {
        return o.id == id;
    });
    if (it == outfits_.end()) {
        if (error) *error = "Outfit with ID " + std::to_string(id) + " not found.";
        return false;
    }

    std::string cleanName = CSVRepository::trim(name);
    if (cleanName.empty()) {
        if (error) *error = "Outfit name cannot be empty.";
        return false;
    }

    std::vector<int> cleanIds;
    if (!validateAndDeduplicateItems(wardrobe, itemIds, cleanIds, error)) {
        return false;
    }

    it->name = std::move(cleanName);
    it->itemIds = std::move(cleanIds);
    it->occasions = normalizeOccasions(occasions);
    it->notes = CSVRepository::trim(notes);
    outUpdated = *it;
    return true;
}

bool OutfitManager::deleteOutfit(int id) {
    auto it = std::find_if(outfits_.begin(), outfits_.end(), [id](const SavedOutfit& o) {
        return o.id == id;
    });
    if (it == outfits_.end()) return false;
    outfits_.erase(it);
    return true;
}

const SavedOutfit* OutfitManager::findById(int id) const {
    for (const auto& o : outfits_) {
        if (o.id == id) return &o;
    }
    return nullptr;
}

std::vector<SavedOutfit> OutfitManager::getAll(const std::string& occasionFilter) const {
    std::string target = CSVRepository::trim(occasionFilter);
    if (target.empty()) {
        return outfits_;
    }
    std::vector<SavedOutfit> filtered;
    for (const auto& o : outfits_) {
        if (hasTagIgnoreCase(o.occasions, target)) {
            filtered.push_back(o);
        }
    }
    return filtered;
}

std::size_t OutfitManager::size() const {
    return outfits_.size();
}

bool OutfitManager::removeClothingReference(int clothingId) {
    bool changed = false;
    for (auto& o : outfits_) {
        auto it = std::remove(o.itemIds.begin(), o.itemIds.end(), clothingId);
        if (it != o.itemIds.end()) {
            o.itemIds.erase(it, o.itemIds.end());
            changed = true;
        }
    }
    return changed;
}

bool OutfitManager::renameOccasionReference(const std::string& oldName, const std::string& newName) {
    std::string oldLower = CSVRepository::toLower(CSVRepository::trim(oldName));
    std::string cleanNew = CSVRepository::trim(newName);
    if (oldLower.empty() || cleanNew.empty()) return false;

    bool changed = false;
    for (auto& o : outfits_) {
        bool touched = false;
        for (auto& occ : o.occasions) {
            if (CSVRepository::toLower(CSVRepository::trim(occ)) == oldLower) {
                occ = cleanNew;
                touched = true;
            }
        }
        if (touched) {
            o.occasions = normalizeOccasions(o.occasions);
            changed = true;
        }
    }
    return changed;
}

bool OutfitManager::removeOccasionReference(const std::string& occasionName) {
    std::string targetLower = CSVRepository::toLower(CSVRepository::trim(occasionName));
    if (targetLower.empty()) return false;

    bool changed = false;
    for (auto& o : outfits_) {
        auto oldSize = o.occasions.size();
        o.occasions.erase(
            std::remove_if(o.occasions.begin(), o.occasions.end(), [&](const std::string& s) {
                return CSVRepository::toLower(CSVRepository::trim(s)) == targetLower;
            }),
            o.occasions.end());
        if (o.occasions.size() != oldSize) {
            changed = true;
        }
    }
    return changed;
}

nlohmann::json OutfitManager::outfitToJson(const SavedOutfit& outfit, const WardrobeManager& wardrobe) {
    nlohmann::json j;
    j["id"] = outfit.id;
    j["name"] = outfit.name;
    j["occasions"] = outfit.occasions;
    j["notes"] = outfit.notes;

    nlohmann::json cleanIds = nlohmann::json::array();
    nlohmann::json resolvedItems = nlohmann::json::array();
    for (int itemId : outfit.itemIds) {
        const Clothing* item = wardrobe.findById(itemId);
        if (item) {
            cleanIds.push_back(itemId);
            resolvedItems.push_back(JsonSerialization::clothingToJson(*item));
        }
    }
    j["itemIds"] = std::move(cleanIds);
    j["items"] = std::move(resolvedItems);
    j["outfitKey"] = OutfitRatingManager::makeKey(outfit.itemIds);
    j["isIncomplete"] = outfit.itemIds.empty();
    return j;
}

nlohmann::json OutfitManager::outfitsToJson(const std::vector<SavedOutfit>& outfits, const WardrobeManager& wardrobe) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& o : outfits) {
        arr.push_back(outfitToJson(o, wardrobe));
    }
    return arr;
}

} // namespace smartwardrobe
