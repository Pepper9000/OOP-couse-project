#include "OutfitRating.h"
#include "CSVRepository.h"

#include <algorithm>
#include <chrono>
#include <ctime>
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

} // namespace

OutfitRatingManager::OutfitRatingManager(std::string filePath)
    : filePath_(std::move(filePath)) {}

const std::string& OutfitRatingManager::getFilePath() const {
    return filePath_;
}

void OutfitRatingManager::setFilePath(std::string filePath) {
    filePath_ = std::move(filePath);
}

std::string OutfitRatingManager::makeKey(int topId, int bottomId, int shoesId) {
    std::vector<int> ids;
    if (topId > 0) ids.push_back(topId);
    if (bottomId > 0) ids.push_back(bottomId);
    if (shoesId > 0) ids.push_back(shoesId);
    return makeKey(ids);
}

std::string OutfitRatingManager::makeKey(const std::vector<int>& itemIds) {
    std::set<int> sortedUnique;
    for (int id : itemIds) {
        if (id > 0) sortedUnique.insert(id);
    }
    std::string key;
    bool first = true;
    for (int id : sortedUnique) {
        if (!first) key += "|";
        key += std::to_string(id);
        first = false;
    }
    return key;
}

int OutfitRatingManager::priorityDeltaForRating(int rating) {
    switch (rating) {
        case 5: return 12;
        case 4: return 6;
        case 3: return 0;
        case 2: return -8;
        case 1: return -15;
        default: return 0;
    }
}

std::string OutfitRatingManager::ratingReasonText(int rating) {
    switch (rating) {
        case 5: return "User rating (5/5 stars): prioritized (+12 ranking priority)";
        case 4: return "User rating (4/5 stars): prioritized (+6 ranking priority)";
        case 3: return "User rating (3/5 stars): neutral ranking priority";
        case 2: return "User rating (2/5 stars): demoted (-8 ranking priority)";
        case 1: return "User rating (1/5 stars): demoted (-15 ranking priority)";
        default: return "";
    }
}

std::string OutfitRatingManager::currentTimestampIso() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm* gmt = std::gmtime(&t);
    if (!gmt) return "";
    char buf[32];
    if (std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", gmt) > 0) {
        return std::string(buf);
    }
    return "";
}

bool OutfitRatingManager::parseKeyIds(const std::string& key, std::vector<int>& outIds) {
    outIds.clear();
    auto parts = CSVRepository::splitTags(key);
    for (const auto& p : parts) {
        std::string t = CSVRepository::trim(p);
        if (t.empty()) return false;
        try {
            std::size_t pos = 0;
            int id = std::stoi(t, &pos);
            if (pos != t.size() || id <= 0) return false;
            outIds.push_back(id);
        } catch (...) {
            return false;
        }
    }
    return !outIds.empty();
}

bool OutfitRatingManager::keyReferencesItem(const std::string& key, int clothingId) {
    std::vector<int> ids;
    if (!parseKeyIds(key, ids)) return false;
    return std::find(ids.begin(), ids.end(), clothingId) != ids.end();
}

bool OutfitRatingManager::load(const WardrobeManager& wardrobe, std::string* error) {
    ratings_.clear();
    updatedAts_.clear();
    if (!fileExists(filePath_)) {
        return true;
    }

    CSVTable table;
    if (!CSVRepository::parseCSVFile(filePath_, table, error)) {
        return false;
    }

    const auto& header = table.records[0];
    int keyIdx = -1, ratingIdx = -1, updatedIdx = -1;
    for (std::size_t i = 0; i < header.size(); ++i) {
        std::string col = CSVRepository::toLower(CSVRepository::trim(header[i]));
        if (col == "outfit_key" || col == "key") keyIdx = static_cast<int>(i);
        else if (col == "rating") ratingIdx = static_cast<int>(i);
        else if (col == "updated_at") updatedIdx = static_cast<int>(i);
    }
    if (keyIdx == -1 || ratingIdx == -1) {
        if (error) *error = "Invalid ratings CSV header: missing required columns (outfit_key, rating).";
        return false;
    }

    for (std::size_t i = 1; i < table.records.size(); ++i) {
        const auto& row = table.records[i];
        if (row.size() != header.size()) continue;

        std::vector<int> ids;
        if (!parseKeyIds(row[keyIdx], ids)) continue;

        bool allExist = true;
        for (int id : ids) {
            if (!wardrobe.contains(id)) {
                allExist = false;
                break;
            }
        }
        if (!allExist) continue;

        int rating = 0;
        try {
            std::string rStr = CSVRepository::trim(row[ratingIdx]);
            std::size_t pos = 0;
            rating = std::stoi(rStr, &pos);
            if (pos != rStr.size() || rating < 1 || rating > 5) continue;
        } catch (...) {
            continue;
        }

        std::string canonicalKey = makeKey(ids);
        ratings_[canonicalKey] = rating;
        if (updatedIdx != -1) {
            updatedAts_[canonicalKey] = CSVRepository::trim(row[updatedIdx]);
        }
    }

    return true;
}

bool OutfitRatingManager::save(std::string* error) const {
    std::ostringstream out;
    out << "outfit_key,rating,updated_at\n";
    for (const auto& kv : ratings_) {
        auto tsIt = updatedAts_.find(kv.first);
        std::string ts = (tsIt != updatedAts_.end()) ? tsIt->second : "";
        out << CSVRepository::escapeCSVField(kv.first) << ","
            << kv.second << ","
            << CSVRepository::escapeCSVField(ts) << "\n";
    }
    return CSVRepository::writeFileAtomic(filePath_, out.str(), error);
}

bool OutfitRatingManager::setRating(
    const WardrobeManager& wardrobe,
    const std::vector<int>& itemIds,
    int rating,
    std::string& outKey,
    std::string* error) {

    if (rating < 1 || rating > 5) {
        if (error) *error = "Rating must be an integer between 1 and 5.";
        return false;
    }

    std::vector<int> validIds;
    for (int id : itemIds) {
        if (id <= 0 || !wardrobe.contains(id)) {
            if (error) *error = "Referenced wardrobe item ID " + std::to_string(id) + " does not exist.";
            return false;
        }
        validIds.push_back(id);
    }

    outKey = makeKey(validIds);
    if (outKey.empty()) {
        if (error) *error = "At least one valid clothing item ID is required to rate an outfit.";
        return false;
    }

    ratings_[outKey] = rating;
    updatedAts_[outKey] = currentTimestampIso();
    return true;
}

bool OutfitRatingManager::clearRating(const std::string& key) {
    std::vector<int> ids;
    std::string canonical = parseKeyIds(key, ids) ? makeKey(ids) : CSVRepository::trim(key);
    auto erased = ratings_.erase(canonical);
    updatedAts_.erase(canonical);
    return erased > 0;
}

int OutfitRatingManager::getRating(const std::string& key) const {
    auto it = ratings_.find(key);
    return (it == ratings_.end()) ? 0 : it->second;
}

const std::map<std::string, int>& OutfitRatingManager::getAll() const {
    return ratings_;
}

bool OutfitRatingManager::removeClothingReference(int clothingId) {
    bool changed = false;
    for (auto it = ratings_.begin(); it != ratings_.end(); ) {
        if (keyReferencesItem(it->first, clothingId)) {
            updatedAts_.erase(it->first);
            it = ratings_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    return changed;
}

} // namespace smartwardrobe
