#include "GeminiService.h"
#include "CSVRepository.h"
#include "ClothingFactory.h"
#include "HttpClient.h"
#include "ImageStorage.h"
#include "RecommendationEngine.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace smartwardrobe {

namespace {

std::string getApiKey() {
    const char* raw = std::getenv("GEMINI_API_KEY");
    if (!raw) return "";
    return CSVRepository::trim(raw);
}

std::string stripMarkdownCodeFences(const std::string& text) {
    std::string t = CSVRepository::trim(text);
    if (t.rfind("```", 0) == 0) {
        auto firstNewline = t.find('\n');
        if (firstNewline != std::string::npos) {
            t = t.substr(firstNewline + 1);
        }
        auto lastFence = t.rfind("```");
        if (lastFence != std::string::npos) {
            t = t.substr(0, lastFence);
        }
    }
    return CSVRepository::trim(t);
}

std::string normalizeColorName(const std::string& rawColor) {
    std::string low = CSVRepository::toLower(CSVRepository::trim(rawColor));
    static const std::vector<std::pair<std::string, std::string>> palette = {
        {"black", "Black"},
        {"white", "White"},
        {"grey", "Grey"},
        {"gray", "Grey"},
        {"beige", "Beige"},
        {"cream", "Beige"},
        {"tan", "Beige"},
        {"khaki", "Beige"},
        {"brown", "Brown"},
        {"light blue", "Light Blue"},
        {"sky blue", "Light Blue"},
        {"blue", "Blue"},
        {"navy", "Navy"},
        {"dark blue", "Navy"},
        {"red", "Red"},
        {"maroon", "Red"},
        {"burgundy", "Red"},
        {"green", "Green"},
        {"olive", "Green"}
    };
    for (const auto& entry : palette) {
        if (low == entry.first) return entry.second;
    }
    for (const auto& entry : palette) {
        if (low.find(entry.first) != std::string::npos) return entry.second;
    }
    std::string trimmed = CSVRepository::trim(rawColor);
    return trimmed.empty() ? "Black" : trimmed;
}

std::string matchSupportedSubtype(const std::string& rawSubtype) {
    std::string low = CSVRepository::toLower(CSVRepository::trim(rawSubtype));
    for (const auto& s : ClothingFactory::getSupportedSubtypes()) {
        if (CSVRepository::toLower(s) == low) {
            return s;
        }
    }
    if (low.find("t-shirt") != std::string::npos || low.find("tshirt") != std::string::npos || low.find("tee") != std::string::npos) {
        return "T-Shirt";
    }
    if (low.find("sweatshirt") != std::string::npos || low.find("hoodie") != std::string::npos) {
        return "Hoodie";
    }
    if (low.find("sweater") != std::string::npos || low.find("knit") != std::string::npos || low.find("pullover") != std::string::npos) {
        return "Sweater";
    }
    if (low.find("shirt") != std::string::npos || low.find("polo") != std::string::npos || low.find("blouse") != std::string::npos) {
        return "Shirt";
    }
    if (low.find("jean") != std::string::npos || low.find("denim") != std::string::npos) {
        return "Jeans";
    }
    if (low.find("cargo") != std::string::npos) {
        return "Cargo";
    }
    if (low.find("sweatpant") != std::string::npos || low.find("jogger") != std::string::npos) {
        return "Sweatpants";
    }
    if (low.find("trouser") != std::string::npos || low.find("pant") != std::string::npos || low.find("chino") != std::string::npos || low.find("slack") != std::string::npos) {
        return "Trousers";
    }
    if (low.find("boot") != std::string::npos) {
        return "Boots";
    }
    if (low.find("formal") != std::string::npos || low.find("oxford") != std::string::npos || low.find("loafer") != std::string::npos || low.find("derby") != std::string::npos) {
        return "Formal Shoes";
    }
    if (low.find("sneaker") != std::string::npos || low.find("trainer") != std::string::npos || low.find("running") != std::string::npos) {
        return "Sneakers";
    }
    return "";
}

std::vector<std::string> matchKnownTags(
    const nlohmann::json& jArr,
    const std::vector<std::string>& allowed) {
    std::vector<std::string> matched;
    std::set<std::string> seenLower;
    if (!jArr.is_array()) return matched;

    for (const auto& elem : jArr) {
        if (!elem.is_string()) continue;
        std::string valLower = CSVRepository::toLower(CSVRepository::trim(elem.get<std::string>()));
        for (const auto& candidate : allowed) {
            std::string candLower = CSVRepository::toLower(CSVRepository::trim(candidate));
            if (valLower == candLower && seenLower.insert(candLower).second) {
                matched.push_back(candidate);
                break;
            }
        }
    }
    return matched;
}

nlohmann::json buildWardrobeJsonForPrompt(const WardrobeManager& wardrobe) {
    nlohmann::json wardrobeList = nlohmann::json::array();
    for (const auto& itemPtr : wardrobe.getItems()) {
        if (!itemPtr) continue;
        nlohmann::json obj = {
            {"id", itemPtr->getId()},
            {"type", itemPtr->getType()},
            {"subtype", itemPtr->getSubtype()},
            {"color", itemPtr->getColor()},
            {"occasions", itemPtr->getOccasions()},
            {"seasons", itemPtr->getSeasons()}
        };
        if (!itemPtr->getMaterial().empty()) {
            obj["material"] = itemPtr->getMaterial();
        }
        wardrobeList.push_back(std::move(obj));
    }
    return wardrobeList;
}

nlohmann::json buildRatingsSummaryForPrompt(const OutfitRatingManager* ratings) {
    nlohmann::json arr = nlohmann::json::array();
    if (!ratings) return arr;
    for (const auto& kv : ratings->getAll()) {
        arr.push_back({{"outfitKey", kv.first}, {"rating", kv.second}});
    }
    return arr;
}

GeminiService::ServiceResult postGeminiRequest(
    const std::string& requestJsonBody,
    std::string& outModelText) {

    GeminiService::ServiceResult res;
    std::string apiKey = getApiKey();
    if (apiKey.empty()) {
        res.httpStatus = 503;
        res.error = "GEMINI_API_KEY environment variable is not configured on the server. Rule-based recommendations remain available as a fallback.";
        return res;
    }

    constexpr std::size_t kMaxGeminiRequestBytes = 6 * 1024 * 1024;
    if (requestJsonBody.size() > kMaxGeminiRequestBytes) {
        res.httpStatus = 413;
        res.error = "Gemini request payload exceeds maximum allowed size (6 MB). Reduce Pin or garment images and retry.";
        return res;
    }

    std::string model = GeminiService::getConfiguredModel();
    std::string path = "/v1beta/models/" + model + ":generateContent";
    std::string headers = "Content-Type: application/json\r\nx-goog-api-key: " + apiKey + "\r\n";

    auto httpRes = HttpClient::request(
        "POST",
        "generativelanguage.googleapis.com",
        path,
        headers,
        requestJsonBody,
        2 * 1024 * 1024,
        10000,
        45000);

    if (!httpRes.transportOk) {
        res.httpStatus = 502;
        res.error = httpRes.error;
        return res;
    }

    if (httpRes.statusCode < 200 || httpRes.statusCode >= 300) {
        std::string apiMsg = "Gemini API returned HTTP " + std::to_string(httpRes.statusCode);
        try {
            auto errJson = nlohmann::json::parse(httpRes.body);
            if (errJson.contains("error") && errJson["error"].is_object() &&
                errJson["error"].contains("message") && errJson["error"]["message"].is_string()) {
                apiMsg += ": " + errJson["error"]["message"].get<std::string>();
            }
        } catch (...) {
        }
        if (httpRes.statusCode == 429) {
            apiMsg = "Gemini free-tier quota exceeded (HTTP 429). Use the rule-based fallback or try again shortly.";
        }
        res.httpStatus = (httpRes.statusCode == 429 || httpRes.statusCode == 401 || httpRes.statusCode == 403)
                             ? httpRes.statusCode
                             : 502;
        res.error = apiMsg;
        return res;
    }

    nlohmann::json outer;
    try {
        outer = nlohmann::json::parse(httpRes.body);
    } catch (...) {
        res.httpStatus = 502;
        res.error = "Received malformed JSON from Gemini API.";
        return res;
    }

    if (!outer.contains("candidates") || !outer["candidates"].is_array() || outer["candidates"].empty()) {
        res.httpStatus = 502;
        res.error = "Gemini API returned no candidates.";
        return res;
    }

    const auto& first = outer["candidates"][0];
    if (!first.contains("content") || !first["content"].contains("parts") ||
        !first["content"]["parts"].is_array() || first["content"]["parts"].empty()) {
        res.httpStatus = 502;
        res.error = "Gemini API candidate had no content parts.";
        return res;
    }

    std::string text;
    for (const auto& part : first["content"]["parts"]) {
        if (part.is_object() && part.contains("text") && part["text"].is_string()) {
            text += part["text"].get<std::string>();
        }
    }
    if (text.empty()) {
        res.httpStatus = 502;
        res.error = "Gemini API returned an empty response.";
        return res;
    }

    outModelText = std::move(text);
    res.ok = true;
    res.httpStatus = 200;
    return res;
}

struct AnchorConstraintSets {
    std::set<int> topIds;
    std::set<int> bottomIds;
    std::set<int> shoesIds;

