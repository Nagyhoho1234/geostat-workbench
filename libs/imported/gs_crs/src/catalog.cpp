// =============================================================================
//  gs_crs/catalog.cpp — PROJ 9 CRS catalog implementation (Task T-016).
//
//  Uses the PROJ C API (proj_get_crs_info_list_from_database) to enumerate
//  the EPSG geographic 2D and projected CRS and classifies them into the
//  Ch. 27 categories: Local, Geographic, Polar, Regional, StatePlane, UTM,
//  World, plus a user-managed Favorites list.
// =============================================================================

#include "catalog.hpp"
#include "proj_env.hpp"

#include <gs/core/types.hpp>

#include <proj.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef ERROR
#undef ERROR
#endif
#elif defined(__linux__)
#include <unistd.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace gs::crs {

namespace {

std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') {
            c = static_cast<char>(uc - 'A' + 'a');
        }
    }
    return out;
}

bool icontains(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > hay.size()) return false;
    const std::string h = to_lower(hay);
    const std::string n = to_lower(needle);
    return h.find(n) != std::string::npos;
}

bool starts_with_any(std::string_view s, std::initializer_list<std::string_view> prefixes) {
    for (const std::string_view p : prefixes) {
        if (s.size() >= p.size() && s.substr(0, p.size()) == p) return true;
    }
    return false;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) s.remove_suffix(1);
    return s;
}

// Split on ASCII whitespace, lower-cased tokens.
std::vector<std::string> tokenize(std::string_view query) {
    std::vector<std::string> tokens;
    const std::string lower = to_lower(query);
    std::size_t i = 0;
    while (i < lower.size()) {
        while (i < lower.size() && std::isspace(static_cast<unsigned char>(lower[i])) != 0) ++i;
        const std::size_t start = i;
        while (i < lower.size() && std::isspace(static_cast<unsigned char>(lower[i])) == 0) ++i;
        if (i > start) tokens.push_back(lower.substr(start, i - start));
    }
    return tokens;
}

bool is_state_plane(std::string_view name, std::string_view area, std::string_view method) {
    if (icontains(name, "state plane") || icontains(name, "stateplane")) return true;
    if (area.rfind("United States", 0) != 0) return false;
    if (name.find(" / ") == std::string::npos) return false;
    if (icontains(name, "UTM") || icontains(name, "World") || icontains(name, "State Mapping") ||
        icontains(name, "Centric") || icontains(name, "Oblique Mercator")) {
        return false;
    }
    const bool datum_ok =
        starts_with_any(name, {"NAD83", "NAD27", "NAD83(", "NAD27("}) ||
        starts_with_any(name, {"NAD83(HARN)", "NAD83(NSRS2007)", "NAD83(2011)", "NAD83(PA11)"});
    // Only the SPCS projection methods.
    const bool method_ok = method == "Transverse Mercator" ||
                           method.rfind("Lambert Conic Conformal", 0) == 0;
    return datum_ok && method_ok;
}

CrsCategory classify_projected(std::string_view name, std::string_view area,
                               std::string_view method, bool bbox_valid, double west,
                               double east) {
    if (icontains(name, "UTM zone")) return CrsCategory::Utm;
    if (icontains(name, "polar") || icontains(name, "arctic") || icontains(name, "antarctic") ||
        icontains(name, "ups ")) {
        return CrsCategory::Polar;
    }
    if (is_state_plane(name, area, method)) return CrsCategory::StatePlane;
    if (bbox_valid && east - west >= 300.0) return CrsCategory::World;
    if (icontains(name, "World Mercator") || icontains(name, "Pseudo-Mercator") ||
        icontains(name, "World ")) {
        return CrsCategory::World;
    }
    return CrsCategory::Regional;
}

std::string safe_str(const char* p) {
    return p != nullptr ? std::string(p) : std::string();
}

bool db_file_exists(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::path(path), ec);
}

