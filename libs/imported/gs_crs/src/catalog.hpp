#pragma once
// =============================================================================
//  gs_crs/catalog.hpp — PROJ 9 CRS catalog with fast substring + exact EPSG
//  search (Task T-016, Spec Ch. 27 "Coordinate Systems").
//
//  Loads the EPSG catalog from the PROJ database (proj.db) via the PROJ C API
//  and classifies every CRS into one of the six "Predefined" categories of
//  Ch. 27 plus the local system and Favorites:
//
//      * Local       — built-in "Unreferenced local system"
//      * Geographic  — geographic 2D CRS (lat/lon)
//      * Polar       — Polar/Arctic/Antarctic/UPS projected systems
//      * Regional    — Regional/National projected systems
//      * StatePlane  — State Plane Coordinate System zones (NAD27/NAD83)
//      * UTM         — Universal Transverse Mercator zones
//      * World       — world-wide projected systems (Mercator, Equidistant...)
//      * Favorites   — user-selected list (persisted by the caller)
//
//  Search:
//    * search()     — case-insensitive multi-token substring search over name,
//                     "AUTH:code", area of use and projection method. All
//                     whitespace separated tokens must match (AND semantics).
//                     Results are ranked (exact > prefix > name > code > other).
//    * find_exact() — exact EPSG lookup accepting "EPSG:4326", "epsg::4326",
//                     "urn:ogc:def:crs:EPSG::4326", a bare numeric code, or an
//                     exact (case-insensitive) CRS name.
// =============================================================================

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gs::crs {

// --- Categories (Ch. 27 "Assign Coordinate System" tree) ---------------------
enum class CrsCategory : std::uint8_t {
    Local = 0,       // Unreferenced local system
    Geographic = 1,  // Geographic (lat/lon)
    Polar = 2,       // Projected: Polar/Arctic/Antarctic
    Regional = 3,    // Projected: Regional/National
    StatePlane = 4,  // Projected: State Plane
    Utm = 5,         // Projected: UTM
    World = 6,       // Projected: World
    Favorites = 7    // User favorites (pseudo-category for listing)
};

inline constexpr std::size_t kCrsCategoryCount = 7;  // real categories (excl. Favorites)

[[nodiscard]] constexpr bool is_crs_category(CrsCategory c) noexcept {
    return static_cast<std::uint8_t>(c) <= static_cast<std::uint8_t>(CrsCategory::Favorites);
}

// Canonical display names: "Local System", "Geographic (lat/lon)",
// "Polar/Arctic/Antarctic", "Regional/National", "State Plane", "UTM", "World",
// "Favorites".
[[nodiscard]] const char* crs_category_name(CrsCategory category) noexcept;

// Lenient parser for category names ("UTM", "state plane", "Local", ...).
[[nodiscard]] std::optional<CrsCategory> parse_crs_category(std::string_view name) noexcept;

enum class CrsKind : std::uint8_t {
    Local = 0,
    Geographic = 1,
    Projected = 2
};

// --- Catalog entry ------------------------------------------------------------
struct CrsInfo {
    std::string auth_name;        // "EPSG" (or "LOCAL" for the built-in local system)
    std::string code;             // "4326", "32633", ...
    std::string name;             // "WGS 84", "WGS 84 / UTM zone 33N", ...
    CrsKind kind{CrsKind::Projected};
    CrsCategory category{CrsCategory::Regional};
    std::string area_name;        // Area of use description (may be empty)
    std::string projection_method;// Projection method, empty for geographic/local
    bool deprecated{false};
    bool has_bbox{false};
    double west_lon{0.0}, south_lat{0.0}, east_lon{0.0}, north_lat{0.0};
    bool favorite{false};

    // "EPSG:4326" (or "LOCAL:LOCAL").
    [[nodiscard]] std::string id() const { return auth_name + ":" + code; }
    [[nodiscard]] bool is_epsg() const noexcept { return auth_name == "EPSG"; }
};

// --- Catalog ------------------------------------------------------------------
class CrsCatalog {
public:
    // Loads the EPSG catalog from the default PROJ database (honours
    // PROJ_DATA / PROJ_LIB and the PROJ compiled-in path, with a fallback to
    // the standard MSYS2 UCRT64 location). Throws std::runtime_error if no
    // database can be opened.
    CrsCatalog();
    // Loads from an explicit proj.db path (empty == default lookup).
    explicit CrsCatalog(std::string db_path);

    CrsCatalog(const CrsCatalog&) = delete;
    CrsCatalog& operator=(const CrsCatalog&) = delete;
    ~CrsCatalog() = default;

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] const std::string& database_path() const noexcept { return db_path_; }

    // All entries (Local first, then Geographic, Polar, Regional, StatePlane,
    // UTM, World — each group sorted by auth/code).
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] const std::vector<CrsInfo>& all() const noexcept { return entries_; }

    // Category listing. Favorites returns the user favorites in insertion order.
    [[nodiscard]] std::vector<const CrsInfo*> by_category(CrsCategory category) const;

    // Number of entries in a category (>= 0; Local is always 1).
    [[nodiscard]] std::size_t category_count(CrsCategory category) const;

    // Fast case-insensitive substring search. Every whitespace-separated token
    // of `query` must be contained in the entry's name, id, area or projection
    // method. An empty query returns the first `limit` (or all) entries of the
    // category filter in catalog order. `limit == 0` means unlimited.
    [[nodiscard]] std::vector<const CrsInfo*> search(
        std::string_view query, std::optional<CrsCategory> category = std::nullopt,
        std::size_t limit = 0) const;

    // Exact lookup: accepts "EPSG:4326", "epsg::4326",
    // "urn:ogc:def:crs:EPSG::4326", "4326", "LOCAL" or an exact
    // case-insensitive CRS name. Returns nullptr when nothing matches.
    [[nodiscard]] const CrsInfo* find_exact(std::string_view query) const;

    // Exact EPSG code lookup.
    [[nodiscard]] const CrsInfo* find_epsg(int code) const;

    // Exact (case-insensitive) name lookup.
    [[nodiscard]] const CrsInfo* find_by_name(std::string_view name) const;

    // --- Favorites ------------------------------------------------------------
    // Adds by any key accepted by find_exact(). Returns false if unknown.
    bool add_favorite(std::string_view query);
    // Removes by any key accepted by find_exact(). Returns true if it was a favorite.
    bool remove_favorite(std::string_view query);
    [[nodiscard]] bool is_favorite(std::string_view query) const;
    void clear_favorites();
    [[nodiscard]] std::vector<const CrsInfo*> favorites() const;
    // Favorited ids in insertion order ("EPSG:4326", ...), for persistence.
    [[nodiscard]] std::vector<std::string> favorite_ids() const;
    // Replaces the favorite list from persisted ids. Unknown ids are ignored.
    void set_favorite_ids(std::span<const std::string> ids);

    // --- WKT ------------------------------------------------------------------
    // Canonical WKT2:2019 (pretty or compact) for an entry, obtained from PROJ.
    // Empty string on failure.
    [[nodiscard]] std::string wkt(const CrsInfo& info, bool pretty = false) const;

private:
    void load_from_database(const std::string& explicit_path);
    [[nodiscard]] const CrsInfo* resolve_locked(std::string_view query) const;

    std::vector<CrsInfo> entries_;
    std::vector<std::string> haystacks_;            // lower-cased search haystack per entry
    std::unordered_map<std::string, std::size_t> code_index_;  // "EPSG:4326" -> index
    std::unordered_map<std::string, std::size_t> name_index_;  // lower-case name -> index
    // Per-category index lists (entry indices) for fast filtering.
    std::vector<std::size_t> cat_indices_[kCrsCategoryCount];

    mutable std::mutex fav_mutex_;
    std::vector<std::size_t> favorite_order_;  // entry indices, insertion order

    std::string db_path_;
    std::string resolved_db_path_;
    bool loaded_{false};
};

// Process-wide lazily-initialised catalog (thread-safe since C++11).
[[nodiscard]] CrsCatalog& default_crs_catalog();

}  // namespace gs::crs