    bool empty() const {
        return topIds.empty() && bottomIds.empty() && shoesIds.empty();
    }
};

bool buildAnchorConstraintSets(
    const WardrobeManager& wardrobe,
    const std::vector<int>& anchorItemIds,
    AnchorConstraintSets& outSets,
    std::string* error) {

    outSets = AnchorConstraintSets{};
    for (int id : anchorItemIds) {
        if (id <= 0) {
            if (error) *error = "Invalid anchor clothing ID provided.";
            return false;
        }
        const Clothing* item = wardrobe.findById(id);
        if (!item) {
            if (error) *error = "Selected anchor item #" + std::to_string(id) + " was not found in your wardrobe.";
            return false;
        }
        if (dynamic_cast<const Top*>(item)) {
            outSets.topIds.insert(id);
        } else if (dynamic_cast<const Bottom*>(item)) {
            outSets.bottomIds.insert(id);
        } else if (dynamic_cast<const Shoes*>(item)) {
            outSets.shoesIds.insert(id);
        }
    }
    return true;
}

std::string formatAnchorPromptInstructions(
    const WardrobeManager& wardrobe,
    const AnchorConstraintSets& anchors) {
    if (anchors.empty()) return "";
    auto describeSet = [&](const char* role, const std::set<int>& ids) -> std::string {
        if (ids.empty()) return "";
        std::string line = std::string(role) + " anchor (";
        line += (ids.size() == 1) ? "must use this item ID): " : "must choose one of these alternative item IDs): ";
        bool first = true;
        for (int id : ids) {
            const Clothing* item = wardrobe.findById(id);
            if (!first) line += ", ";
            line += "#" + std::to_string(id);
            if (item) {
                line += " (" + item->getColor() + " " + item->getSubtype() + ")";
            }
            first = false;
        }
        line += "\n";
        return line;
    };
    std::string out = "Optional garment anchors selected by the user (EVERY suggested outfit MUST satisfy all anchored categories, and fill any unanchored category with compatible wardrobe items):\n";
    out += describeSet("- Top", anchors.topIds);
    out += describeSet("- Bottom", anchors.bottomIds);
    out += describeSet("- Shoes", anchors.shoesIds);
    return out;
}

bool validateSuggestedOutfitCandidate(
    const WardrobeManager& wardrobe,
    const nlohmann::json& entry,
    const std::string& occasion,
    const std::string& season,
    const AnchorConstraintSets* anchors,
    const std::map<std::string, PinterestPin>* validPinsById,
    const OutfitRatingManager* ratings,
    std::set<std::tuple<int, int, int>>& seenCombos,
    GeminiOutfitSuggestion& outSuggestion) {

    if (!entry.is_object() ||
        !entry.contains("topId") || !entry["topId"].is_number_integer() ||
        !entry.contains("bottomId") || !entry["bottomId"].is_number_integer() ||
        !entry.contains("shoesId") || !entry["shoesId"].is_number_integer()) {
        return false;
    }

    int topId = entry["topId"].get<int>();
    int bottomId = entry["bottomId"].get<int>();
    int shoesId = entry["shoesId"].get<int>();

    const auto* topPtr = dynamic_cast<const Top*>(wardrobe.findById(topId));
    const auto* bottomPtr = dynamic_cast<const Bottom*>(wardrobe.findById(bottomId));
    const auto* shoesPtr = dynamic_cast<const Shoes*>(wardrobe.findById(shoesId));
    if (!topPtr || !bottomPtr || !shoesPtr) {
        return false; // Reject unknown or wrong-category item IDs
    }

    if (anchors && !anchors->empty()) {
        if (!anchors->topIds.empty() && anchors->topIds.count(topId) == 0) return false;
        if (!anchors->bottomIds.empty() && anchors->bottomIds.count(bottomId) == 0) return false;
        if (!anchors->shoesIds.empty() && anchors->shoesIds.count(shoesId) == 0) return false;
    }

    // Validate against existing rule-based occasion, season, and compatibility rules BEFORE ratings
    auto combo = std::make_tuple(topId, bottomId, shoesId);
    if (!seenCombos.insert(combo).second) {
        return false;
    }

    RecommendationCriteria crit;
    crit.occasion = occasion;
    crit.season = season;

    std::vector<std::string> reasons;
    if (entry.contains("reason") && entry["reason"].is_array()) {
        for (const auto& r : entry["reason"]) {
            if (r.is_string() && !CSVRepository::trim(r.get<std::string>()).empty()) {
                reasons.push_back(CSVRepository::trim(r.get<std::string>()));
            }
        }
    }
    int score = 0;
    if (!RecommendationEngine::isValidCombination(topPtr, bottomPtr, shoesPtr, crit, score, reasons)) {
        return false;
    }

    std::string outfitKey = OutfitRatingManager::makeKey(topId, bottomId, shoesId);
    int userRating = ratings ? ratings->getRating(outfitKey) : 0;
    int rankScore = score;
    if (userRating > 0) {
        rankScore += OutfitRatingManager::priorityDeltaForRating(userRating);
        std::string rText = OutfitRatingManager::ratingReasonText(userRating);
        if (!rText.empty()) {
            reasons.push_back(std::move(rText));
        }
    }

    GeminiOutfitSuggestion s;
    s.topId = topId;
    s.bottomId = bottomId;
    s.shoesId = shoesId;
    s.outfitKey = std::move(outfitKey);
    s.rating = userRating;
    s.title = entry.value("title", "");
    s.topDescription = topPtr->getColor() + " " + topPtr->getSubtype();
    s.bottomDescription = bottomPtr->getColor() + " " + bottomPtr->getSubtype();
    s.shoesDescription = shoesPtr->getColor() + " " + shoesPtr->getSubtype();
    s.score = score;
    s.rankScore = rankScore;
    s.reasons = std::move(reasons);

    if (validPinsById && entry.contains("pinRefs") && entry["pinRefs"].is_array()) {
        std::set<std::string> seenPinIds;
        for (const auto& pr : entry["pinRefs"]) {
            if (!pr.is_object() || !pr.contains("pinId") || !pr["pinId"].is_string()) continue;
            std::string pid = CSVRepository::trim(pr["pinId"].get<std::string>());
            auto pit = validPinsById->find(pid);
            if (pit == validPinsById->end() || !seenPinIds.insert(pid).second) {
                continue; // Reject hallucinated Pin IDs
            }
            PinReference ref;
            ref.pinId = pid;
            ref.title = pit->second.title.empty() ? pit->second.altText : pit->second.title;
            ref.link = pit->second.link;
            ref.imageUrl = pit->second.imageUrl;
            if (pr.contains("note") && pr["note"].is_string()) {
                ref.note = CSVRepository::trim(pr["note"].get<std::string>());
            }
            s.pinRefs.push_back(std::move(ref));
        }
    }

    outSuggestion = std::move(s);
    return true;
}

bool compareGeminiSuggestions(const GeminiOutfitSuggestion& a, const GeminiOutfitSuggestion& b) {
    if (a.rankScore != b.rankScore) {
        return a.rankScore > b.rankScore;
    }
    if (a.score != b.score) {
        return a.score > b.score;
    }
    if (a.topId != b.topId) {
        return a.topId < b.topId;
    }
    if (a.bottomId != b.bottomId) {
        return a.bottomId < b.bottomId;
    }
    return a.shoesId < b.shoesId;
}

} // namespace