// Candidate proj.db locations when PROJ's own default lookup fails: the shared
// gs_crs resolver (PROJ_DATA / PROJ_LIB, <exe>/../share/proj, build-time dir),
// then common Unix install prefixes.
std::vector<std::string> fallback_db_paths() {
    std::vector<std::string> paths;
    if (const auto dir = resolve_proj_data_dir()) {
        paths.push_back((*dir / "proj.db").string());
    }
#ifndef _WIN32
    paths.emplace_back("/usr/share/proj/proj.db");
    paths.emplace_back("/usr/local/share/proj/proj.db");
#endif
    return paths;
}

}  // namespace

// --- Category metadata --------------------------------------------------------

const char* crs_category_name(CrsCategory category) noexcept {
    switch (category) {
        case CrsCategory::Local:      return "Local System";
        case CrsCategory::Geographic: return "Geographic (lat/lon)";
        case CrsCategory::Polar:      return "Polar/Arctic/Antarctic";
        case CrsCategory::Regional:   return "Regional/National";
        case CrsCategory::StatePlane: return "State Plane";
        case CrsCategory::Utm:        return "UTM";
        case CrsCategory::World:      return "World";
        case CrsCategory::Favorites:  return "Favorites";
    }
    return "Unknown";
}

std::optional<CrsCategory> parse_crs_category(std::string_view name) noexcept {
    try {
        std::string key;
        key.reserve(name.size());
        for (const char ch : name) {
            const unsigned char uc = static_cast<unsigned char>(ch);
            if (std::isalnum(uc) != 0) key.push_back(static_cast<char>(std::tolower(uc)));
        }
        if (key.empty()) return std::nullopt;
        if (key == "local" || key == "localsystem" || key == "unreferenced" ||
            key == "unreferencedlocalsystem") {
            return CrsCategory::Local;
        }
        if (key == "geographic" || key == "geographiclatlon" || key == "geographicll" ||
            key == "latlon" || key == "geo") {
            return CrsCategory::Geographic;
        }
        if (key == "polar" || key == "polararcticantarctic" || key == "arctic" ||
            key == "antarctic" || key == "polararctic") {
            return CrsCategory::Polar;
        }
        if (key == "regional" || key == "regionalnational" || key == "regionalandnational" ||
            key == "national") {
            return CrsCategory::Regional;
        }
        if (key == "stateplane" || key == "spcs" || key == "stateplanecoordinatesystem") {
            return CrsCategory::StatePlane;
        }
        if (key == "utm" || key == "universaltransversemercator") return CrsCategory::Utm;
        if (key == "world" || key == "worldwide") return CrsCategory::World;
        if (key == "favorites" || key == "favourite" || key == "favourites") {
            return CrsCategory::Favorites;
        }
    } catch (...) {
        return std::nullopt;
    }
    return std::nullopt;
}

// --- Construction -------------------------------------------------------------

CrsCatalog::CrsCatalog() { load_from_database({}); }

CrsCatalog::CrsCatalog(std::string db_path) { load_from_database(db_path); }

