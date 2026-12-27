// =============================================================================
//  gs_crs/proj_env.cpp — proj.db discovery + authority axis-order queries.
//
//  Thread-safety: every PROJ call here runs on a PJ_CONTEXT created and
//  destroyed by the calling thread (the gs_crs convention: one context per
//  owner/thread, never shared). The only shared state is the cached data
//  directory (std::call_once) and the axis-order cache (mutex-guarded map).
// =============================================================================

#include "proj_env.hpp"

#include <proj.h>

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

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
#include "gs/core/charconv.hpp"

namespace gs::crs {

namespace {

[[nodiscard]] std::filesystem::path executable_dir() {
#ifdef _WIN32
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size()) {
            buf.resize(len);
            return std::filesystem::path(buf).parent_path();
        }
        if (buf.size() >= 32768) return {};
        buf.resize(buf.size() * 2);
    }
#elif defined(__linux__)
    std::string buf(4096, '\0');
    const ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (len <= 0) return {};
    buf.resize(static_cast<std::size_t>(len));
    return std::filesystem::path(buf).parent_path();
#elif defined(__APPLE__)
    uint32_t size = 0;
    (void)::_NSGetExecutablePath(nullptr, &size);
    if (size == 0) return {};
    std::string buf(size, '\0');
    if (::_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    return std::filesystem::path(buf.c_str()).parent_path();
#else
    return {};
#endif
}

// UTF-8 rendering of a path that never throws on characters outside the
// active code page (std::filesystem::path::string() does on Windows).
[[nodiscard]] std::string path_utf8(const std::filesystem::path& p) {
    try {
        const std::u8string u8 = p.u8string();
        return std::string(u8.begin(), u8.end());
    } catch (...) {
        return {};
    }
}

// Entries of a path-list environment variable (PROJ_DATA / PROJ_LIB).  On
// Windows the variable is read as UTF-16 (_wgetenv): the narrow getenv()
// returns the value in the ANSI code page, which mangles or drops characters
// that it cannot represent (e.g. a non-Latin user-profile directory).
[[nodiscard]] std::vector<std::filesystem::path> env_path_list(const char* name) {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    std::wstring wname;
    for (const char* p = name; p && *p; ++p) wname.push_back(static_cast<wchar_t>(*p));
    const wchar_t* value = ::_wgetenv(wname.c_str());
    if (!value || value[0] == L'\0') return out;
    std::wstring cur;
    const auto flush = [&] {
        if (!cur.empty()) {
            try {
                out.emplace_back(cur);
            } catch (...) {
                // Unusable entry: skip it, keep the remaining candidates.
            }
        }
        cur.clear();
    };
    for (const wchar_t* p = value; *p; ++p) {
        if (*p == L';') flush();
        else cur.push_back(*p);
    }
    flush();
#else
    const char* value = std::getenv(name);
    if (!value || value[0] == '\0') return out;
    std::string cur;
    const auto flush = [&] {
        if (!cur.empty()) {
            try {
                out.emplace_back(cur);
            } catch (...) {
            }
        }
        cur.clear();
    };
    for (const char* p = value; *p; ++p) {
        if (*p == ':') flush();
        else cur.push_back(*p);
    }
    flush();
#endif
    return out;
}

[[nodiscard]] bool is_ascii(const std::string& s) noexcept {
    for (const char c : s) {
        if (static_cast<unsigned char>(c) >= 0x80) return false;
    }
    return true;
}

struct DataDirState {
    std::optional<std::filesystem::path> dir;
    bool from_env{false};              // found via PROJ_DATA / PROJ_LIB (PROJ reads it itself)
    // Windows only: UTF-8 entries of the winning environment variable when one
    // of them is not pure ASCII.  PROJ reads the variable through the narrow
    // (ANSI) getenv(), so such a list must be handed to it explicitly.
    std::vector<std::string> env_search_paths;
    std::vector<std::string> searched;  // for diagnostics (UTF-8)
};

const DataDirState& data_dir_state() {
    static DataDirState state;
    static std::once_flag once;
    std::call_once(once, [] {
        const auto has_db = [&](const std::filesystem::path& d) {
            std::error_code ec;
            return !d.empty() && std::filesystem::is_regular_file(d / "proj.db", ec);
        };
        // Never throws: a candidate that cannot be formed / inspected (invalid
        // characters, conversion failure, allocation failure) is skipped.
        const auto try_dir = [&](const auto& make_dir, bool env) noexcept {
            try {
                const std::filesystem::path d = make_dir();
                if (d.empty()) return false;
                state.searched.push_back(path_utf8(d));
                if (!has_db(d)) return false;
                state.dir = d;
                state.from_env = env;
                return true;
            } catch (...) {
                return false;
            }
        };

        for (const char* var : {"PROJ_DATA", "PROJ_LIB"}) {
            std::vector<std::filesystem::path> entries;
            try {
                entries = env_path_list(var);
            } catch (...) {
                entries.clear();
            }
            for (const std::filesystem::path& entry : entries) {
                if (!try_dir([&] { return entry; }, true)) continue;
#ifdef _WIN32
                try {
                    std::vector<std::string> utf8;
                    bool non_ascii = false;
                    for (const auto& e : entries) {
                        utf8.push_back(path_utf8(e));
                        non_ascii = non_ascii || !is_ascii(utf8.back());
                    }
                    if (non_ascii) state.env_search_paths = std::move(utf8);
                } catch (...) {
                    state.env_search_paths.clear();
                }
#endif
                return;
            }
        }
        std::filesystem::path exe;
        try {
            exe = executable_dir();
        } catch (...) {
            exe.clear();
        }
        if (!exe.empty()) {
            // Installed / staged layout (packaging/windows/stage_runtime.ps1):
            //   <root>/bin/<app>.exe  +  <root>/share/proj/proj.db
            if (try_dir([&] { return (exe / ".." / "share" / "proj").lexically_normal(); }, false))
                return;
            if (try_dir([&] { return exe / "share" / "proj"; }, false)) return;
            if (try_dir([&] { return exe / "proj"; }, false)) return;
        }
#ifdef GS_PROJ_BUILD_DATA_DIR
        // Developer builds: PROJ data directory of the toolchain used at configure time.
        if (try_dir([] { return std::filesystem::path(GS_PROJ_BUILD_DATA_DIR); }, false)) return;
#endif
    });
    return state;
}

// --- Axis order --------------------------------------------------------------

[[nodiscard]] std::string trim_copy(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

[[nodiscard]] std::string upper_copy(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] bool is_crs84(const std::string& up) {
    return up.find("CRS:84") != std::string::npos || up.find("CRS84") != std::string::npos ||
           up.find("CRS/OGC/1.3/CRS84") != std::string::npos;
}

[[nodiscard]] std::string lower_copy(const char* s) {
    std::string out = s ? s : "";
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// RAII helpers for PJ objects on a thread-local context.
struct PjGuard {
    PJ* p{nullptr};
    explicit PjGuard(PJ* x) noexcept : p(x) {}
    ~PjGuard() { if (p) proj_destroy(p); }
    PjGuard(const PjGuard&) = delete;
    PjGuard& operator=(const PjGuard&) = delete;
};
struct CtxGuard {
    PJ_CONTEXT* c{nullptr};
    CtxGuard() noexcept : c(proj_context_create()) {}
    ~CtxGuard() { if (c) proj_context_destroy(c); }
    CtxGuard(const CtxGuard&) = delete;
    CtxGuard& operator=(const CtxGuard&) = delete;
};

// What PROJ knows about a CRS definition (one proj.db lookup serves both the
// axis-order and the geographic/projected queries).
struct CrsInfo {
    AxisOrder order{AxisOrder::Unknown};
    signed char geographic{-1};  // 1 = ellipsoidal (lat/lon) CS, 0 = not, -1 = unresolved
};

[[nodiscard]] AxisOrder axis_order_from_cs(PJ_CONTEXT* ctx, PJ* cs) {
    if (proj_cs_get_axis_count(ctx, cs) < 2) return AxisOrder::Unknown;

    const char* name0 = nullptr;
    const char* abbr0 = nullptr;
    const char* dir0 = nullptr;
    const char* dir1 = nullptr;
    if (!proj_cs_get_axis_info(ctx, cs, 0, &name0, &abbr0, &dir0, nullptr, nullptr, nullptr,
                               nullptr) ||
        !proj_cs_get_axis_info(ctx, cs, 1, nullptr, nullptr, &dir1, nullptr, nullptr, nullptr,
                               nullptr)) {
        return AxisOrder::Unknown;
    }
    const std::string d0 = lower_copy(dir0);
    const std::string d1 = lower_copy(dir1);
    const bool d0_ns = (d0 == "north" || d0 == "south");
    if (d0_ns && d0 == d1) {
        // Polar systems (e.g. EPSG:3031, 5041) give both axes a "north"/"south"
        // direction along different meridians; decide from the axis name.
        const std::string n0 = lower_copy(name0);
        const std::string a0 = lower_copy(abbr0);
        const bool northing = n0.find("north") != std::string::npos ||
                              n0.find("south") != std::string::npos ||
                              n0.find("lat") != std::string::npos || a0 == "n" || a0 == "y" ||
                              a0 == "lat";
        return northing ? AxisOrder::NorthingFirst : AxisOrder::EastingFirst;
    }
    return d0_ns ? AxisOrder::NorthingFirst : AxisOrder::EastingFirst;
}

[[nodiscard]] CrsInfo query_proj_crs_info(const std::string& def) {
    CrsInfo info;
    CtxGuard ctx;
    if (!ctx.c) return info;
    configure_proj_context(ctx.c);
    proj_log_level(ctx.c, PJ_LOG_NONE);

    PjGuard crs(proj_create(ctx.c, def.c_str()));
    if (!crs.p) return info;

    // Unwrap BoundCRS (towgs84 wrappers) and CompoundCRS (horizontal part).
    PjGuard holder(nullptr);
    PJ* horiz = crs.p;
    PJ_TYPE t = proj_get_type(horiz);
    if (t == PJ_TYPE_BOUND_CRS) {
        holder.p = proj_get_source_crs(ctx.c, horiz);
        if (!holder.p) return info;
        horiz = holder.p;
        t = proj_get_type(horiz);
    }
    PjGuard sub(nullptr);
    if (t == PJ_TYPE_COMPOUND_CRS) {
        sub.p = proj_crs_get_sub_crs(ctx.c, horiz, 0);
        if (!sub.p) return info;
        horiz = sub.p;
        t = proj_get_type(horiz);
    }

    PjGuard cs(proj_crs_get_coordinate_system(ctx.c, horiz));
    if (!cs.p) return info;

    // Geographic = coordinates are angles on the ellipsoid (degrees / grads).
    // Decided from the coordinate system, not the EPSG code: e.g. EPSG:4978
    // (geocentric, metres) sits inside the 4000-4999 block, while EPSG:7844
    // or EPSG:6318 (geographic) sit outside it.
    const PJ_COORDINATE_SYSTEM_TYPE cs_type = proj_cs_get_type(ctx.c, cs.p);
    if (cs_type == PJ_CS_TYPE_ELLIPSOIDAL || t == PJ_TYPE_GEOGRAPHIC_2D_CRS ||
        t == PJ_TYPE_GEOGRAPHIC_3D_CRS) {
        info.geographic = 1;
    } else if (cs_type != PJ_CS_TYPE_UNKNOWN) {
        info.geographic = 0;
    }
    info.order = axis_order_from_cs(ctx.c, cs.p);
    return info;
}

struct CrsInfoCache {
    std::mutex mu;
    std::unordered_map<std::string, CrsInfo> map;
};

CrsInfoCache& crs_info_cache() {
    static CrsInfoCache c;
    return c;
}

// Cached PROJ lookup for an already-trimmed, non-empty CRS string.
[[nodiscard]] CrsInfo cached_crs_info(const std::string& trimmed) {
    // Canonical lookup key / PROJ input.
    std::string def;
    if (const auto code = parse_epsg_code(trimmed)) {
        def = "EPSG:" + std::to_string(*code);
    } else {
        def = trimmed;
    }

    CrsInfoCache& cache = crs_info_cache();
    {
        std::lock_guard<std::mutex> lk(cache.mu);
        if (auto it = cache.map.find(def); it != cache.map.end()) return it->second;
    }
    // Query outside the lock (proj.db lookups can take milliseconds).
    const CrsInfo info = query_proj_crs_info(def);
    {
        std::lock_guard<std::mutex> lk(cache.mu);
        if (cache.map.size() >= 4096) cache.map.clear();
        cache.map.emplace(def, info);
    }
    return info;
}

}  // namespace

std::optional<std::filesystem::path> resolve_proj_data_dir() {
    try {
        return data_dir_state().dir;
    } catch (...) {
        return std::nullopt;
    }
}

std::string proj_data_missing_message() {
    try {
        const DataDirState& st = data_dir_state();
        if (st.dir) {
            return "PROJ could not open its database '" + path_utf8(*st.dir / "proj.db") +
                   "' (file unreadable, corrupt, or from an incompatible PROJ version)";
        }
        std::string msg =
            "PROJ database (proj.db) not found. Set the PROJ_DATA environment variable to the "
            "directory containing proj.db, or install it next to the application as "
            "<install>/share/proj/proj.db. Searched:";
        if (st.searched.empty()) msg += " (no candidate locations)";
        for (const std::string& s : st.searched) {
            msg += "\n  ";
            msg += s;
        }
        return msg;
    } catch (...) {
        return "PROJ database (proj.db) not found";
    }
}

bool configure_proj_context(pj_ctx* ctx) noexcept {
    if (!ctx) return false;
    try {
        const DataDirState& st = data_dir_state();
        // PROJ expects UTF-8 paths on every platform.
        if (st.dir && !st.from_env) {
            const std::string s = path_utf8(*st.dir);
            if (!s.empty()) {
                const char* paths[1] = {s.c_str()};
                proj_context_set_search_paths(ctx, 1, paths);
            }
        } else if (st.dir && !st.env_search_paths.empty()) {
            std::vector<const char*> paths;
            paths.reserve(st.env_search_paths.size());
            for (const std::string& e : st.env_search_paths) {
                if (!e.empty()) paths.push_back(e.c_str());
            }
            if (!paths.empty()) {
                proj_context_set_search_paths(ctx, static_cast<int>(paths.size()), paths.data());
            }
        }
        // Do not probe the database here (that would open proj.db in every
        // worker context); callers use proj_database_available() when they need
        // a definitive answer for an error message.
        return st.dir.has_value();
    } catch (...) {
        return false;
    }
}

bool proj_database_available(pj_ctx* ctx) noexcept {
    if (!ctx) return false;
    try {
        // Opens the database lazily; nullptr when no proj.db is reachable.
        return proj_context_get_database_path(ctx) != nullptr;
    } catch (...) {
        return false;
    }
}

std::optional<int> parse_epsg_code(std::string_view crs) noexcept {
    try {
        const std::string up = upper_copy(trim_copy(crs));
        if (up.empty()) return std::nullopt;
        std::size_t start = std::string::npos;
        if (std::isdigit(static_cast<unsigned char>(up.front()))) {
            start = 0;
        } else {
            const std::size_t p = up.find("EPSG");
            if (p == std::string::npos) return std::nullopt;
            // Code is the trailing run of digits after the last ':' or '/'.
            const std::size_t sep = up.find_last_of(":/");
            if (sep == std::string::npos || sep < p) return std::nullopt;
            start = sep + 1;
        }
        std::size_t end = start;
        while (end < up.size() && std::isdigit(static_cast<unsigned char>(up[end]))) ++end;
        if (end == start || end != up.size() || end - start > 7) return std::nullopt;
        int code = 0;
        const auto r = gs::core::from_chars(up.data() + start, up.data() + end, code);
        if (r.ec != std::errc{} || code <= 0) return std::nullopt;
        return code;
    } catch (...) {
        return std::nullopt;
    }
}

AxisOrder crs_axis_order(std::string_view crs) noexcept {
    try {
        const std::string trimmed = trim_copy(crs);
        if (trimmed.empty()) return AxisOrder::Unknown;
        const std::string up = upper_copy(trimmed);
        if (is_crs84(up)) return AxisOrder::EastingFirst;

        return cached_crs_info(trimmed).order;
    } catch (...) {
        return AxisOrder::Unknown;
    }
}

bool crs_is_northing_first(std::string_view crs_or_epsg) noexcept {
    switch (crs_axis_order(crs_or_epsg)) {
        case AxisOrder::NorthingFirst: return true;
        case AxisOrder::EastingFirst:  return false;
        case AxisOrder::Unknown:       break;
    }
    // Legacy heuristic, used only when PROJ cannot resolve the CRS.
    try {
        if (is_crs84(upper_copy(trim_copy(crs_or_epsg)))) return false;
    } catch (...) {
        return false;
    }
    const auto code = parse_epsg_code(crs_or_epsg);
    return code && *code >= 4000 && *code <= 4999;
}

std::optional<bool> crs_geographic_from_proj(std::string_view crs) noexcept {
    try {
        const std::string trimmed = trim_copy(crs);
        if (trimmed.empty()) return std::nullopt;
        if (is_crs84(upper_copy(trimmed))) return true;
        const CrsInfo info = cached_crs_info(trimmed);
        if (info.geographic < 0) return std::nullopt;
        return info.geographic > 0;
    } catch (...) {
        return std::nullopt;
    }
}

bool crs_is_geographic(std::string_view crs_or_epsg) noexcept {
    if (const auto known = crs_geographic_from_proj(crs_or_epsg)) return *known;
    // Legacy heuristic, used only when PROJ cannot resolve the CRS.
    const auto code = parse_epsg_code(crs_or_epsg);
    return code && *code >= 4000 && *code <= 4999;
}

}  // namespace gs::crs