bool GeminiService::isConfigured() {
    return !getApiKey().empty();
}

std::string GeminiService::getConfiguredModel() {
    const char* raw = std::getenv("GEMINI_MODEL");
    if (raw) {
        std::string trimmed = CSVRepository::trim(raw);
        if (!trimmed.empty()) return trimmed;
    }
    return "gemini-2.5-flash";
}

GeminiService::ServiceResult GeminiService::extractClothingAttributes(
    const std::string& imageBytes,
    const std::string& mimeType,
    const std::string& textHint,
    const std::vector<std::string>& availableOccasions,
    ExtractedClothingAttributes& outAttributes,
    const std::string& backImageBytes,
    const std::string& backMimeType) {

    if (imageBytes.empty() && backImageBytes.empty() && CSVRepository::trim(textHint).empty()) {
        return ServiceResult{false, 400, "Provide a clothing image or text description for AI attribute extraction."};
    }

    std::string occListStr = CSVRepository::joinTags(availableOccasions);
    std::string prompt =
        "Analyze the clothing item and classify it strictly into Smart Wardrobe's schema.\n"
        "Return a JSON object with keys: subtype, color, material, occasions, seasons, notes.\n"
        "Allowed subtypes (choose exact string): T-Shirt, Shirt, Hoodie, Sweater, Jeans, Cargo, Trousers, Sweatpants, Sneakers, Boots, Formal Shoes.\n"
        "Preferred colors: Black, White, Grey, Beige, Brown, Light Blue, Blue, Navy, Red, Green.\n"
        "material: short fabric/material string such as Cotton, Denim, Wool, Linen, Polyester, Leather, or empty string if unclear.\n"
        "Allowed occasions (choose 1 or more from): " + occListStr + ".\n"
        "Allowed seasons (choose 1 or more from): All Season, Summer, Winter, Monsoon.\n"
        "Respond with raw JSON only.";
    if (!CSVRepository::trim(textHint).empty()) {
        prompt += "\nUser description: " + CSVRepository::trim(textHint);
    }

    nlohmann::json parts = nlohmann::json::array();
    parts.push_back({{"text", prompt}});
    if (!imageBytes.empty()) {
        parts.push_back({{"text", "Front photo:"}});
        parts.push_back({
            {"inline_data", {
                {"mime_type", mimeType.empty() ? "image/jpeg" : mimeType},
                {"data", ImageStorage::base64Encode(imageBytes)}
            }}
        });
    }
    if (!backImageBytes.empty()) {
        parts.push_back({{"text", "Back photo:"}});
        parts.push_back({
            {"inline_data", {
                {"mime_type", backMimeType.empty() ? "image/jpeg" : backMimeType},
                {"data", ImageStorage::base64Encode(backImageBytes)}
            }}
        });
    }

    nlohmann::json reqBody = {
        {"contents", {{{"parts", parts}}}},
        {"generationConfig", {
            {"responseMimeType", "application/json"},
            {"temperature", 0.2}
        }}
    };

    std::string modelText;
    ServiceResult apiRes = postGeminiRequest(reqBody.dump(), modelText);
    if (!apiRes.ok) {
        return apiRes;
    }

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(stripMarkdownCodeFences(modelText));
    } catch (...) {
        return ServiceResult{false, 502, "Gemini returned non-JSON attribute output."};
    }

    if (!parsed.is_object()) {
        return ServiceResult{false, 502, "Gemini attribute output was not a JSON object."};
    }

    std::string rawSubtype = parsed.value("subtype", "");
    std::string validSubtype = matchSupportedSubtype(rawSubtype);
    if (validSubtype.empty()) {
        return ServiceResult{false, 422, "Could not map detected garment to a supported wardrobe subtype (T-Shirt, Shirt, Hoodie, Sweater, Jeans, Cargo, Trousers, Sweatpants, Sneakers, Boots, Formal Shoes)."};
    }

    outAttributes.subtype = validSubtype;
    outAttributes.type = ClothingFactory::getTypeForSubtype(validSubtype);
    outAttributes.color = normalizeColorName(parsed.value("color", ""));
    if (parsed.contains("material") && parsed["material"].is_string()) {
        std::string mat = CSVRepository::trim(parsed["material"].get<std::string>());
        if (mat.size() <= 60) {
            outAttributes.material = std::move(mat);
        }
    } else {
        outAttributes.material.clear();
    }

    std::vector<std::string> validOccs;
    if (parsed.contains("occasions")) {
        validOccs = matchKnownTags(parsed["occasions"], availableOccasions);
    }
    if (validOccs.empty()) {
        validOccs.push_back(availableOccasions.empty() ? "Casual" : availableOccasions.front());
    }
    outAttributes.occasions = std::move(validOccs);

    static const std::vector<std::string> kAllowedSeasons = {
        "All Season", "Summer", "Winter", "Monsoon"
    };
    std::vector<std::string> validSeasons;
    if (parsed.contains("seasons")) {
        validSeasons = matchKnownTags(parsed["seasons"], kAllowedSeasons);
    }
    if (validSeasons.empty()) {
        validSeasons.push_back("All Season");
    }
    outAttributes.seasons = std::move(validSeasons);
    outAttributes.notes = parsed.value("notes", "");

    return ServiceResult{true, 200, ""};
}