void CrsCatalog::load_from_database(const std::string& explicit_path) {
    db_path_ = explicit_path;

    PJ_CONTEXT* ctx = proj_context_create();
    if (ctx == nullptr) {
        throw std::runtime_error("CrsCatalog: failed to create PROJ context");
    }

    // Select the database: explicit path, else PROJ defaults, else fallback.
    bool db_ready = false;
    if (!explicit_path.empty()) {
        if (!db_file_exists(explicit_path)) {
            proj_context_destroy(ctx);
            throw std::runtime_error("CrsCatalog: PROJ database not found at '" + explicit_path + "'");
        }
        if (proj_context_set_database_path(ctx, explicit_path.c_str(), nullptr, nullptr) == 0) {
            proj_context_destroy(ctx);
            throw std::runtime_error("CrsCatalog: PROJ could not open database '" + explicit_path + "'");
        }
        db_ready = true;
        resolved_db_path_ = explicit_path;
    }

    const PJ_TYPE types[2] = {PJ_TYPE_GEOGRAPHIC_2D_CRS, PJ_TYPE_PROJECTED_CRS};
    PROJ_CRS_LIST_PARAMETERS* params = proj_get_crs_list_parameters_create();
    if (params == nullptr) {
        proj_context_destroy(ctx);
        throw std::runtime_error("CrsCatalog: failed to allocate PROJ CRS list parameters");
    }
    params->types = types;
    params->typesCount = 2;
    params->allow_deprecated = 0;

    PROJ_CRS_INFO** list = nullptr;
    if (!db_ready) {
        list = proj_get_crs_info_list_from_database(ctx, "EPSG", params, nullptr);
        if (list != nullptr) {
            db_ready = true;
        } else {
            // PROJ did not find its default proj.db: try known install locations.
            for (const std::string& candidate : fallback_db_paths()) {
                if (!db_file_exists(candidate)) continue;
                if (proj_context_set_database_path(ctx, candidate.c_str(), nullptr, nullptr) == 0) {
                    continue;
                }
                list = proj_get_crs_info_list_from_database(ctx, "EPSG", params, nullptr);
                if (list != nullptr) {
                    resolved_db_path_ = candidate;
                    break;
                }
            }
        }
    } else {
        list = proj_get_crs_info_list_from_database(ctx, "EPSG", params, nullptr);
    }

    proj_get_crs_list_parameters_destroy(params);

    if (list == nullptr) {
        proj_context_destroy(ctx);
        throw std::runtime_error(
            "CrsCatalog: unable to read EPSG CRS list from the PROJ database (proj.db). " +
            proj_data_missing_message());
    }

    // Bucket entries per category so the flat list is grouped in tree order.
    std::array<std::vector<CrsInfo>, kCrsCategoryCount> buckets;

    // Built-in local system (Ch. 27: Local System -> Unreferenced local system).
    {
        CrsInfo local;
        local.auth_name = "LOCAL";
        local.code = "LOCAL";
        local.name = "Unreferenced local system";
        local.kind = CrsKind::Local;
        local.category = CrsCategory::Local;
        local.area_name = "Local / unreferenced X,Y coordinates";
        buckets[static_cast<std::size_t>(CrsCategory::Local)].push_back(std::move(local));
    }

    std::unordered_set<std::string> seen_ids;
    for (std::size_t i = 0; list[i] != nullptr; ++i) {
        const PROJ_CRS_INFO* raw = list[i];
        if (raw->deprecated != 0) continue;
        CrsInfo info;
        info.auth_name = safe_str(raw->auth_name);
        info.code = safe_str(raw->code);
        info.name = safe_str(raw->name);
        if (info.auth_name.empty() || info.code.empty() || info.name.empty()) continue;
        if (!seen_ids.insert(info.id()).second) continue;
        info.area_name = safe_str(raw->area_name);
        info.projection_method = safe_str(raw->projection_method_name);
        info.deprecated = false;
        info.has_bbox = raw->bbox_valid != 0;
        if (info.has_bbox) {
            info.west_lon = raw->west_lon_degree;
            info.south_lat = raw->south_lat_degree;
            info.east_lon = raw->east_lon_degree;
            info.north_lat = raw->north_lat_degree;
        }

        if (raw->type == PJ_TYPE_GEOGRAPHIC_2D_CRS) {
            info.kind = CrsKind::Geographic;
            info.category = CrsCategory::Geographic;
        } else {
            info.kind = CrsKind::Projected;
            info.category = classify_projected(info.name, info.area_name, info.projection_method,
                                               info.has_bbox, info.west_lon, info.east_lon);
        }
        buckets[static_cast<std::size_t>(info.category)].push_back(std::move(info));
    }

    proj_crs_info_list_destroy(list);

    // Flatten in category tree order; within a category keep deterministic order
    // (code ascending, numeric when possible, then name).
    entries_.clear();
    for (std::size_t c = 0; c < kCrsCategoryCount; ++c) {
        auto& bucket = buckets[c];
        std::sort(bucket.begin(), bucket.end(), [](const CrsInfo& a, const CrsInfo& b) {
            if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
            const bool an = a.code.size() > 0 && std::isdigit(static_cast<unsigned char>(a.code[0])) != 0;
            const bool bn = b.code.size() > 0 && std::isdigit(static_cast<unsigned char>(b.code[0])) != 0;
            if (an && bn && a.code.size() != b.code.size()) return a.code.size() < b.code.size();
            if (a.code != b.code) return a.code < b.code;
            return a.name < b.name;
        });
        for (CrsInfo& info : bucket) {
            const std::size_t idx = entries_.size();
            cat_indices_[c].push_back(idx);
            code_index_.emplace(info.id(), idx);
            if (info.kind == CrsKind::Local) {
                code_index_.emplace("LOCAL", idx);
                name_index_.emplace("local", idx);
            }
            const std::string lower_name = to_lower(info.name);
            name_index_.emplace(lower_name, idx);
            if (lower_name.rfind("wgs 84 / ", 0) == 0) {
                name_index_.emplace(lower_name.substr(9), idx);
            }
            std::string hay = to_lower(info.name);
            hay += '\n';
            hay += to_lower(info.id());
            hay += '\n';
            hay += to_lower(info.area_name);
            hay += '\n';
            hay += to_lower(info.projection_method);
            haystacks_.push_back(std::move(hay));
            entries_.push_back(std::move(info));
        }
        bucket.clear();
    }

    // Resolve the database path for reporting (best effort).
    if (resolved_db_path_.empty()) {
        resolved_db_path_ = explicit_path;
    }

    loaded_ = !entries_.empty();
    proj_context_destroy(ctx);

    if (!loaded_) {
        throw std::runtime_error("CrsCatalog: PROJ database returned no CRS entries");
    }
}

