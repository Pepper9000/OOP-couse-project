#include "OccasionManager.h"
#include "CSVRepository.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <utility>

namespace smartwardrobe {

namespace {

bool fileExists(const std::string& path) {
    std::ifstream f(path.c_str());
    return f.good();
}

} // namespace

OccasionManager::OccasionManager(std::string filePath)
    : filePath_(std::move(filePath)) {}

const std::string& OccasionManager::getFilePath() const {
    return filePath_;
}

void OccasionManager::setFilePath(std::string filePath) {
    filePath_ = std::move(filePath);
}

const std::vector<std::string>& OccasionManager::defaultOccasions() {
    static const std::vector<std::string> defaults = {
        "Casual", "Smart Casual", "Formal", "Active", "Party"
    };
    return defaults;
}

bool OccasionManager::isValidName(const std::string& name, std::string* error) {
    std::string trimmed = CSVRepository::trim(name);
    if (trimmed.empty()) {
        if (error) *error = "Occasion name cannot be empty.";
        return false;
    }
    if (trimmed.size() > 40) {
        if (error) *error = "Occasion name must be 40 characters or fewer.";
        return false;
    }
    if (trimmed.find('|') != std::string::npos) {
        if (error) *error = "Occasion name cannot contain '|'.";
        return false;
    }
    return true;
}

bool OccasionManager::contains(const std::string& name) const {
    std::string target = CSVRepository::toLower(CSVRepository::trim(name));
    if (target.empty()) return false;
    for (const auto& o : occasions_) {
        if (CSVRepository::toLower(CSVRepository::trim(o)) == target) {
            return true;
        }
    }
    return false;
}

const std::vector<std::string>& OccasionManager::getAll() const {
    return occasions_;
}

bool OccasionManager::load(const WardrobeManager& wardrobe, std::string* error) {
    occasions_.clear();

    if (!fileExists(filePath_)) {
        occasions_ = defaultOccasions();
        for (const auto& item : wardrobe.getItems()) {
            if (!item) continue;
            for (const auto& occ : item->getOccasions()) {
                std::string t = CSVRepository::trim(occ);
                if (!t.empty() && !contains(t)) {
                    occasions_.push_back(t);
                }
            }
        }
        return true;
    }

    CSVTable table;
    if (!CSVRepository::parseCSVFile(filePath_, table, error)) {
        return false;
    }

    const auto& header = table.records[0];
    int nameIdx = -1;
    for (std::size_t i = 0; i < header.size(); ++i) {
        if (CSVRepository::toLower(CSVRepository::trim(header[i])) == "name") {
            nameIdx = static_cast<int>(i);
            break;
        }
    }
    if (nameIdx == -1) {
        if (error) *error = "Invalid occasions CSV header: missing 'name' column.";
        return false;
    }

    std::vector<std::string> loaded;
    for (std::size_t i = 1; i < table.records.size(); ++i) {
        const auto& row = table.records[i];
        int lineNum = table.recordLines[i];
        if (row.size() != header.size()) {
            if (error) *error = "Occasions CSV line " + std::to_string(lineNum) + ": column count mismatch.";
            return false;
        }
        std::string name = CSVRepository::trim(row[nameIdx]);
        if (name.empty()) continue;
        std::string lower = CSVRepository::toLower(name);
        bool dup = false;
        for (const auto& existing : loaded) {
            if (CSVRepository::toLower(existing) == lower) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            loaded.push_back(std::move(name));
        }
    }

    if (loaded.empty()) {
        loaded = defaultOccasions();
    }
    occasions_ = std::move(loaded);
    return true;
}

bool OccasionManager::save(std::string* error) const {
    std::ostringstream out;
    out << "name\n";
    for (const auto& name : occasions_) {
        out << CSVRepository::escapeCSVField(name) << "\n";
    }
    return CSVRepository::writeFileAtomic(filePath_, out.str(), error);
}

bool OccasionManager::addOccasion(const std::string& name, std::string& outCanonical, std::string* error) {
    if (!isValidName(name, error)) {
        return false;
    }
    std::string clean = CSVRepository::trim(name);
    if (contains(clean)) {
        if (error) *error = "Occasion '" + clean + "' already exists.";
        return false;
    }
    occasions_.push_back(clean);
    outCanonical = std::move(clean);
    return true;
}

bool OccasionManager::renameOccasion(const std::string& oldName, const std::string& newName, std::string* error) {
    if (!isValidName(newName, error)) {
        return false;
    }
    std::string oldLower = CSVRepository::toLower(CSVRepository::trim(oldName));
    std::string cleanNew = CSVRepository::trim(newName);
    std::string newLower = CSVRepository::toLower(cleanNew);

    auto it = std::find_if(occasions_.begin(), occasions_.end(), [&](const std::string& o) {
        return CSVRepository::toLower(CSVRepository::trim(o)) == oldLower;
    });
    if (it == occasions_.end()) {
        if (error) *error = "Occasion '" + oldName + "' not found.";
        return false;
    }

    for (const auto& o : occasions_) {
        if (&o != &(*it) && CSVRepository::toLower(CSVRepository::trim(o)) == newLower) {
            if (error) *error = "Occasion '" + cleanNew + "' already exists.";
            return false;
        }
    }

    *it = cleanNew;
    return true;
}

bool OccasionManager::deleteOccasion(const std::string& name, std::string* error) {
    if (occasions_.size() <= 1) {
        if (error) *error = "At least one occasion must remain configured.";
        return false;
    }
    std::string targetLower = CSVRepository::toLower(CSVRepository::trim(name));
    auto it = std::find_if(occasions_.begin(), occasions_.end(), [&](const std::string& o) {
        return CSVRepository::toLower(CSVRepository::trim(o)) == targetLower;
    });
    if (it == occasions_.end()) {
        if (error) *error = "Occasion '" + name + "' not found.";
        return false;
    }
    occasions_.erase(it);
    return true;
}

} // namespace smartwardrobe