GeminiService::ServiceResult GeminiService::suggestOutfits(
    const WardrobeManager& wardrobe,
    const std::string& occasion,
    const std::string& season,
    const std::string& userPrompt,
    int maxResults,
    std::vector<GeminiOutfitSuggestion>& outSuggestions,
    const OutfitRatingManager* ratings,
    const std::vector<int>& anchorItemIds) {

    outSuggestions.clear();
    if (wardrobe.empty()) {
        return ServiceResult{false, 400, "Wardrobe is empty. Add clothing items first."};
    }

    AnchorConstraintSets anchors;
    std::string anchorErr;
    if (!buildAnchorConstraintSets(wardrobe, anchorItemIds, anchors, &anchorErr)) {
        return ServiceResult{false, 400, anchorErr};
    }

    int limit = (maxResults > 0 && maxResults <= 10) ? maxResults : 4;
    std::string prompt =
        "You are a wardrobe stylist. Suggest up to " + std::to_string(limit) +
        " cohesive outfits using ONLY item IDs from the provided wardrobe JSON.\n"
        "Each outfit MUST have exactly 1 Top (topId), 1 Bottom (bottomId), and 1 Shoes (shoesId).\n"
        "Only combine items that match the target occasion and season and are stylistically compatible.\n"
        "Never invent item IDs. Return JSON: {\"outfits\": [{\"topId\": int, \"bottomId\": int, \"shoesId\": int, \"title\": string, \"reason\": [string]}]}.\n";
    if (!CSVRepository::trim(occasion).empty()) {
        prompt += "Target occasion: " + CSVRepository::trim(occasion) + "\n";
    }
    if (!CSVRepository::trim(season).empty()) {
        prompt += "Target season: " + CSVRepository::trim(season) + "\n";
    }
    prompt += formatAnchorPromptInstructions(wardrobe, anchors);
    if (!CSVRepository::trim(userPrompt).empty()) {
        prompt += "User styling request: " + CSVRepository::trim(userPrompt) + "\n";
    }
    auto ratingSummary = buildRatingsSummaryForPrompt(ratings);
    if (!ratingSummary.empty()) {
        prompt += "Past outfit ratings (1-5 stars; prefer 4-5 star combinations, avoid 1-2 star ones, unrated stays eligible):\n" + ratingSummary.dump() + "\n";
    }
    prompt += "Wardrobe items:\n" + buildWardrobeJsonForPrompt(wardrobe).dump();

    nlohmann::json reqBody = {
        {"contents", {{{"parts", {{{"text", prompt}}}}}}},
        {"generationConfig", {
            {"responseMimeType", "application/json"},
            {"temperature", 0.4}
        }}
    };

    std::string modelText;
    ServiceResult apiRes = postGeminiRequest(reqBody.dump(), modelText);
    if (!apiRes.ok) {
        return apiRes;
    }

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(stripMarkdownCodeFences(modelText));
    } catch (...) {
        return ServiceResult{false, 502, "Gemini returned malformed JSON for outfit suggestions."};
    }

    if (!parsed.is_object() || !parsed.contains("outfits") || !parsed["outfits"].is_array()) {
        return ServiceResult{false, 502, "Gemini response missing 'outfits' array."};
    }

    std::set<std::tuple<int, int, int>> seenCombos;
    for (const auto& entry : parsed["outfits"]) {
        GeminiOutfitSuggestion s;
        if (validateSuggestedOutfitCandidate(wardrobe, entry, occasion, season, &anchors, nullptr, ratings, seenCombos, s)) {
            outSuggestions.push_back(std::move(s));
        }
    }

    std::sort(outSuggestions.begin(), outSuggestions.end(), compareGeminiSuggestions);
    if (static_cast<int>(outSuggestions.size()) > limit) {
        outSuggestions.resize(static_cast<std::size_t>(limit));
    }

    if (outSuggestions.empty()) {
        return ServiceResult{false, 422,
            anchors.empty()
                ? "Gemini suggestions did not pass wardrobe, occasion/season, and compatibility validation. Use the rule-based generator as fallback."
                : "Gemini suggestions did not satisfy your selected anchor items, occasion/season, and compatibility validation. Try clearing anchors or using the rule-based fallback."};
    }

    return ServiceResult{true, 200, ""};
}

