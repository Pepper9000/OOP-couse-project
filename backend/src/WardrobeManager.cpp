#include "WardrobeManager.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace smartwardrobe {

namespace {

std::string trim(const std::string& str) {
    auto start = str.find_first_not_of(" \t\r\n\v\f");
    if (start == std::string::npos) {
        return "";
    }
    auto end = str.find_last_not_of(" \t\r\n\v\f");
    return str.substr(start, end - start + 1);
}

std::string toLower(const std::string& str) {
    std::string lower = str;
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return lower;
}

std::string normalizeString(const std::string& str) {
    return toLower(trim(str));
}

bool containsTag(const Clothing::TagList& tags, const std::string& target) {
    return std::find(tags.begin(), tags.end(), target) != tags.end();
}

} // namespace

bool WardrobeManager::addItem(std::unique_ptr<Clothing> item) {
    if (!item) {
        return false;
    }
    if (contains(item->getId())) {
        return false;
    }
    if (hasDuplicate(*item)) {
        return false;
    }
    items_.push_back(std::move(item));
    return true;
}

bool WardrobeManager::hasDuplicate(const std::string& category,
                                   const std::string& subtype,
                                   const std::string& color,
                                   int excludeId) const {
    const std::string normCategory = normalizeString(category);
    const std::string normSubtype = normalizeString(subtype);
    const std::string normColor = normalizeString(color);

    for (const auto& item : items_) {
        if (!item) {
            continue;
        }
        if (excludeId != -1 && item->getId() == excludeId) {
            continue;
        }
        if (normalizeString(item->getType()) == normCategory &&
            normalizeString(item->getSubtype()) == normSubtype &&
            normalizeString(item->getColor()) == normColor) {
            return true;
        }
    }
    return false;
}

bool WardrobeManager::hasDuplicate(const Clothing& item, int excludeId) const {
    return hasDuplicate(item.getType(), item.getSubtype(), item.getColor(), excludeId);
}

bool WardrobeManager::hasDuplicate(const Clothing* item, int excludeId) const {
    if (!item) {
        return false;
    }
    return hasDuplicate(*item, excludeId);
}

Clothing* WardrobeManager::findById(int id) {
    for (auto& item : items_) {
        if (item && item->getId() == id) {
            return item.get();
        }
    }
    return nullptr;
}

const Clothing* WardrobeManager::findById(int id) const {
    for (const auto& item : items_) {
        if (item && item->getId() == id) {
            return item.get();
        }
    }
    return nullptr;
}

bool WardrobeManager::contains(int id) const {
    return findById(id) != nullptr;
}

bool WardrobeManager::removeItem(int id) {
    auto it = std::find_if(items_.begin(), items_.end(), [id](const std::unique_ptr<Clothing>& item) {
        return item && item->getId() == id;
    });
    if (it != items_.end()) {
        items_.erase(it);
        return true;
    }
    return false;
}

bool WardrobeManager::updateItem(std::unique_ptr<Clothing> newItem) {
    if (!newItem) {
        return false;
    }
    int id = newItem->getId();
    auto it = std::find_if(items_.begin(), items_.end(), [id](const std::unique_ptr<Clothing>& item) {
        return item && item->getId() == id;
    });
    if (it == items_.end()) {
        return false;
    }
    if (hasDuplicate(*newItem, id)) {
        return false;
    }
    *it = std::move(newItem);
    return true;
}

std::vector<const Clothing*> WardrobeManager::getAllItems() const {
    std::vector<const Clothing*> result;
    result.reserve(items_.size());
    for (const auto& item : items_) {
        if (item) {
            result.push_back(item.get());
        }
    }
    return result;
}

std::vector<Clothing*> WardrobeManager::getAllItems() {
    std::vector<Clothing*> result;
    result.reserve(items_.size());
    for (auto& item : items_) {
        if (item) {
            result.push_back(item.get());
        }
    }
    return result;
}

const std::vector<std::unique_ptr<Clothing>>& WardrobeManager::getItems() const {
    return items_;
}

std::size_t WardrobeManager::size() const {
    return items_.size();
}

bool WardrobeManager::empty() const {
    return items_.empty();
}

void WardrobeManager::clear() {
    items_.clear();
}

std::vector<const Clothing*> WardrobeManager::filterByType(const std::string& type) const {
    FilterCriteria criteria;
    criteria.type = type;
    return filter(criteria);
}

std::vector<const Clothing*> WardrobeManager::filterBySubtype(const std::string& subtype) const {
    FilterCriteria criteria;
    criteria.subtype = subtype;
    return filter(criteria);
}

std::vector<const Clothing*> WardrobeManager::filterByColor(const std::string& color) const {
    FilterCriteria criteria;
    criteria.color = color;
    return filter(criteria);
}

std::vector<const Clothing*> WardrobeManager::filterByOccasion(const std::string& occasion) const {
    FilterCriteria criteria;
    criteria.occasion = occasion;
    return filter(criteria);
}

std::vector<const Clothing*> WardrobeManager::filterBySeason(const std::string& season) const {
    FilterCriteria criteria;
    criteria.season = season;
    return filter(criteria);
}

std::vector<const Clothing*> WardrobeManager::filter(const FilterCriteria& criteria) const {
    std::vector<const Clothing*> result;
    for (const auto& item : items_) {
        if (!item) {
            continue;
        }
        if (!criteria.type.empty() && item->getType() != criteria.type) {
            continue;
        }
        if (!criteria.subtype.empty() && item->getSubtype() != criteria.subtype) {
            continue;
        }
        if (!criteria.color.empty() && item->getColor() != criteria.color) {
            continue;
        }
        if (!criteria.occasion.empty() && !containsTag(item->getOccasions(), criteria.occasion)) {
            continue;
        }
        if (!criteria.season.empty() && !containsTag(item->getSeasons(), criteria.season)) {
            continue;
        }
        result.push_back(item.get());
    }
    return result;
}

} // namespace smartwardrobe
