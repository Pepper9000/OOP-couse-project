# Smart Wardrobe

**Smart Wardrobe** is a full-stack local wardrobe management and outfit recommendation web application powered by a **C++17 domain & WinSock2 HTTP backend** and a **dark-editorial vanilla HTML/CSS/JavaScript frontend**. Users organize clothing pieces with required front photos, optional back photos, fabric/material tags, and persistent piece favorites, curate custom outfits and local inspiration boards, rate generated pairings (1–5 stars), and generate context-aware **Top + Bottom + Shoes** outfits via either a deterministic rule engine or optional **Gemini AI** integration.

> **Authority Note:** This documentation reflects the current local working copy (`c:\Smart wardrobe`), including uncommitted local updates (persistent garment favorites, image-backed starter wardrobe curation, dark-editorial Archive UI, compact UI fixes, and updated favicons).

---

## Table of Contents

1. [Project Overview & Features](#project-overview--features)
2. [Architecture & Data Flow](#architecture--data-flow)
3. [Object-Oriented Programming (OOP) Analysis](#object-oriented-programming-oop-analysis)
4. [Source File Map](#source-file-map)
5. [Technical Concepts & Endpoints](#technical-concepts--endpoints)
6. [Build, Seed, and Run Instructions](#build-seed-and-run-instructions)
7. [Environment Variables](#environment-variables)
8. [Verification Status](#verification-status)
9. [Suggested 4-Person Presentation / Contribution Split](#suggested-4-person-presentation--contribution-split)

---

## Project Overview & Features

### Core Capabilities
- **Rotating Archive Homepage (`index.html`, `app.js`, `style.css`)**:
  - Displays twin circular hanging rails populated dynamically on each full page load with up to **8 unique garments that have valid front photos**.
  - Prioritizes favorited clothing pieces first; falls back to random sampling across all image-bearing items when no clothing favorites exist, keeping selection stable across tab switches and ordinary UI re-renders.
  - Displays an honest empty state CTA when no photo-backed garments exist (never falls back to synthetic color swatches).
- **Wardrobe Management & CRUD (`WardrobeManager`, `Server`, `app.js`)**:
  - Search and filter pieces by category (`Top`, `Bottom`, `Shoes`), subtype, color, occasion, season, and keyword (including `material`).
  - Create new clothing pieces with **required front photo**, **optional back photo**, subtype, color, optional `material` (up to 60 characters), occasions, and seasons via atomic multipart upload (`POST /api/clothes`), preventing orphaned items or duplicates on failed image uploads.
  - Edit items in place (`PUT /api/clothes/{id}`), replace/delete front or back photos, find attribute-similar pieces (`GET /api/clothes/{id}/similar`), and toggle persistent piece favorites (`POST /api/clothes/{id}/favorite`, distinct from outfit favorites and 1–5 star outfit ratings).
- **Outfit Generation, Anchors, Validation & Ratings (`RecommendationEngine`, `OutfitRatingManager`, `GeminiService`, `OutfitManager`)**:
  - Deterministic rule-based scoring (`POST /api/outfits/generate`) across `(Top, Bottom, Shoes)` combinations using occasion/season filtering, hard subtype compatibility validation, color harmony, and shoe integration (`RecommendationEngine::isValidCombination`).
  - Optional garment anchors (`anchorItemIds`): no selection generates from the full eligible wardrobe; selecting items constrains matching categories as required anchors (cross-category) or alternatives (within the same category).
  - Persistent 1–5 star outfit ratings keyed by sorted item IDs (`backend/data/ratings.csv`), decoupled from the raw compatibility score (`score_`) via a separate `rankScore_` sorting value so ratings prioritize ordering without masking compatibility mismatches.
  - Saved custom outfits (`POST`/`GET`/`PUT`/`DELETE /api/outfits`) with rationale/explanation notes and custom occasion management (`OccasionManager`, `backend/data/occasions.csv`).
- **Local Inspiration Boards & Attribute Similarity (`BoardManager`)**:
  - Create curated mood boards (`backend/data/boards.json`) combining uploaded inspiration images (`backend/data/uploads/boards/`), notes, attached wardrobe pieces, attached saved outfits, and similarity search.
- **Optional Gemini AI Integration (`GeminiService`, `HttpClient`)**:
  - Server-side attribute extraction from garment photos/text hints (`POST /api/ai/extract-attributes`) and AI outfit suggestions (`POST /api/ai/suggest-outfits`), strictly validated against live `WardrobeManager` IDs, anchor constraints, occasion/season filters, and `RecommendationEngine::isValidCombination`.
- **Sample Image Attribution & Idempotent Seeding**:
  - Starter wardrobe (`backend/data/sample_wardrobe_seed.csv`, mirrored in `backend/data/wardrobe.csv`) includes 9 permissively licensed local garment photographs documented in [backend/data/IMAGE_ATTRIBUTION.md](backend/data/IMAGE_ATTRIBUTION.md) and imported idempotently via [scripts/seed_wardrobe.ps1](scripts/seed_wardrobe.ps1).
- **Dark-Theme Favicons**:
  - Custom [favicon.svg](favicon.svg) and [favicon.ico](favicon.ico) served at `/favicon.svg` and `/favicon.ico` and linked from [index.html](index.html).
- **Pinterest Integration *(Future Scope)***:
  - OAuth 2.0 / API v5 client scaffolding (`PinterestService`, `/api/pinterest/*`, `/api/outfits/generate-inspired`) exists in the backend with encrypted Windows DPAPI token storage (`backend/data/.secrets/pinterest_tokens.dpapi`) and unconfigured UI notices, and is treated as **future scope** requiring external Pinterest Developer App credentials; all core wardrobe, rule-based generation, Gemini AI, image upload, ratings, and local board workflows operate independently without Pinterest.

---

## Architecture & Data Flow

### High-Level Architecture
- **Presentation Layer**: Static single-page frontend (`index.html`, `style.css`, `app.js`) served directly by the C++ backend on `http://127.0.0.1:18080/` (with relative `API_BASE` when hosted by the backend).
- **Transport & Routing Layer**: Embedded Windows WinSock2 loopback HTTP server (`Server`) parsing HTTP/1.1 requests (including multipart/form-data, JSON, and raw `image/*` payloads), routing REST endpoints (`/api/*`), and serving static assets + validated `/api/images/{category}/{filename}` files.
- **Domain & Business Logic Layer**: `smart_wardrobe_domain` static library containing the `Clothing` inheritance hierarchy, `ClothingFactory`, `WardrobeManager`, `Outfit`, `RecommendationEngine`, `OutfitManager`, `OccasionManager`, `OutfitRatingManager`, `BoardManager`, `ImageStorage`, and external HTTPS clients (`HttpClient` over WinINet for `GeminiService` / future `PinterestService`).
- **Persistence Layer**:
  - Wardrobe items: RFC 4180 CSV (`backend/data/wardrobe.csv`) via atomic temp-file writes (`CSVRepository`).
  - Saved outfits, occasions, ratings: CSV files (`outfits.csv`, `occasions.csv`, `ratings.csv`).
  - Inspiration boards: JSON (`boards.json`).
  - Uploaded & starter media: Binary image files in `backend/data/uploads/clothes/` and `backend/data/uploads/boards/`.

### Request & Data Flow
1. **Startup (`main.cpp` -> `Server::initPersistence`)**:
   - Configures storage paths relative to `dataFilePath_` (`backend/data/wardrobe.csv` by default, or isolated per-stem paths for custom/test CSV files).
   - Loads `wardrobe.csv` into `WardrobeManager` via `CSVRepository::load` (falling back to `backend/data/sample_wardrobe_seed.csv` if `wardrobe.csv` does not exist), then initializes upload directories, `OccasionManager`, `OutfitManager`, `BoardManager`, `OutfitRatingManager`, and optional stored Pinterest token metadata.
2. **Page Load -> Archive & Wardrobe Display**:
   - Browser requests `/`, `style.css`, `app.js`, `/favicon.svg`, and `/favicon.ico`.
   - `init()` in `app.js` queries `/api/health`, `/api/clothes`, `/api/occasions`, `/api/outfits`, `/api/boards`, `/api/outfits/ratings`, `/api/ai/status`, and `/api/pinterest/status`.
   - `renderRotatingArchive()` selects up to 8 photo-backed items (`frontImageUrl`) once per full page load (favorited items prioritized, otherwise random), requesting binary photos via `/api/images/clothes/<filename>`.
3. **Add / Edit / Favorite Piece**:
   - Adding a garment sends `multipart/form-data` (`item` JSON + `frontImage` + optional `backImage`) to `POST /api/clothes`; `Server` validates JSON via `JsonSerialization::jsonToClothing`, validates image magic bytes/sizes via `ImageStorage`, saves files, persists `wardrobe.csv` atomically, and rolls back files/state if persistence fails.
   - Toggling a Wardrobe favorite sends `POST /api/clothes/{id}/favorite`, updating `Clothing::favorite_` and atomically rewriting `wardrobe.csv`.
4. **Outfit Recommendation & Rating**:
   - `POST /api/outfits/generate` runs `RecommendationEngine::recommend` against `WardrobeManager` and `OutfitRatingManager`, validates compatibility, sorts by `rankScore_` -> `score_` -> item IDs, and returns JSON via `JsonSerialization::outfitsToJson`.
   - When `GEMINI_API_KEY` is configured, `POST /api/ai/suggest-outfits` calls `GeminiService` over HTTPS (`HttpClient`), validates every returned ID combination through `RecommendationEngine::isValidCombination`, applies bounded rating adjustments to `rankScore`, and surfaces honest quota/config errors if unavailable.

---

## Object-Oriented Programming (OOP) Analysis

The C++ backend is organized around explicit domain entities, managers, and utility services under `namespace smartwardrobe`. Below is an evidence-backed assessment of how each OOP concept appears—and where usage is intentionally limited or missing.

### 1. Classes & Objects
- **Hierarchy & Domain Classes**: Abstract `Clothing`, intermediate `Top`, `Bottom`, `Shoes`, 11 concrete garment subclasses (`TShirt`, `Shirt`, `Hoodie`, `Sweater`, `Jeans`, `Cargo`, `Trousers`, `Sweatpants`, `Sneakers`, `Boots`, `FormalShoes`), and `Outfit`.
- **Managers & Services**: `WardrobeManager`, `ClothingFactory`, `CSVRepository`, `JsonSerialization`, `ImageStorage`, `OutfitManager`, `OccasionManager`, `BoardManager`, `OutfitRatingManager`, `RecommendationEngine`, `GeminiService`, `PinterestService`, `HttpClient`, `Server`.
- **Plain Value Structs (`struct`)**: Data-transfer/criteria containers such as `FilterCriteria`, `RecommendationCriteria`, `SavedOutfit`, `InspirationBoard`, `BoardImage`, `BoardNote`, `SimilarItemMatch`, `CSVTable`, and `GeminiOutfitSuggestion`.

### 2. Encapsulation
- **Evidence**:
  - `Clothing` (`backend/include/Clothing.h#L46-L58`) stores `id_`, `subtype_`, `color_`, `occasions_`, `seasons_`, `imagePath_`, `backImagePath_`, `material_`, `favorite_`, and `liveCount_` as `private` members. Access is mediated by `const` getters and constrained mutators (`setFrontImagePath`, `setBackImagePath`, `setMaterial`, `setFavorite`).
  - `WardrobeManager` (`backend/include/WardrobeManager.h#L156-L158`) keeps `std::vector<std::unique_ptr<Clothing>> items_` private; mutations must go through `addItem`, `updateItem`, `removeItem`, and `clear`, which enforce unique IDs and case-insensitive duplicate prevention (`hasDuplicate`).
  - `Server` (`backend/include/Server.h#L66-L78`) hides WinSock socket handles (`listenSocket_`), `running_` atomic state, path configuration, and HTTP framing behind its public lifecycle (`initPersistence`, `run`, `stop`).
- **Honest Notes**:
  - `Clothing` enforces pseudo-immutability on identity fields (`id_`, `subtype_`, `color_` have no setters; updates construct a replacement object via `WardrobeManager::updateItem`), whereas `material_`, `imagePath_`, `backImagePath_`, and `favorite_` expose direct setters.
  - Data-transfer structs like `SavedOutfit`, `InspirationBoard`, `FilterCriteria`, and `OutfitRatingManager::RatingEntry` use public fields validated by their owning manager classes rather than private fields with getters/setters.

### 3. Abstraction
- **Evidence**:
  - `Clothing` (`backend/include/Clothing.h#L40`) defines a pure virtual method `virtual std::string getType() const = 0;`, making `Clothing` a non-instantiable abstract concept representing any wardrobe garment.
  - `CSVRepository` (`backend/include/CSVRepository.h`) abstracts RFC 4180 CSV quoting, tag pipe-splitting, schema resolution (legacy 5/6/8-column and 9-column formats), and atomic file writes behind `load()` and `save()`.
  - `ImageStorage` (`backend/include/ImageStorage.h`) hides Win32/POSIX directory creation, multipart/base64 extraction, magic-byte inspection (`JPEG`/`PNG`/`WebP`), and path-traversal guards (`isSafeRelativePath`) behind `saveImage()` / `readImage()`.
- **Honest Limitations**:
  - The repository and service layers do **not** define abstract interface classes (there is no `IRepository` or `IRecommendationStrategy` base class). Storage (`CSVRepository`) and scoring (`RecommendationEngine`) are concrete utility classes composed mostly of `static` functions, so alternative backends (e.g., SQLite) cannot be swapped polymorphically without changing call sites.

### 4. Inheritance
- **Evidence**:
  - **2-level single inheritance tree** rooted at `Clothing`:
    - `Clothing` (`backend/include/Clothing.h`)
      - `Top` (`backend/include/Top.h`, `protected` ctor, `getType()` marked `final`) -> `TShirt`, `Shirt`, `Hoodie`, `Sweater` (`backend/src/Top.cpp`)
      - `Bottom` (`backend/include/Bottom.h`, `protected` ctor, `getType()` marked `final`) -> `Jeans`, `Cargo`, `Trousers`, `Sweatpants` (`backend/src/Bottom.cpp`)
      - `Shoes` (`backend/include/Shoes.h`, `protected` ctor, `getType()` marked `final`) -> `Sneakers`, `Boots`, `FormalShoes` (`backend/src/Shoes.cpp`)
  - Protected constructors in `Top`, `Bottom`, and `Shoes` prevent external code from instantiating intermediate categories directly while allowing leaf subclasses to forward fixed subtype strings cleanly (`TShirt::TShirt(...) : Top(id, "T-Shirt", ...)`).
- **Honest Limitations**:
  - The 11 concrete leaf subclasses carry no additional member variables or overridden methods beyond calling their category constructor. Behavior differences among subtypes (e.g., `Formal Shoes` vs `Sneakers`) live as string checks in `RecommendationEngine::scoreSubtypeCompatibility` rather than polymorphic overrides on the subclasses themselves.

### 5. Polymorphism
- **Runtime Polymorphism (Virtual Dispatch & RTTI)**:
  - `Clothing::getType()` is pure virtual and resolved dynamically at runtime (`Top::getType()` -> `"Top"`, `Bottom::getType()` -> `"Bottom"`, `Shoes::getType()` -> `"Shoes"`) through `Clothing&` / `Clothing*` pointers in `JsonSerialization::clothingToJson`, `WardrobeManager::hasDuplicate`, and `WardrobeManager::filterByType`.
  - `Clothing::~Clothing()` (`backend/include/Clothing.h#L16`) is `virtual`, guaranteeing proper derived destruction when `std::unique_ptr<Clothing>` elements are destroyed inside `WardrobeManager`.
  - `ClothingFactory::create(...)` (`backend/src/ClothingFactory.cpp`) instantiates the concrete subclass and returns `std::unique_ptr<Clothing>`.
  - `RecommendationEngine::recommend` (`backend/src/RecommendationEngine.cpp#L348-L388`) downcasts base `Clothing*` pointers using RTTI (`dynamic_cast<const Top*>`, `dynamic_cast<const Bottom*>`, `dynamic_cast<const Shoes*>`) to place items into strongly typed `Outfit` slots.
- **Compile-Time / Ad-Hoc Polymorphism (Overloading)**:
  - Constructor/function overloading: `WardrobeManager::hasDuplicate` (3 overloads), `WardrobeManager::findById` / `getAllItems` (`const` & non-`const` overloads), `ClothingFactory::create` (2 overloads), `CSVRepository::load` / `save` (`std::string*` and `std::string&` error parameter overloads), `OutfitRatingManager::makeKey` (`(topId, bottomId, shoesId)` vs `vector<int>`), `JsonSerialization::clothingListToJson` (2 overloads).
  - Operator overloading: `friend std::ostream& operator<<(std::ostream& output, const Clothing& clothing)` (`backend/src/Clothing.cpp#L88-L91`).
- **Honest Limitations**:
  - Runtime virtual dispatch is narrow: only `getType()` and `~Clothing()` are `virtual`. `RecommendationEngine` still depends on `dynamic_cast` to separate categories instead of double-dispatch or virtual scoring interfaces.

### 6. Composition, Aggregation & Ownership Semantics
- **Exclusive Ownership (Strong Composition)**: `WardrobeManager` owns polymorphic garments via `std::vector<std::unique_ptr<Clothing>> items_` (`WardrobeManager.h#L157`). Removing an item from `WardrobeManager` immediately destroys it.
- **Composite Application Services**: `Server` owns sub-managers by value (`ImageStorage imageStorage_`, `OutfitManager outfitManager_`, `OccasionManager occasionManager_`, `BoardManager boardManager_`, `OutfitRatingManager ratingManager_`, `PinterestService pinterestService_`) while holding a non-owning reference `WardrobeManager& manager_` (`Server.h#L67-L78`).
- **Non-Owning Pointer Aggregation**: `Outfit` (`backend/include/Outfit.h#L54-L56`) holds non-owning pointers `const Top*`, `const Bottom*`, and `const Shoes*` into `WardrobeManager`, allowing `std::vector<Outfit>` to be sorted and copied safely without slicing or cloning `Clothing` objects. (This relies on `WardrobeManager` outliving returned `Outfit` results.)
- **Reference-by-ID Integrity**: `SavedOutfit`, `InspirationBoard`, and `OutfitRatingManager` store integer clothing/outfit IDs rather than raw pointers or duplicated `Clothing` instances. When a clothing item is deleted in `Server.cpp#L1142-L1150`, `outfitManager_.removeClothingReference(id)`, `boardManager_.removeClothingReference(id)`, and `ratingManager_.removeClothingReference(id)` prune dangling references.

### 7. Constructors, Destructors, Copy/Move Control, & Static Members
- **Member Initialization & Move Semantics**: `Clothing`, `Top`, `Bottom`, `Shoes`, `Outfit`, and manager constructors use member initializer lists with `std::move`.
- **Deleted Copy/Move to Prevent Slicing**: `Clothing` explicitly deletes copy construction, copy assignment, move construction, and move assignment (`Clothing.h#L18-L21`). `WardrobeManager` deletes copy operations and defaults move operations (`WardrobeManager.h#L36-L41`) cleanly around `unique_ptr`.
- **RAII Lifecycle Management**:
  - `Clothing::Clothing` increments `static std::size_t liveCount_` and `virtual ~Clothing()` decrements it (`Clothing.cpp#L17-L22`), exposed via `Clothing::liveCount()` for object-lifetime leak verification.
  - `Server::Server` initializes WinSock (`WSAStartup`) and paths; `Server::~Server` calls `stop()` and `WSACleanup()` (`Server.cpp#L285-L297`), non-copyable (`Server.h#L37-L38`).

### 8. Missing or Intentionally Unused C++ Mechanisms
- **No user-defined C++ templates** (uses standard library templates `std::vector`, `std::map`, `std::set`, `std::unique_ptr`, and third-party `nlohmann::json`).
- **No multiple inheritance or interface mixins**.
- **Static service/utility pattern** (`RecommendationEngine`, `JsonSerialization`, `GeminiService`, `HttpClient`) rather than stateful dependency-injected polymorphic strategy objects.

---

## Source File Map

| Path | Responsibility |
| --- | --- |
| **Root Frontend & Config** | |
| [index.html](index.html) | App shell, two-row shared header, Rotating Archive hero & destination tabs, Wardrobe, Add Clothes, Outfits, and Boards views. |
| [style.css](style.css) | Dark-editorial theme tokens (`#131313` surface, `#C0C9BD` sage accents), Rotating Archive rail/circle transforms, responsive layout, compact inputs, `[hidden]` guards, reduced-motion rules. |
| [app.js](app.js) | Vanilla JS SPA controller: API client, session-stable favorites-first Rotating Archive sampling, Wardrobe filtering/favorites, multipart Add/Edit forms, Outfits generation/ratings/anchors, Boards UI. |
| [favicon.svg](favicon.svg) / [favicon.ico](favicon.ico) | Dark editorial hanger favicons served cleanly by `Server.cpp`. |
| [.env.example](.env.example) | Template environment variable names (`GEMINI_API_KEY`, `GEMINI_MODEL`, future Pinterest OAuth vars) without secrets. |
| [scripts/seed_wardrobe.ps1](scripts/seed_wardrobe.ps1) | Idempotent PowerShell script merging `sample_wardrobe_seed.csv` into `wardrobe.csv` after verifying local image files without duplicating or overwriting user items. |
| **C++ Build & Entrypoint** | |
| [backend/CMakeLists.txt](backend/CMakeLists.txt) | C++17 CMake config building `smart_wardrobe_domain`, `smart_wardrobe_server`, and 5 CTest executables (`wininet`, `crypt32`, `ws2_32` on Windows). |
| [backend/src/main.cpp](backend/src/main.cpp) | CLI/env configuration (`WARDROBE_DATA_FILE`, `[port] [data_file_path]`), signal handlers (`SIGINT`/`SIGTERM`), server bootstrap. |
| **Domain Hierarchy & Wardrobe Core** | |
| [backend/include/Clothing.h](backend/include/Clothing.h) / [backend/src/Clothing.cpp](backend/src/Clothing.cpp) | Abstract base class `Clothing`, pure virtual `getType()`, image paths, `material_`, `favorite_`, `liveCount_`, deleted copy/move, `operator<<`. |
| [backend/include/Top.h](backend/include/Top.h) / [backend/src/Top.cpp](backend/src/Top.cpp) | `Top` intermediate class and `TShirt`, `Shirt`, `Hoodie`, `Sweater` concrete classes. |
| [backend/include/Bottom.h](backend/include/Bottom.h) / [backend/src/Bottom.cpp](backend/src/Bottom.cpp) | `Bottom` intermediate class and `Jeans`, `Cargo`, `Trousers`, `Sweatpants` concrete classes. |
| [backend/include/Shoes.h](backend/include/Shoes.h) / [backend/src/Shoes.cpp](backend/src/Shoes.cpp) | `Shoes` intermediate class and `Sneakers`, `Boots`, `FormalShoes` concrete classes. |
| [backend/include/ClothingFactory.h](backend/include/ClothingFactory.h) / [backend/src/ClothingFactory.cpp](backend/src/ClothingFactory.cpp) | Subtype validation, type mapping, and factory `create(...)` returning `std::unique_ptr<Clothing>`. |
| [backend/include/WardrobeManager.h](backend/include/WardrobeManager.h) / [backend/src/WardrobeManager.cpp](backend/src/WardrobeManager.cpp) | Move-only `unique_ptr<Clothing>` container with ID uniqueness, `(type, subtype, color)` duplicate checks, and multi-criteria filtering. |
| [backend/include/Outfit.h](backend/include/Outfit.h) / [backend/src/Outfit.cpp](backend/src/Outfit.cpp) | Generated `(Top*, Bottom*, Shoes*)` recommendation value object storing `score_`, `rankScore_`, `userRating_`, and `reasons_`. |
| **Recommendation, Ratings, Outfits, Boards & Occasions** | |
| [backend/include/RecommendationEngine.h](backend/include/RecommendationEngine.h) / [backend/src/RecommendationEngine.cpp](backend/src/RecommendationEngine.cpp) | Deterministic pairing, anchor filtering, `isValidCombination` hard compatibility rules, color/subtype/shoe scoring, rating-based ordering. |
| [backend/include/OutfitRating.h](backend/include/OutfitRating.h) / [backend/src/OutfitRating.cpp](backend/src/OutfitRating.cpp) | Canonical sorted item-ID keys (`"1|5|9"`), 1–5 star persistence (`ratings.csv`), and bounded `priorityDeltaForRating`. |
| [backend/include/SavedOutfit.h](backend/include/SavedOutfit.h) / [backend/src/SavedOutfit.cpp](backend/src/SavedOutfit.cpp) | `OutfitManager` for saved custom outfits (`outfits.csv`), item/occasion reference integrity, JSON serialization. |
| [backend/include/OccasionManager.h](backend/include/OccasionManager.h) / [backend/src/OccasionManager.cpp](backend/src/OccasionManager.cpp) | Built-in and user-created occasion CRUD (`occasions.csv`). |
| [backend/include/InspirationBoard.h](backend/include/InspirationBoard.h) / [backend/src/InspirationBoard.cpp](backend/src/InspirationBoard.cpp) | `BoardManager` (`boards.json`) managing board images, notes, attached items/outfits, and `findSimilarItems`. |
| **Persistence, Media, Networking & AI** | |
| [backend/include/CSVRepository.h](backend/include/CSVRepository.h) / [backend/src/CSVRepository.cpp](backend/src/CSVRepository.cpp) | RFC 4180 CSV parser/serializer supporting 5/6/8-col legacy CSVs and 9-col current schema (`favorite`), transactional load, atomic temp-file writes. |
| [backend/include/JsonSerialization.h](backend/include/JsonSerialization.h) / [backend/src/JsonSerialization.cpp](backend/src/JsonSerialization.cpp) | Domain <-> JSON serialization via bundled `nlohmann/json.hpp`, URL construction (`/api/images/...`), field validation. |
| [backend/include/ImageStorage.h](backend/include/ImageStorage.h) / [backend/src/ImageStorage.cpp](backend/src/ImageStorage.cpp) | Multipart/base64/raw binary upload parser, 5 MB & magic-byte validation (`JPEG`/`PNG`/`WebP`), safe relative path checks, disk read/delete. |
| [backend/include/HttpClient.h](backend/include/HttpClient.h) / [backend/src/HttpClient.cpp](backend/src/HttpClient.cpp) | WinINet HTTPS client used server-side by `GeminiService` (and future `PinterestService`). |
| [backend/include/GeminiService.h](backend/include/GeminiService.h) / [backend/src/GeminiService.cpp](backend/src/GeminiService.cpp) | Gemini API attribute extraction and outfit suggestions with strict vocabulary/wardrobe/compatibility validation. |
| [backend/include/PinterestService.h](backend/include/PinterestService.h) / [backend/src/PinterestService.cpp](backend/src/PinterestService.cpp) | *Future scope:* Pinterest v5 OAuth 2.0 client & DPAPI token persistence scaffolding. |
| [backend/include/Server.h](backend/include/Server.h) / [backend/src/Server.cpp](backend/src/Server.cpp) | WinSock2 HTTP server (`127.0.0.1`), all `/api/*` REST route handlers, atomic create/update rollbacks, static asset + image serving. |
| **Data & Tests** | |
| [backend/data/wardrobe.csv](backend/data/wardrobe.csv) / [sample_wardrobe_seed.csv](backend/data/sample_wardrobe_seed.csv) | Active and starter 9-column wardrobe CSVs containing 9 photo-backed items; [wardrobe.csv.bak](backend/data/wardrobe.csv.bak) backs up the pre-cleanup CSV; [IMAGE_ATTRIBUTION.md](backend/data/IMAGE_ATTRIBUTION.md) documents photo licenses. |
| [backend/tests/](backend/tests/) | 5 C++ test files (`test_wardrobe.cpp`, `test_csv_repository.cpp`, `test_recommendation_engine.cpp`, `test_wardrobe_integration.cpp`, `test_json_serialization.cpp`) and 3 PowerShell API test scripts (`test_api.ps1`, `test_new_features.ps1`, `test_size_limits.ps1`). |

---

## Technical Concepts & Endpoints

- **Wardrobe CRUD & Persistence**:
  - `GET /api/clothes`, `POST /api/clothes` (JSON or multipart `item` + `frontImage` + optional `backImage`; front photo required on new item creation, validated against local storage or uploaded bytes), `PUT /api/clothes/{id}`, `POST` / `PUT /api/clothes/{id}/favorite`, `DELETE /api/clothes/{id}` (cascades reference cleanup across `outfits.csv`, `boards.json`, and `ratings.csv`).
  - `CSVRepository` loads transactionally into a temporary staging vector before mutating `WardrobeManager` and saves via `<path>.tmp` + atomic move/replace (`writeFileAtomic`). Reads legacy 5/6/8-column CSVs cleanly alongside the current 9-column header (`id,subtype,color,occasions,seasons,image_path,back_image_path,material,favorite`).
- **JSON Serialization**:
  - `JsonSerialization` translates between C++ domain objects (`Clothing`, `Outfit`, `RecommendationCriteria`) and REST JSON contracts, validating `type`/`subtype` consistency (`ClothingFactory::getTypeForSubtype`), tag lists, relative image paths, `material` length (`<= 60`), and `favorite` booleans.
- **Image Upload, Validation & Safe Serving**:
  - `ImageStorage` limits uploads to **5 MB** (`kMaxImageBytes = 5 * 1024 * 1024`), validates binary signatures (JPEG `FF D8 FF`, PNG `89 50 4E 47 ...`, WebP `RIFF...WEBP`), generates unique safe filenames (`clothes/item_<id>_<ms>_<seq>.<ext>`), and guards `GET /api/images/{category}/{filename}` via `isSafeRelativePath` (rejecting `..`, `\`, `:`, null bytes, hidden dotfiles, or non-image extensions) with `X-Content-Type-Options: nosniff`.
- **Recommendation Engine, Compatibility & Ratings**:
  - `RecommendationEngine::recommend` converts `anchorItemIds` into per-category constraints (`dynamic_cast<const Top*/Bottom*/Shoes*>`), filters by occasion and season (with `"All Season"` wildcard support), checks `RecommendationEngine::isValidCombination` (occasion match, season match, non-negative subtype delta, raw compatibility score `>= 40`), computes separate `rankScore = compatibilityScore + priorityDeltaForRating(userRating)`, and sorts deterministically by `rankScore DESC`, `score DESC`, and `(topId, bottomId, shoesId) ASC`.
  - `GET / PUT / DELETE /api/outfits/ratings` persists 1–5 star ratings (`ratings.csv`).
- **Custom Outfits, Occasions & Local Boards**:
  - `/api/outfits` (saved custom outfit CRUD), `/api/occasions` (custom occasion create/rename/delete propagated to saved outfits), `/api/boards` (mood board CRUD, `/images`, `/notes`, `/items`, `/outfits`), `/api/clothes/similar` & `/api/clothes/{id}/similar`.
- **Gemini AI Integration**:
  - Reads `GEMINI_API_KEY` (and optional `GEMINI_MODEL`, defaulting to `gemini-2.5-flash`) exclusively from process environment variables—never sent to the frontend or persisted to disk.
  - `GET /api/ai/status`, `POST /api/ai/extract-attributes` (suggests type/subtype/color/material/occasions/seasons from image/text), and `POST /api/ai/suggest-outfits` (attaches wardrobe item metadata + front/back photos when available and rejects hallucinated IDs, anchor violations, or incompatible combinations via `RecommendationEngine::isValidCombination`).
- **Pinterest Integration *(Future Scope)***:
  - Planned OAuth 2.0 board-inspired outfit generation (`/api/pinterest/*`, `POST /api/outfits/generate-inspired`). Currently relies on external Pinterest Developer credentials (`PINTEREST_CLIENT_ID`, `PINTEREST_CLIENT_SECRET`); when unset, the UI disables OAuth prompts cleanly without blocking local or Gemini workflows.

---

## Build, Seed, and Run Instructions

All commands below match [backend/CMakeLists.txt](backend/CMakeLists.txt), [backend/src/main.cpp](backend/src/main.cpp), and [scripts/seed_wardrobe.ps1](scripts/seed_wardrobe.ps1) and should be run from the repository root (`c:\Smart wardrobe`).

### Prerequisites
- C++17 compiler toolchain + CMake `>= 3.16` (configured locally with MinGW Makefiles on Windows)
- PowerShell (for `scripts/seed_wardrobe.ps1` and test scripts)

### 1. Seed Starter Photo-Backed Wardrobe (Idempotent)
```powershell
powershell -ExecutionPolicy Bypass -File "scripts\seed_wardrobe.ps1"
```

### 2. Configure, Build, and Run CTest
```powershell
cmake -S backend -B backend/build -G "MinGW Makefiles"
cmake --build backend/build
ctest --test-dir backend/build --output-on-failure
```
> If rebuilding while an instance of `smart_wardrobe_server.exe` is already running on Windows, stop it first (`Get-Process smart_wardrobe_server -ErrorAction SilentlyContinue | Stop-Process -Force`) so `ld.exe` can overwrite `backend\build\smart_wardrobe_server.exe`.

### 3. Run the Server
CLI signature from [backend/src/main.cpp](backend/src/main.cpp): `smart_wardrobe_server.exe [port] [data_file_path]` (defaults: port `18080`, data path `backend/data/wardrobe.csv`).

```powershell
.\backend\build\smart_wardrobe_server.exe 18080 backend\data\wardrobe.csv
```
Then open `http://localhost:18080/` in a web browser.

---

## Environment Variables

Configure environment variables in your shell before starting `smart_wardrobe_server.exe` (see [.env.example](.env.example); never commit real secrets):

| Variable | Required | Default | Purpose |
| --- | --- | --- | --- |
| `WARDROBE_DATA_FILE` | No | `backend/data/wardrobe.csv` | Overrides default CSV data path when no 2nd CLI arg is passed (`main.cpp`). |
| `GEMINI_API_KEY` | Optional (AI features) | *(unset)* | Enables `POST /api/ai/extract-attributes` and `POST /api/ai/suggest-outfits` (`GeminiService`). |
| `GEMINI_MODEL` | No | `gemini-2.5-flash` | Overrides the Gemini model name used by `GeminiService`. |
| `PINTEREST_CLIENT_ID` | Future scope | *(unset)* | Pinterest v5 OAuth App ID (`PinterestService`). |
| `PINTEREST_CLIENT_SECRET` | Future scope | *(unset)* | Pinterest v5 OAuth App Secret (`PinterestService`). |
| `PINTEREST_REDIRECT_URI` | Future scope | `http://localhost:18080/api/pinterest/callback` | Pinterest OAuth callback URL (`PinterestService`). |
| `PINTEREST_USE_SANDBOX` | Future scope | `0` | Set to `1` to target `api-sandbox.pinterest.com` (`PinterestService`). |

---

## Verification Status

Based on checks performed on the current local working tree:

- **Completed & Passing**:
  - **C++ Build (`backend/build_verify`, MinGW Makefiles)**: Clean configure and build of `smart_wardrobe_domain`, `smart_wardrobe_server.exe`, and all 5 C++ test executables (`exit code 0`, without stopping the already-running server instance).
  - **CTest Suite (`ctest --test-dir backend/build_verify --output-on-failure`)**: **5/5 passed** in `0.53 sec` (`WardrobeTests`, `CSVRepositoryTests`, `RecommendationEngineTests`, `WardrobeIntegrationTests`, `JsonSerializationTests`).
  - **Frontend JS Syntax (`node --check app.js`)**: Exited with `0`.
  - **Starter Seed Idempotency (`scripts\seed_wardrobe.ps1` run twice)**: Both runs printed `Seed complete: added=0 skipped=9 total=9`, and `backend/data/wardrobe.csv` SHA-256 hash remained identical across runs.
  - **Live Server API Checks (`http://127.0.0.1:18080`)**: Verified `GET /api/health` (`status=ok`, `itemCount=9`, `aiConfigured=False`), `GET /api/clothes` (9 items with existing local image files on disk and HTTP `200` on all 9 `/api/images/clothes/...` URLs), `/favicon.svg` & `/favicon.ico` HTTP `200`, and `POST /api/outfits/generate` both unanchored (`5` returned for `maxResults=5`) and anchored (`id=3 Red Shirt` returned `5` matching `topId=3`).
  - **Live Browser Verification (`http://127.0.0.1:18080/`, `1280x800`)**: Confirmed `0` console errors and `0` failed network requests across Rotating Archive, Wardrobe, Add Clothes, and Outfits:
    - **Rotating Archive**: `#archive-empty-cta` hidden when items exist, **8** garment photos rendered cleanly, selection changed on full page reload, and selection stayed unchanged across `Wardrobe -> Archive` tab switching; persistent piece favorites prioritized archive selection on reload.
    - **Wardrobe & Add Clothes**: All **9** garment cards/photos rendered without fallback swatches; `#i-material` height measured `40px`, matching `#i-type` (`40px`) and `#i-color` (`40px`).
    - **Outfits & Optional Anchors**: Unanchored generation displayed `#gen-anchor-status` (`"No anchors selected — generating from your whole eligible wardrobe."`) and produced **10** outfits; checking `Red Shirt` in `#gen-items-picker` updated `#gen-anchor-status` and showed `#gen-clear-anchors-btn`, producing **6** outfits all containing `Red Shirt`; clicking `#gen-clear-anchors-btn` reset cleanly.
    - *(Note: `img.complete`/`naturalWidth` DOM JS properties were not queried via `page.evaluate` due to sandbox restrictions; image rendering was verified via HTTP `200` responses, visible non-zero bounding boxes, zero fallback elements, and screenshot inspection.)*
- **Blocked / Future Scope**:
  - **Gemini AI runtime (`/api/ai/extract-attributes`, `/api/ai/suggest-outfits`)**: **Blocked** by missing `GEMINI_API_KEY` configuration in the active server environment (`/api/ai/status` returned `configured=False, model=gemini-2.5-flash`).
  - **Pinterest OAuth (`/api/pinterest/*`, `/api/outfits/generate-inspired`)**: Future scope; no Pinterest App credentials configured or connected.

---

## Suggested 4-Person Presentation / Contribution Split

> **Disclaimer:** This is a **suggested presentation/contribution split** organized cleanly around OOP concepts and technical subsystems in the local codebase—not verified git commit authorship.

| Member | Assigned OOP Concept | Assigned Technical Subsystem | Primary Files |
| --- | --- | --- | --- |
| **`[Member 1 Name]`** *(Required Assignment)* | **Inheritance** *(2-level `Clothing` -> `Top` / `Bottom` / `Shoes` -> 11 concrete garment classes, `protected` constructors, `final` `getType()`)* | **Frontend Architecture & UI** *(Rotating Archive rails, favorites-first reload sampling, Wardrobe grid/favorites, Add Clothing compact form, Outfits/Boards views, favicons)* | [Top.h](backend/include/Top.h), [Bottom.h](backend/include/Bottom.h), [Shoes.h](backend/include/Shoes.h), [index.html](index.html), [style.css](style.css), [app.js](app.js), [favicon.svg](favicon.svg) |
| **`[Member 2 Name]`** | **Encapsulation & Abstraction** *(Abstract `Clothing` base, private domain invariants, duplicate checks, repository/server abstraction)* | **Wardrobe CRUD, HTTP Server & CSV Persistence** *(WinSock2 routing, atomic `CSVRepository` 5/6/8/9-col persistence, custom occasions/outfits, idempotent seed)* | [Clothing.h](backend/include/Clothing.h), [WardrobeManager.h](backend/include/WardrobeManager.h), [CSVRepository.h](backend/include/CSVRepository.h), [Server.h](backend/include/Server.h), [main.cpp](backend/src/main.cpp), [seed_wardrobe.ps1](scripts/seed_wardrobe.ps1) |
| **`[Member 3 Name]`** | **Polymorphism & Factory Pattern** *(Virtual `getType()` & `~Clothing()`, `ClothingFactory`, `dynamic_cast` slot dispatch, function/operator overloading)* | **Recommendation Engine, Compatibility Rules & Ratings** *(Hard `isValidCombination` checks, anchor constraints, color/subtype scoring, `ratings.csv` rank priority)* | [ClothingFactory.h](backend/include/ClothingFactory.h), [Outfit.h](backend/include/Outfit.h), [RecommendationEngine.h](backend/include/RecommendationEngine.h), [OutfitRating.h](backend/include/OutfitRating.h) |
| **`[Member 4 Name]`** | **Composition, RAII Constructors/Destructors & Ownership Semantics** *(`unique_ptr` ownership, `Server` sub-manager composition, non-owning `Outfit` aggregation, ID-ref integrity, `liveCount_` tracking)* | **Image Storage/Validation, JSON Serialization, Boards & Gemini AI** *(5 MB & magic-byte validation, `/api/images/`, `nlohmann/json` contracts, `BoardManager`, `GeminiService`, `HttpClient`; future-scope Pinterest scaffolding)* | [ImageStorage.h](backend/include/ImageStorage.h), [JsonSerialization.h](backend/include/JsonSerialization.h), [InspirationBoard.h](backend/include/InspirationBoard.h), [GeminiService.h](backend/include/GeminiService.h), [HttpClient.h](backend/include/HttpClient.h), [PinterestService.h](backend/include/PinterestService.h) |