GeminiService::ServiceResult GeminiService::suggestPinterestInspiredOutfits(
    const WardrobeManager& wardrobe,
    const std::string& occasion,
    const std::string& season,
    const std::string& boardName,
    const std::vector<PinterestPin>& pins,
    const std::vector<PinImagePayload>& pinImages,
    const std::string& userPrompt,
    int maxResults,
    std::vector<GeminiOutfitSuggestion>& outSuggestions,
    int* outRejectedCount,
    const OutfitRatingManager* ratings,
    const std::vector<GarmentImagePayload>& garmentImages,
    const std::vector<int>& anchorItemIds) {

    outSuggestions.clear();
    if (outRejectedCount) *outRejectedCount = 0;

    if (wardrobe.empty()) {
        return ServiceResult{false, 400, "Wardrobe is empty. Add clothing items first."};
    }
    if (pins.empty()) {
        return ServiceResult{false, 400, "Selected Pinterest board has no Pins to draw inspiration from."};
    }

    AnchorConstraintSets anchors;
    std::string anchorErr;
    if (!buildAnchorConstraintSets(wardrobe, anchorItemIds, anchors, &anchorErr)) {
        return ServiceResult{false, 400, anchorErr};
    }

    std::map<std::string, PinterestPin> validPinsById;
    nlohmann::json pinsJson = nlohmann::json::array();
    for (const auto& p : pins) {
        validPinsById[p.id] = p;
        pinsJson.push_back({
            {"pinId", p.id},
            {"title", p.title},
            {"description", p.description},
            {"altText", p.altText},
            {"link", p.link},
            {"dominantColor", p.dominantColor},
            {"mediaType", p.mediaType}
        });
    }

    int limit = (maxResults > 0 && maxResults <= 8) ? maxResults : 4;
    std::string prompt =
        "You are a wardrobe stylist generating outfits inspired by a user's Pinterest board.\n"
        "Suggest up to " + std::to_string(limit) + " outfits using ONLY item IDs from the provided wardrobe JSON.\n"
        "Strict rules:\n"
        "1. Every outfit MUST include exactly 1 Top (topId), 1 Bottom (bottomId), and 1 Shoes (shoesId) from the wardrobe.\n"
        "2. All 3 items MUST match the requested occasion and season (note: 'All Season' matches any season).\n"
        "3. Combine items that follow practical style compatibility (no Formal Shoes with Sweatpants, no Shirt with Sweatpants, no Hoodie with Trousers).\n"
        "4. Consider garment material/fabric (when specified) and any garment photos alongside the Pinterest board's Pins, citing relevant pinId values in pinRefs.\n"
        "5. Never invent item IDs or Pin IDs.\n"
        "Return JSON strictly matching:\n"
        "{\"outfits\": [{\"topId\": int, \"bottomId\": int, \"shoesId\": int, \"title\": string, \"reason\": [string], \"pinRefs\": [{\"pinId\": string, \"note\": string}]}]}\n";

    if (!CSVRepository::trim(occasion).empty()) {
        prompt += "Target occasion: " + CSVRepository::trim(occasion) + "\n";
    }
    if (!CSVRepository::trim(season).empty()) {
        prompt += "Target season: " + CSVRepository::trim(season) + "\n";
    }
    if (!CSVRepository::trim(boardName).empty()) {
        prompt += "Selected Pinterest board: " + CSVRepository::trim(boardName) + "\n";
    }
    prompt += formatAnchorPromptInstructions(wardrobe, anchors);
    if (!CSVRepository::trim(userPrompt).empty()) {
        prompt += "Additional styling request: " + CSVRepository::trim(userPrompt) + "\n";
    }
    auto ratingSummary = buildRatingsSummaryForPrompt(ratings);
    if (!ratingSummary.empty()) {
        prompt += "Past outfit ratings (1-5 stars; favor 4-5 star combinations, avoid 1-2 star ones, unrated stays eligible):\n" + ratingSummary.dump() + "\n";
    }
    prompt += "Pinterest board Pins:\n" + pinsJson.dump() + "\n";
    prompt += "User Wardrobe items:\n" + buildWardrobeJsonForPrompt(wardrobe).dump();

    nlohmann::json parts = nlohmann::json::array();
    parts.push_back({{"text", prompt}});
    for (const auto& pImg : pinImages) {
        parts.push_back({{"text", "Reference Pin image for pinId " + pImg.pinId +
                                  (pImg.title.empty() ? "" : (" (" + pImg.title + ")")) + ":"}});
        parts.push_back({
            {"inline_data", {
                {"mime_type", pImg.mimeType},
                {"data", ImageStorage::base64Encode(pImg.bytes)}
            }}
        });
    }
    for (const auto& gImg : garmentImages) {
        parts.push_back({{"text", "Wardrobe item #" + std::to_string(gImg.clothingId) +
                                  " (" + gImg.side + " photo" +
                                  (gImg.label.empty() ? "" : (": " + gImg.label)) + "):"}});
        parts.push_back({
            {"inline_data", {
                {"mime_type", gImg.mimeType},
                {"data", ImageStorage::base64Encode(gImg.bytes)}
            }}
        });
    }

    nlohmann::json reqBody = {
        {"contents", {{{"parts", parts}}}},
        {"generationConfig", {
            {"responseMimeType", "application/json"},
            {"temperature", 0.35}
        }}
    };

    std::string modelText;
    ServiceResult apiRes = postGeminiRequest(reqBody.dump(), modelText);
    if (!apiRes.ok) {
        return apiRes;
    }

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(stripMarkdownCodeFences(modelText));
    } catch (...) {
        return ServiceResult{false, 502, "Gemini returned malformed JSON for Pinterest-inspired outfits."};
    }

    if (!parsed.is_object() || !parsed.contains("outfits") || !parsed["outfits"].is_array()) {
        return ServiceResult{false, 502, "Gemini response missing 'outfits' array."};
    }

    int rejected = 0;
    std::set<std::tuple<int, int, int>> seenCombos;
    for (const auto& entry : parsed["outfits"]) {
        GeminiOutfitSuggestion s;
        if (validateSuggestedOutfitCandidate(wardrobe, entry, occasion, season, &anchors, &validPinsById, ratings, seenCombos, s)) {
            outSuggestions.push_back(std::move(s));
        } else {
            ++rejected;
        }
    }

    std::sort(outSuggestions.begin(), outSuggestions.end(), compareGeminiSuggestions);
    if (static_cast<int>(outSuggestions.size()) > limit) {
        outSuggestions.resize(static_cast<std::size_t>(limit));
    }

    if (outRejectedCount) *outRejectedCount = rejected;

    if (outSuggestions.empty()) {
        return ServiceResult{false, 422,
            anchors.empty()
                ? "All Gemini outfit candidates failed wardrobe, occasion/season, or compatibility validation. Use the rule-based generator as fallback."
                : "Gemini outfit candidates did not satisfy your selected anchor items, occasion/season, or compatibility rules. Clear anchors or try the rule-based fallback."};
    }

    return ServiceResult{true, 200, ""};
}