// --- Listing ----------------------------------------------------------------

std::vector<const CrsInfo*> CrsCatalog::by_category(CrsCategory category) const {
    if (category == CrsCategory::Favorites) return favorites();
    if (static_cast<std::size_t>(category) >= kCrsCategoryCount) return {};
    std::vector<const CrsInfo*> out;
    const auto& idxs = cat_indices_[static_cast<std::size_t>(category)];
    out.reserve(idxs.size());
    for (const std::size_t i : idxs) out.push_back(&entries_[i]);
    return out;
}

std::size_t CrsCatalog::category_count(CrsCategory category) const {
    if (category == CrsCategory::Favorites) {
        std::lock_guard<std::mutex> lock(fav_mutex_);
        return favorite_order_.size();
    }
    if (static_cast<std::size_t>(category) >= kCrsCategoryCount) return 0;
    return cat_indices_[static_cast<std::size_t>(category)].size();
}

// --- Search -------------------------------------------------------------------

std::vector<const CrsInfo*> CrsCatalog::search(std::string_view query,
                                               std::optional<CrsCategory> category,
                                               std::size_t limit) const {
    const std::vector<std::string> tokens = tokenize(query);
    const std::string trimmed_lower = to_lower(trim(query));

    std::vector<std::size_t> candidates;
    if (category.has_value() && *category != CrsCategory::Favorites &&
        static_cast<std::size_t>(*category) < kCrsCategoryCount) {
        candidates = cat_indices_[static_cast<std::size_t>(*category)];
    } else if (category.has_value() && *category == CrsCategory::Favorites) {
        std::lock_guard<std::mutex> lock(fav_mutex_);
        candidates = favorite_order_;
    } else {
        candidates.resize(entries_.size());
        for (std::size_t i = 0; i < entries_.size(); ++i) candidates[i] = i;
    }

    if (tokens.empty()) {
        std::vector<const CrsInfo*> out;
        for (const std::size_t i : candidates) {
            if (limit != 0 && out.size() >= limit) break;
            out.push_back(&entries_[i]);
        }
        return out;
    }

    struct Hit {
        std::size_t idx;
        int score;
    };
    std::vector<Hit> hits;
    for (const std::size_t i : candidates) {
        const std::string& hay = haystacks_[i];
        bool all = true;
        for (const std::string& t : tokens) {
            if (hay.find(t) == std::string::npos) {
                all = false;
                break;
            }
        }
        if (!all) continue;

        const CrsInfo& e = entries_[i];
        const std::string name_l = to_lower(e.name);
        int score = 4;
        if (name_l == trimmed_lower) {
            score = 0;
        } else if (name_l.rfind(trimmed_lower, 0) == 0) {
            score = 1;
        } else if (name_l.find(trimmed_lower) != std::string::npos) {
            score = 2;
        } else if (to_lower(e.id()).find(trimmed_lower) != std::string::npos ||
                   e.code == trimmed_lower) {
            score = 3;
        }
        hits.push_back(Hit{i, score});
    }

    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.score != b.score) return a.score < b.score;
        return a.idx < b.idx;
    });

    std::vector<const CrsInfo*> out;
    out.reserve(limit != 0 ? std::min(limit, hits.size()) : hits.size());
    for (const Hit& h : hits) {
        if (limit != 0 && out.size() >= limit) break;
        out.push_back(&entries_[h.idx]);
    }
    return out;
}

