#pragma once

#include "WardrobeManager.h"

#include <string>
#include <vector>

namespace smartwardrobe {

/**
 * Manages built-in and user-created occasion names with CSV persistence.
 */
class OccasionManager {
public:
    explicit OccasionManager(std::string filePath = "backend/data/occasions.csv");

    const std::string& getFilePath() const;
    void setFilePath(std::string filePath);

    static const std::vector<std::string>& defaultOccasions();

    /**
     * Loads occasions from CSV if it exists; otherwise seeds defaults and any
     * occasions already present in the loaded wardrobe.
     */
    bool load(const WardrobeManager& wardrobe, std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;

    const std::vector<std::string>& getAll() const;
    bool contains(const std::string& name) const;

    bool addOccasion(const std::string& name, std::string& outCanonical, std::string* error = nullptr);
    bool renameOccasion(const std::string& oldName, const std::string& newName, std::string* error = nullptr);
    bool deleteOccasion(const std::string& name, std::string* error = nullptr);

private:
    std::string filePath_;
    std::vector<std::string> occasions_;

    static bool isValidName(const std::string& name, std::string* error);
};

} // namespace smartwardrobe