nlohmann::json GeminiService::attributesToJson(const ExtractedClothingAttributes& attrs) {
    return {
        {"type", attrs.type},
        {"subtype", attrs.subtype},
        {"color", attrs.color},
        {"material", attrs.material},
        {"occasions", attrs.occasions},
        {"seasons", attrs.seasons},
        {"notes", attrs.notes}
    };
}

nlohmann::json GeminiService::suggestionsToJson(const std::vector<GeminiOutfitSuggestion>& suggestions) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& s : suggestions) {
        nlohmann::json refs = nlohmann::json::array();
        for (const auto& r : s.pinRefs) {
            refs.push_back({
                {"pinId", r.pinId},
                {"title", r.title},
                {"link", r.link},
                {"imageUrl", r.imageUrl},
                {"note", r.note}
            });
        }
        arr.push_back({
            {"topId", s.topId},
            {"bottomId", s.bottomId},
            {"shoesId", s.shoesId},
            {"outfitKey", s.outfitKey},
            {"rating", s.rating},
            {"title", s.title},
            {"top", s.topDescription},
            {"bottom", s.bottomDescription},
            {"shoes", s.shoesDescription},
            {"score", s.score},
            {"rankScore", s.rankScore},
            {"reason", s.reasons},
            {"pinRefs", refs}
        });
    }
    return arr;
}

bool compareGeminiSuggestions(const GeminiOutfitSuggestion& a, const GeminiOutfitSuggestion& b) {
    if (a.rankScore != b.rankScore) {
        return a.rankScore > b.rankScore;
    }
    if (a.score != b.score) {
        return a.score > b.score;
    }
    if (a.topId != b.topId) {
        return a.topId < b.topId;
    }
    if (a.bottomId != b.bottomId) {
        return a.bottomId < b.bottomId;
    }
    return a.shoesId < b.shoesId;
}

} // namespace smartwardrobe