// --- Exact lookup -------------------------------------------------------------

const CrsInfo* CrsCatalog::resolve_locked(std::string_view query) const {
    const std::string_view q = trim(query);
    if (q.empty()) return nullptr;

    // Strip URN prefix: urn:ogc:def:crs:EPSG::4326
    std::string_view s = q;
    const std::string lower_q = to_lower(s);
    const std::string urn_prefix = "urn:ogc:def:crs:";
    if (lower_q.rfind(urn_prefix, 0) == 0) {
        s.remove_prefix(urn_prefix.size());
    }
    // Current form: URI  http://www.opengis.net/def/crs/EPSG/0/4326
    const std::string uri_prefix = "http://www.opengis.net/def/crs/";
    if (to_lower(s).rfind(uri_prefix, 0) == 0) {
        const std::string_view rest = s.substr(uri_prefix.size());
        // "EPSG/0/4326" -> "EPSG:4326"
        std::vector<std::string> parts;
        std::size_t pos = 0;
        while (pos <= rest.size()) {
            const std::size_t slash = rest.find('/', pos);
            const std::size_t end = slash == std::string_view::npos ? rest.size() : slash;
            parts.emplace_back(rest.substr(pos, end - pos));
            if (slash == std::string_view::npos) break;
            pos = slash + 1;
        }
        if (parts.size() >= 3 && !parts[0].empty() && !parts.back().empty()) {
            const std::string key = parts[0] + ":" + parts.back();
            auto it = code_index_.find(key);
            if (it != code_index_.end()) return &entries_[it->second];
        }
        s = q;
    }

    // Bare numeric code -> EPSG.
    bool all_digits = !s.empty();
    for (const char ch : s) {
        if (std::isdigit(static_cast<unsigned char>(ch)) == 0) {
            all_digits = false;
            break;
        }
    }
    if (all_digits) {
        auto it = code_index_.find("EPSG:" + std::string(s));
        if (it != code_index_.end()) return &entries_[it->second];
    }

    // "AUTH:CODE" or "AUTH::CODE".
    const std::size_t colon = s.find(':');
    if (colon != std::string_view::npos) {
        std::string auth(s.substr(0, colon));
        for (char& ch : auth) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        std::string_view code = s.substr(colon + 1);
        while (!code.empty() && code.front() == ':') code.remove_prefix(1);
        if (!auth.empty() && !code.empty()) {
            const std::string key = auth + ":" + std::string(code);
            auto it = code_index_.find(key);
            if (it != code_index_.end()) return &entries_[it->second];
        }
    }

    // Exact case-insensitive name match.
    auto nit = name_index_.find(to_lower(s));
    if (nit != name_index_.end()) return &entries_[nit->second];

    return nullptr;
}

const CrsInfo* CrsCatalog::find_exact(std::string_view query) const {
    return resolve_locked(query);
}

const CrsInfo* CrsCatalog::find_epsg(int code) const {
    if (code < 0) return nullptr;
    auto it = code_index_.find("EPSG:" + std::to_string(code));
    if (it == code_index_.end()) return nullptr;
    return &entries_[it->second];
}

const CrsInfo* CrsCatalog::find_by_name(std::string_view name) const {
    auto it = name_index_.find(to_lower(trim(name)));
    if (it == name_index_.end()) return nullptr;
    return &entries_[it->second];
}

// --- Favorites ----------------------------------------------------------------

bool CrsCatalog::add_favorite(std::string_view query) {
    const CrsInfo* info = resolve_locked(query);
    if (info == nullptr) return false;
    const std::size_t idx = static_cast<std::size_t>(info - entries_.data());
    std::lock_guard<std::mutex> lock(fav_mutex_);
    if (std::find(favorite_order_.begin(), favorite_order_.end(), idx) != favorite_order_.end()) {
        return true;  // already a favorite
    }
    favorite_order_.push_back(idx);
    entries_[idx].favorite = true;
    return true;
}

bool CrsCatalog::remove_favorite(std::string_view query) {
    const CrsInfo* info = resolve_locked(query);
    if (info == nullptr) return false;
    const std::size_t idx = static_cast<std::size_t>(info - entries_.data());
    std::lock_guard<std::mutex> lock(fav_mutex_);
    const auto it = std::find(favorite_order_.begin(), favorite_order_.end(), idx);
    if (it == favorite_order_.end()) return false;
    favorite_order_.erase(it);
    entries_[idx].favorite = false;
    return true;
}

bool CrsCatalog::is_favorite(std::string_view query) const {
    const CrsInfo* info = resolve_locked(query);
    if (info == nullptr) return false;
    const std::size_t idx = static_cast<std::size_t>(info - entries_.data());
    std::lock_guard<std::mutex> lock(fav_mutex_);
    return std::find(favorite_order_.begin(), favorite_order_.end(), idx) != favorite_order_.end();
}

void CrsCatalog::clear_favorites() {
    std::lock_guard<std::mutex> lock(fav_mutex_);
    for (const std::size_t idx : favorite_order_) entries_[idx].favorite = false;
    favorite_order_.clear();
}

std::vector<const CrsInfo*> CrsCatalog::favorites() const {
    std::lock_guard<std::mutex> lock(fav_mutex_);
    std::vector<const CrsInfo*> out;
    out.reserve(favorite_order_.size());
    for (const std::size_t idx : favorite_order_) out.push_back(&entries_[idx]);
    return out;
}

std::vector<std::string> CrsCatalog::favorite_ids() const {
    std::lock_guard<std::mutex> lock(fav_mutex_);
    std::vector<std::string> out;
    out.reserve(favorite_order_.size());
    for (const std::size_t idx : favorite_order_) out.push_back(entries_[idx].id());
    return out;
}

void CrsCatalog::set_favorite_ids(std::span<const std::string> ids) {
    std::vector<std::size_t> resolved;
    resolved.reserve(ids.size());
    for (const std::string& id : ids) {
        const CrsInfo* info = resolve_locked(id);
        if (info == nullptr) continue;
        const std::size_t idx = static_cast<std::size_t>(info - entries_.data());
        if (std::find(resolved.begin(), resolved.end(), idx) == resolved.end()) {
            resolved.push_back(idx);
        }
    }
    std::lock_guard<std::mutex> lock(fav_mutex_);
    for (const std::size_t idx : favorite_order_) entries_[idx].favorite = false;
    favorite_order_ = std::move(resolved);
    for (const std::size_t idx : favorite_order_) entries_[idx].favorite = true;
}

// --- WKT ---------------------------------------------------------------------

std::string CrsCatalog::wkt(const CrsInfo& info, bool pretty) const {
    if (info.kind == CrsKind::Local || !info.is_epsg()) return {};

    PJ_CONTEXT* ctx = proj_context_create();
    if (ctx == nullptr) return {};
    if (!resolved_db_path_.empty()) {
        proj_context_set_database_path(ctx, resolved_db_path_.c_str(), nullptr, nullptr);
    } else if (!db_path_.empty()) {
        proj_context_set_database_path(ctx, db_path_.c_str(), nullptr, nullptr);
    }

    PJ* obj = proj_create_from_database(ctx, info.auth_name.c_str(), info.code.c_str(),
                                        PJ_CATEGORY_CRS, 0, nullptr);
    if (obj == nullptr) {
        proj_context_destroy(ctx);
        return {};
    }
    const char* opts[] = {pretty ? "MULTILINE=YES" : "MULTILINE=NO", nullptr};
    const char* text = proj_as_wkt(ctx, obj, PJ_WKT2_2019, opts);
    std::string out = safe_str(text);
    proj_destroy(obj);
    proj_context_destroy(ctx);
    return out;
}

// --- Process-wide catalog -------------------------------------------------------

CrsCatalog& default_crs_catalog() {
    static CrsCatalog instance;
    return instance;
}

}  // namespace gs::crs
