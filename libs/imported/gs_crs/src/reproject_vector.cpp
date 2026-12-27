// =============================================================================
//  gs_crs/reproject_vector.cpp — Batch parallel vector reprojection (1M pts
//  < 100 ms via per-thread PROJ pipelines + proj_trans_generic), adaptive
//  curve densification, DMS <-> DD and cosine lat/lon distortion helpers
//  (Task T-019, Spec Ch. 3 & 27).
// =============================================================================

#include "reproject_vector.hpp"
#include "proj_env.hpp"

#include <gs/core/scheduler.hpp>

#include <proj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <numbers>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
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

using core::ErrorCode;
using core::JobContext;
using core::JobScheduler;
using core::Point2D;
using core::Result;

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

[[nodiscard]] bool pj_is_geographic(PJ* crs) noexcept {
    if (!crs) return false;
    const PJ_TYPE t = proj_get_type(crs);
    return t == PJ_TYPE_GEOGRAPHIC_2D_CRS || t == PJ_TYPE_GEOGRAPHIC_3D_CRS ||
           t == PJ_TYPE_GEOGRAPHIC_CRS;
}

[[nodiscard]] std::string format_fixed_trim(double val, int decimals, bool trim_zeros) {
    char buf[128];
    const auto res = std::to_chars(buf, buf + sizeof(buf), val, std::chars_format::fixed, decimals);
    std::string s;
    if (res.ec == std::errc{}) {
        s.assign(buf, res.ptr);
    } else {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << std::fixed << std::setprecision(decimals) << val;
        s = os.str();
    }
    if (trim_zeros && decimals > 0) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

[[nodiscard]] std::string trim_ws(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

// Point-to-segment distance in 2D target space.
[[nodiscard]] double point_to_segment_dist(const Point2D& p, const Point2D& a, const Point2D& b) noexcept {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double l2 = dx * dx + dy * dy;
    if (l2 <= 1e-30) return std::hypot(p.x - a.x, p.y - a.y);
    const double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

std::atomic<uint64_t> g_next_spec_id{1};
std::atomic<uint64_t> g_retired_spec_epoch{0};

}  // namespace

namespace detail {

struct TransformSpec {
    uint64_t id{0};
    std::string src_def;
    std::string dst_def;
    std::string pipeline_def;  // Pre-resolved PROJ pipeline (avoids proj.db lookup on worker threads)
    bool src_geo{false};
    bool dst_geo{false};
    bool identity{false};

    ~TransformSpec() {
        g_retired_spec_epoch.fetch_add(1, std::memory_order_relaxed);
    }
};

// Per-thread bounded LRU cache of PROJ contexts and compiled pipelines keyed by
// TransformSpec::id, holding weak_ptr ownership tokens so destroyed TransformSpec
// pipelines are promptly freed across worker threads without leaking PJ*.
struct ThreadProjCache {
    static constexpr std::size_t kMaxCachedPipes = 64;

    struct Entry {
        std::weak_ptr<const TransformSpec> owner;
        PJ* pj{nullptr};
        uint64_t last_use{0};
    };

    PJ_CONTEXT* ctx{nullptr};
    std::unordered_map<uint64_t, Entry> pipes;
    uint64_t use_clock{0};
    uint64_t seen_retired_epoch{0};

    ThreadProjCache() {
        ctx = proj_context_create();
        configure_proj_context(ctx);
    }
    ~ThreadProjCache() {
        for (auto& [k, e] : pipes) {
            if (e.pj) proj_destroy(e.pj);
        }
        if (ctx) proj_context_destroy(ctx);
    }

    void sweep_expired() {
        for (auto it = pipes.begin(); it != pipes.end();) {
            if (it->second.owner.expired()) {
                if (it->second.pj) proj_destroy(it->second.pj);
                it = pipes.erase(it);
            } else {
                ++it;
            }
        }
    }

    void evict_lru_if_full() {
        if (pipes.size() < kMaxCachedPipes) return;
        sweep_expired();
        while (pipes.size() >= kMaxCachedPipes) {
            auto victim = pipes.begin();
            for (auto it = pipes.begin(); it != pipes.end(); ++it) {
                if (it->second.last_use < victim->second.last_use) victim = it;
            }
            if (victim->second.pj) proj_destroy(victim->second.pj);
            pipes.erase(victim);
        }
    }

    PJ* get(const std::shared_ptr<const TransformSpec>& spec) {
        if (!spec) return nullptr;
        const uint64_t epoch = g_retired_spec_epoch.load(std::memory_order_relaxed);
        if (epoch != seen_retired_epoch) {
            seen_retired_epoch = epoch;
            sweep_expired();
        }
        auto it = pipes.find(spec->id);
        if (it != pipes.end()) {
            if (!it->second.owner.expired()) {
                it->second.last_use = ++use_clock;
                return it->second.pj;
            }
            if (it->second.pj) proj_destroy(it->second.pj);
            pipes.erase(it);
        }
        evict_lru_if_full();

        PJ* norm = nullptr;
        if (!spec->pipeline_def.empty()) {
            norm = proj_create(ctx, spec->pipeline_def.c_str());
        }
        if (!norm) {
            PJ* raw = proj_create_crs_to_crs(ctx, spec->src_def.c_str(), spec->dst_def.c_str(), nullptr);
            if (!raw) return nullptr;
            norm = proj_normalize_for_visualization(ctx, raw);
            proj_destroy(raw);
            if (!norm) return nullptr;
        }
        pipes.emplace(spec->id, Entry{std::weak_ptr<const TransformSpec>(spec), norm, ++use_clock});
        return norm;
    }
};

struct VectorReprojectorAccess {
    static bool has_spec(const VectorReprojector& xf) noexcept {
        return xf.spec_ != nullptr;
    }
    static const TransformSpec& spec(const VectorReprojector& xf) noexcept {
        return *xf.spec_;
    }
    static PJ* thread_pipeline(const VectorReprojector& xf) {
        thread_local ThreadProjCache cache;
        return cache.get(xf.spec_);
    }
};

}  // namespace detail

// =============================================================================
//  1. DMS <-> DD
// =============================================================================

Result<DmsAngle> dd_to_dms(double dd, int decimals) {
    if (!std::isfinite(dd) || std::abs(dd) > 180.0 + 1e-12) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "dd_to_dms: angle must be finite and within [-180, 180]");
    }
    decimals = std::clamp(decimals, 0, 9);
    const bool neg = dd < 0.0;
    const double mag = std::min(std::abs(dd), 180.0);

    const double scale = std::pow(10.0, decimals);
    const double total_sec = std::round(mag * 3600.0 * scale) / scale;
    const auto whole_sec = static_cast<uint64_t>(std::floor(total_sec + 1e-12));
    double frac_sec = total_sec - static_cast<double>(whole_sec);
    if (frac_sec < 0.0) frac_sec = 0.0;

    uint64_t deg = whole_sec / 3600ULL;
    uint64_t rem = whole_sec % 3600ULL;
    uint64_t min = rem / 60ULL;
    double sec = static_cast<double>(rem % 60ULL) + frac_sec;
    if (sec >= 60.0 - 0.5 / scale) {
        sec = 0.0;
        ++min;
        if (min >= 60ULL) {
            min = 0;
            ++deg;
        }
    }

    DmsAngle out;
    out.degrees = static_cast<int>(deg);
    out.minutes = static_cast<int>(min);
    out.seconds = sec;
    out.negative = neg && (deg != 0 || min != 0 || sec > 0.0);
    return out;
}

Result<std::string> format_dms(double dd, DmsAxis axis, const DmsFormatOptions& opts) {
    const double limit = (axis == DmsAxis::Latitude) ? 90.0 : 180.0;
    if (!std::isfinite(dd) || std::abs(dd) > limit + 1e-12) {
        return core::make_error(ErrorCode::InvalidArgument, "format_dms: angle out of range");
    }

    const bool neg = dd < 0.0;
    const double mag = std::min(std::abs(dd), limit);
    const int deg_width = opts.pad_degrees ? (axis == DmsAxis::Longitude ? 3 : 2) : 0;

    auto hemi_char = [&]() -> char {
        char c = (axis == DmsAxis::Latitude) ? (neg ? 'S' : 'N') : (neg ? 'W' : 'E');
        if (opts.lowercase_hemisphere) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return c;
    };

    auto fmt_deg = [&](int d) -> std::string {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        if (deg_width > 0) os << std::setw(deg_width) << std::setfill('0');
        os << d;
        return os.str();
    };

    std::string body;
    bool is_zero = false;
    if (opts.style == DmsStyle::DecimalDegrees) {
        const int dec = std::clamp(opts.decimals, 0, 15);
        const double rounded = std::round(mag * std::pow(10.0, dec)) / std::pow(10.0, dec);
        is_zero = (rounded == 0.0);
        body = format_fixed_trim(rounded, dec, opts.suppress_trailing_zeros);
        if (opts.use_symbols) body += "\xC2\xB0";
    } else if (opts.style == DmsStyle::DegreesMinutes) {
        const int dec = std::clamp(opts.decimals, 0, 9);
        const double scale = std::pow(10.0, dec);
        const double total_min = std::round(mag * 60.0 * scale) / scale;
        int deg = static_cast<int>(std::floor(total_min / 60.0 + 1e-12));
        double min = total_min - 60.0 * static_cast<double>(deg);
        if (min >= 60.0 - 0.5 / scale) {
            min = 0.0;
            ++deg;
        }
        is_zero = (deg == 0 && min == 0.0);
        const std::string min_s = format_fixed_trim(min, dec, opts.suppress_trailing_zeros);
        if (opts.use_symbols) {
            body = fmt_deg(deg) + "\xC2\xB0" + min_s + "'";
        } else {
            body = fmt_deg(deg) + " " + min_s;
        }
    } else {
        auto dms = dd_to_dms(dd, opts.decimals);
        if (!dms) return dms.error();
        is_zero = (dms->degrees == 0 && dms->minutes == 0 && dms->seconds == 0.0);
        const int dec = std::clamp(opts.decimals, 0, 9);
        const std::string sec_s = format_fixed_trim(dms->seconds, dec, opts.suppress_trailing_zeros);
        std::ostringstream min_os;
        min_os.imbue(std::locale::classic());
        min_os << std::setw(2) << std::setfill('0') << dms->minutes;
        if (opts.use_symbols) {
            body = fmt_deg(dms->degrees) + "\xC2\xB0" + min_os.str() + "'" + sec_s + "\"";
        } else {
            body = fmt_deg(dms->degrees) + " " + min_os.str() + " " + sec_s;
        }
    }

    std::string out;
    if (!opts.hemisphere && neg && !is_zero && !opts.absolute_value) {
        out.push_back('-');
    }
    out += body;
    if (opts.hemisphere) {
        if (!opts.use_symbols) out.push_back(' ');
        out.push_back(hemi_char());
    }
    return out;
}

Result<double> parse_dms(std::string_view text, DmsAxis axis) {
    std::string s = trim_ws(text);
    if (s.empty()) {
        return core::make_error(ErrorCode::ParseError, "parse_dms: empty string");
    }

    // Strip UTF-8 degree symbol U+00B0 (0xC2 0xB0), prime U+2032, double prime U+2033.
    std::string clean;
    clean.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xB0) {
            clean.push_back(' ');
            ++i;
        } else if (c == 0xE2 && i + 2 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) == 0xB2 ||
                    static_cast<unsigned char>(s[i + 2]) == 0xB3)) {
            clean.push_back(' ');
            i += 2;
        } else if (c == 0xB0 || c == '\'' || c == '"' || c == ':') {
            clean.push_back(' ');
        } else {
            clean.push_back(static_cast<char>(c));
        }
    }

    // Extract optional leading or trailing hemisphere letter.
    char hemi = 0;
    auto take_hemi = [&](char ch) -> bool {
        const char u = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (u == 'N' || u == 'S' || u == 'E' || u == 'W') {
            if (hemi != 0) return false;
            hemi = u;
            return true;
        }
        return false;
    };

    clean = trim_ws(clean);
    if (!clean.empty() && std::isalpha(static_cast<unsigned char>(clean.front()))) {
        if (clean.size() == 1 || !std::isalpha(static_cast<unsigned char>(clean[1]))) {
            if (take_hemi(clean.front())) {
                clean = trim_ws(clean.substr(1));
            }
        }
    }
    if (!clean.empty() && std::isalpha(static_cast<unsigned char>(clean.back()))) {
        const char last = static_cast<char>(std::toupper(static_cast<unsigned char>(clean.back())));
        if (last == 'N' || last == 'S' || last == 'E' || last == 'W') {
            if (!take_hemi(clean.back())) {
                return core::make_error(ErrorCode::ParseError, "parse_dms: duplicate hemisphere");
            }
            clean.pop_back();
            clean = trim_ws(clean);
        }
    }

    if (hemi != 0) {
        if (axis == DmsAxis::Latitude && (hemi == 'E' || hemi == 'W')) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "parse_dms: E/W hemisphere invalid for latitude");
        }
        if (axis == DmsAxis::Longitude && (hemi == 'N' || hemi == 'S')) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "parse_dms: N/S hemisphere invalid for longitude");
        }
    }

    // Replace d/m/s unit markers with spaces.
    for (char& ch : clean) {
        const char l = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (l == 'd' || l == 'm' || l == 's') ch = ' ';
    }

    bool neg_sign = false;
    clean = trim_ws(clean);
    if (!clean.empty() && (clean.front() == '-' || clean.front() == '+')) {
        neg_sign = (clean.front() == '-');
        clean = trim_ws(clean.substr(1));
    }

    std::vector<double> parts;
    std::size_t pos = 0;
    while (pos < clean.size()) {
        while (pos < clean.size() && std::isspace(static_cast<unsigned char>(clean[pos]))) ++pos;
        if (pos >= clean.size()) break;
        const std::size_t start = pos;
        while (pos < clean.size() && !std::isspace(static_cast<unsigned char>(clean[pos]))) ++pos;
        std::string_view tok(clean.data() + start, pos - start);
        std::string_view parse_tok = tok;
        if (!parse_tok.empty() && parse_tok.front() == '+') {
            parse_tok.remove_prefix(1);
        }
        double v = 0.0;
        const auto fc = gs::core::from_chars(parse_tok.data(), parse_tok.data() + parse_tok.size(), v);
        if (fc.ec != std::errc{} || fc.ptr != parse_tok.data() + parse_tok.size() ||
            !std::isfinite(v) || v < 0.0) {
            return core::make_error(ErrorCode::ParseError, "parse_dms: invalid numeric token",
                                    std::string(tok));
        }
        parts.push_back(v);
    }

    if (parts.empty() || parts.size() > 3) {
        return core::make_error(ErrorCode::ParseError, "parse_dms: expected 1..3 numeric components");
    }
    if (parts.size() >= 2 && parts[1] >= 60.0) {
        return core::make_error(ErrorCode::InvalidArgument, "parse_dms: minutes must be < 60");
    }
    if (parts.size() == 3 && parts[2] >= 60.0) {
        return core::make_error(ErrorCode::InvalidArgument, "parse_dms: seconds must be < 60");
    }

    double mag = parts[0];
    if (parts.size() >= 2) mag += parts[1] / 60.0;
    if (parts.size() == 3) mag += parts[2] / 3600.0;

    const double limit = (axis == DmsAxis::Latitude) ? 90.0 : 180.0;
    if (mag > limit + 1e-12) {
        return core::make_error(ErrorCode::InvalidArgument, "parse_dms: angle out of axis bounds");
    }
    if (mag > limit) mag = limit;

    bool negative = neg_sign;
    if (hemi == 'S' || hemi == 'W') negative = true;
    return negative ? -mag : mag;
}

Result<Point2D> parse_lonlat_dms(std::string_view text, bool lat_first) {
    const std::string s = trim_ws(text);
    if (s.empty()) {
        return core::make_error(ErrorCode::ParseError, "parse_lonlat_dms: empty string");
    }

    std::string a_str, b_str;
    const std::size_t comma = s.find(',');
    if (comma != std::string::npos) {
        a_str = trim_ws(s.substr(0, comma));
        b_str = trim_ws(s.substr(comma + 1));
    } else {
        // Split after the first uppercase hemisphere letter (N/S/E/W) followed by whitespace.
        std::size_t split = std::string::npos;
        for (std::size_t i = 0; i + 1 < s.size(); ++i) {
            const char c = s[i];
            if ((c == 'N' || c == 'S' || c == 'E' || c == 'W') &&
                std::isspace(static_cast<unsigned char>(s[i + 1]))) {
                split = i + 1;
                break;
            }
        }
        if (split == std::string::npos) {
            return core::make_error(ErrorCode::ParseError,
                                    "parse_lonlat_dms: missing separator between lat/lon");
        }
        a_str = trim_ws(s.substr(0, split));
        b_str = trim_ws(s.substr(split));
    }

    auto detect_axis = [](const std::string& p) -> std::optional<DmsAxis> {
        for (char c : p) {
            const char u = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (u == 'N' || u == 'S') return DmsAxis::Latitude;
            if (u == 'E' || u == 'W') return DmsAxis::Longitude;
        }
        return std::nullopt;
    };

    const auto ax_a = detect_axis(a_str);
    const auto ax_b = detect_axis(b_str);
    bool a_is_lat = lat_first;
    if (ax_a.has_value() && ax_b.has_value()) {
        if (*ax_a == *ax_b) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "parse_lonlat_dms: both values have the same axis hemisphere");
        }
        a_is_lat = (*ax_a == DmsAxis::Latitude);
    } else if (ax_a.has_value()) {
        a_is_lat = (*ax_a == DmsAxis::Latitude);
    } else if (ax_b.has_value()) {
        a_is_lat = (*ax_b == DmsAxis::Longitude);
    }

    const std::string& lat_s = a_is_lat ? a_str : b_str;
    const std::string& lon_s = a_is_lat ? b_str : a_str;
    auto lat = parse_dms(lat_s, DmsAxis::Latitude);
    if (!lat) return lat.error();
    auto lon = parse_dms(lon_s, DmsAxis::Longitude);
    if (!lon) return lon.error();
    return Point2D{*lon, *lat};
}

Result<std::string> format_lonlat_dms(double lon_deg, double lat_deg,
                                      const DmsFormatOptions& opts) {
    auto lat_s = format_dms(lat_deg, DmsAxis::Latitude, opts);
    if (!lat_s) return lat_s.error();
    auto lon_s = format_dms(lon_deg, DmsAxis::Longitude, opts);
    if (!lon_s) return lon_s.error();
    return *lat_s + ", " + *lon_s;
}

// =============================================================================
//  2. VectorReprojector
// =============================================================================

VectorReprojector::VectorReprojector(std::shared_ptr<const detail::TransformSpec> spec) noexcept
    : spec_(std::move(spec)) {}

Result<VectorReprojector> VectorReprojector::from_proj_strings(std::string_view src_proj,
                                                               std::string_view dst_proj) {
    if (src_proj.empty() || dst_proj.empty()) {
        return core::make_error(ErrorCode::InvalidArgument, "CRS definition string cannot be empty");
    }

    PJ_CONTEXT* ctx = proj_context_create();
    if (!ctx) return core::make_error(ErrorCode::OutOfMemory, "proj_context_create failed");
    configure_proj_context(ctx);

    const std::string s_str(src_proj);
    const std::string d_str(dst_proj);

    PJ* src_crs = proj_create(ctx, s_str.c_str());
    PJ* dst_crs = proj_create(ctx, d_str.c_str());
    if (!src_crs || !dst_crs) {
        if (src_crs) proj_destroy(src_crs);
        if (dst_crs) proj_destroy(dst_crs);
        const bool db_ok = proj_database_available(ctx);
        proj_context_destroy(ctx);
        if (!db_ok) {
            return core::make_error(ErrorCode::InvalidArgument, proj_data_missing_message());
        }
        return core::make_error(ErrorCode::InvalidArgument, "invalid source or target CRS definition");
    }

    const bool src_geo = pj_is_geographic(src_crs);
    const bool dst_geo = pj_is_geographic(dst_crs);
    const bool same = (s_str == d_str) ||
                      (proj_is_equivalent_to(src_crs, dst_crs, PJ_COMP_EQUIVALENT) != 0);

    PJ* test_xf = proj_create_crs_to_crs_from_pj(ctx, src_crs, dst_crs, nullptr, nullptr);
    proj_destroy(src_crs);
    proj_destroy(dst_crs);
    if (!test_xf) {
        proj_context_destroy(ctx);
        return core::make_error(ErrorCode::CrsMismatch, "PROJ could not build transform pipeline");
    }
    std::string pipe_str;
    if (PJ* norm_xf = proj_normalize_for_visualization(ctx, test_xf)) {
        // Export single-step/pipeline PROJ string so worker threads instantiate without hitting proj.db.
        if (const char* ps = proj_as_proj_string(ctx, norm_xf, PJ_PROJ_5, nullptr); ps && *ps) {
            // Only cache fast pipeline when it doesn't require multi-grid selection fallback.
            if (std::string_view(ps).find("proj=noop") == std::string_view::npos || same) {
                pipe_str = ps;
            }
        }
        proj_destroy(norm_xf);
    }
    proj_destroy(test_xf);
    proj_context_destroy(ctx);

    auto spec = std::make_shared<detail::TransformSpec>();
    spec->id = g_next_spec_id.fetch_add(1, std::memory_order_relaxed);
    spec->src_def = s_str;
    spec->dst_def = d_str;
    spec->pipeline_def = std::move(pipe_str);
    spec->src_geo = src_geo;
    spec->dst_geo = dst_geo;
    spec->identity = same;
    return VectorReprojector(std::move(spec));
}

Result<VectorReprojector> VectorReprojector::from_defs(const CustomCrsDef& src,
                                                       const CustomCrsDef& dst) {
    auto s = build_proj_string(src);
    if (!s) return s.error();
    auto d = build_proj_string(dst);
    if (!d) return d.error();
    return from_proj_strings(*s, *d);
}

Result<VectorReprojector> VectorReprojector::from_wkt(std::string_view src_wkt,
                                                      std::string_view dst_wkt) {
    return from_proj_strings(src_wkt, dst_wkt);
}

Result<VectorReprojector> VectorReprojector::from_epsg(int src_epsg, int dst_epsg) {
    if (src_epsg <= 0 || dst_epsg <= 0) {
        return core::make_error(ErrorCode::InvalidArgument, "EPSG codes must be positive");
    }
    return from_proj_strings("EPSG:" + std::to_string(src_epsg),
                             "EPSG:" + std::to_string(dst_epsg));
}

Result<Point2D> VectorReprojector::transform(double x, double y) const {
    if (!spec_) return core::make_error(ErrorCode::InvalidArgument, "empty VectorReprojector");
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return core::make_error(ErrorCode::InvalidArgument, "non-finite input coordinate");
    }
    if (spec_->identity) return Point2D{x, y};

    PJ* pj = detail::VectorReprojectorAccess::thread_pipeline(*this);
    if (!pj) return core::make_error(ErrorCode::CrsMismatch, "thread PROJ pipeline unavailable");
    proj_errno_reset(pj);
    const PJ_COORD out = proj_trans(pj, PJ_FWD, proj_coord(x, y, 0.0, 0.0));
    if (proj_errno(pj) != 0 || !std::isfinite(out.xy.x) || !std::isfinite(out.xy.y)) {
        return core::make_error(ErrorCode::InvalidArgument, "point outside projection domain");
    }
    return Point2D{out.xy.x, out.xy.y};
}

VectorReprojector VectorReprojector::reversed() const {
    if (!spec_) return VectorReprojector(nullptr);
    auto rev = std::make_shared<detail::TransformSpec>();
    rev->id = g_next_spec_id.fetch_add(1, std::memory_order_relaxed);
    rev->src_def = spec_->dst_def;
    rev->dst_def = spec_->src_def;
    rev->src_geo = spec_->dst_geo;
    rev->dst_geo = spec_->src_geo;
    rev->identity = spec_->identity;
    return VectorReprojector(std::move(rev));
}

bool VectorReprojector::is_identity() const noexcept { return spec_ && spec_->identity; }
bool VectorReprojector::source_is_geographic() const noexcept { return spec_ && spec_->src_geo; }
bool VectorReprojector::target_is_geographic() const noexcept { return spec_ && spec_->dst_geo; }
const std::string& VectorReprojector::source_definition() const noexcept {
    static const std::string kEmpty;
    return spec_ ? spec_->src_def : kEmpty;
}
const std::string& VectorReprojector::target_definition() const noexcept {
    static const std::string kEmpty;
    return spec_ ? spec_->dst_def : kEmpty;
}

// =============================================================================
//  3. Batch Parallel API + Adaptive Curve Densification
// =============================================================================

Result<BatchReprojectReport> reproject_points(const VectorReprojector& xf,
                                              std::span<const Point2D> src,
                                              std::span<Point2D> dst,
                                              const BatchReprojectOptions& opts,
                                              JobContext* job) {
    if (!detail::VectorReprojectorAccess::has_spec(xf)) {
        return core::make_error(ErrorCode::InvalidArgument, "empty VectorReprojector");
    }
    if (dst.size() != src.size()) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "dst span size must equal src span size");
    }
    BatchReprojectReport report;
    report.count = src.size();
    if (src.empty()) return report;
    if (job && job->is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "reproject_points cancelled");
    }

    const uint32_t threads = opts.max_threads > 0
                                 ? opts.max_threads
                                 : (job && job->max_threads() > 0 ? job->max_threads() : 0);
    JobContext local_ctx(threads);
    JobContext& ctx = job ? *job : local_ctx;

    const bool is_id = xf.is_identity();
    const double qnan = std::numeric_limits<double>::quiet_NaN();

    std::atomic<std::size_t> invalid_total{0};
    std::atomic<std::size_t> first_invalid{kNoInvalidIndex};
    std::atomic<uint64_t> done_pts{0};

    auto update_first_invalid = [&](std::size_t idx) {
        std::size_t cur = first_invalid.load(std::memory_order_relaxed);
        while (idx < cur && !first_invalid.compare_exchange_weak(cur, idx, std::memory_order_relaxed)) {}
    };

    auto process_range = [&](uint64_t begin, uint64_t end, JobContext& jc) {
        if (jc.is_cancelled()) return;
        const std::size_t len = static_cast<std::size_t>(end - begin);

        if (is_id) {
            if (dst.data() != src.data()) {
                std::copy_n(src.data() + begin, len, dst.data() + begin);
            }
            std::size_t bad = 0;
            for (std::size_t i = 0; i < len; ++i) {
                Point2D& p = dst[begin + i];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
                    p = Point2D{qnan, qnan};
                    update_first_invalid(begin + i);
                    ++bad;
                }
            }
            if (bad > 0) invalid_total.fetch_add(bad, std::memory_order_relaxed);
        } else {
            PJ* pj = detail::VectorReprojectorAccess::thread_pipeline(xf);
            if (!pj) {
                for (std::size_t i = 0; i < len; ++i) dst[begin + i] = Point2D{qnan, qnan};
                update_first_invalid(static_cast<std::size_t>(begin));
                invalid_total.fetch_add(len, std::memory_order_relaxed);
                return;
            }
            // L1-cache-resident tiled PJ_COORD transform (avoids 3-pass L3 thrash).
            constexpr std::size_t kTile = 1024;
            PJ_COORD tile[kTile];
            std::size_t bad = 0;
            const Point2D* src_ptr = src.data() + begin;
            Point2D* dst_ptr = dst.data() + begin;
            for (std::size_t off = 0; off < len; off += kTile) {
                const std::size_t n = std::min(kTile, len - off);
                for (std::size_t i = 0; i < n; ++i) {
                    tile[i].xyzt.x = src_ptr[off + i].x;
                    tile[i].xyzt.y = src_ptr[off + i].y;
                    tile[i].xyzt.z = 0.0;
                    tile[i].xyzt.t = 0.0;
                }
                proj_errno_reset(pj);
                proj_trans_array(pj, PJ_FWD, n, tile);
                for (std::size_t i = 0; i < n; ++i) {
                    const double ox = tile[i].xy.x;
                    const double oy = tile[i].xy.y;
                    if (!std::isfinite(ox) || !std::isfinite(oy) ||
                        ox == HUGE_VAL || oy == HUGE_VAL) {
                        dst_ptr[off + i] = Point2D{qnan, qnan};
                        update_first_invalid(static_cast<std::size_t>(begin) + off + i);
                        ++bad;
                    } else {
                        dst_ptr[off + i] = Point2D{ox, oy};
                    }
                }
            }
            if (bad > 0) invalid_total.fetch_add(bad, std::memory_order_relaxed);
        }

        const uint64_t finished = done_pts.fetch_add(len, std::memory_order_relaxed) + len;
        if (job) {
            job->report_progress(static_cast<double>(finished) / static_cast<double>(src.size()),
                                 "reproject_points");
        }
    };

    if (src.size() < 4096) {
        process_range(0, src.size(), ctx);
    } else if (threads == 0) {
        static JobScheduler default_sched(0);
        const uint64_t grain =
            std::max<uint64_t>(4096, src.size() / (default_sched.max_threads() * 4ULL + 1ULL));
        default_sched.parallel_for(src.size(), grain, ctx, process_range);
    } else {
        JobScheduler sched(threads);
        const uint64_t grain =
            std::max<uint64_t>(4096, src.size() / (sched.max_threads() * 4ULL + 1ULL));
        sched.parallel_for(src.size(), grain, ctx, process_range);
    }

    if (ctx.is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "reproject_points cancelled");
    }

    report.invalid_count = invalid_total.load();
    report.first_invalid_index = first_invalid.load();
    if (report.invalid_count > 0 && !opts.allow_invalid) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "one or more points failed reprojection",
                                "first_invalid_index=" + std::to_string(report.first_invalid_index));
    }
    return report;
}

Result<BatchReprojectReport> reproject_points_inplace(const VectorReprojector& xf,
                                                      std::span<Point2D> points,
                                                      const BatchReprojectOptions& opts,
                                                      JobContext* job) {
    return reproject_points(xf, std::span<const Point2D>(points.data(), points.size()),
                            points, opts, job);
}

Result<std::vector<Point2D>> reproject_polyline(const VectorReprojector& xf,
                                                std::span<const Point2D> vertices,
                                                const DensifyOptions& opts,
                                                JobContext* job) {
    if (opts.max_depth < 0 || opts.max_depth > 24) {
        return core::make_error(ErrorCode::InvalidArgument, "DensifyOptions::max_depth must be in [0, 24]");
    }
    std::vector<Point2D> out;
    if (vertices.empty()) return out;

    auto first_t = xf.transform(vertices[0]);
    if (!first_t) return first_t.error();
    out.push_back(*first_t);
    if (vertices.size() == 1) return out;

    const bool do_densify = (opts.tolerance > 0.0 && opts.max_depth > 0 && !xf.is_identity());

    std::function<Result<void>(const Point2D&, const Point2D&,
                               const Point2D&, const Point2D&, int)>
        emit_seg = [&](const Point2D& sa, const Point2D& sb,
                       const Point2D& ta, const Point2D& tb, int depth) -> Result<void> {
        if (job && job->is_cancelled()) {
            return core::make_error(ErrorCode::Cancelled, "reproject_polyline cancelled");
        }
        if (do_densify && depth < opts.max_depth && out.size() < opts.max_points) {
            const Point2D sm{0.5 * (sa.x + sb.x), 0.5 * (sa.y + sb.y)};
            auto tm = xf.transform(sm);
            if (!tm) return tm.error();
            const double dev = point_to_segment_dist(*tm, ta, tb);
            if (dev > opts.tolerance) {
                if (auto r1 = emit_seg(sa, sm, ta, *tm, depth + 1); !r1) return r1;
                if (auto r2 = emit_seg(sm, sb, *tm, tb, depth + 1); !r2) return r2;
                return core::ok_result();
            }
        }
        if (out.size() >= opts.max_points) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "reproject_polyline exceeded DensifyOptions::max_points");
        }
        out.push_back(tb);
        return core::ok_result();
    };

    Point2D prev_s = vertices[0];
    Point2D prev_t = *first_t;
    for (std::size_t i = 1; i < vertices.size(); ++i) {
        auto cur_t = xf.transform(vertices[i]);
        if (!cur_t) return cur_t.error();
        if (auto r = emit_seg(prev_s, vertices[i], prev_t, *cur_t, 0); !r) return r.error();
        prev_s = vertices[i];
        prev_t = *cur_t;
    }

    if (opts.closed && (vertices.back().x != vertices.front().x ||
                        vertices.back().y != vertices.front().y)) {
        if (auto r = emit_seg(prev_s, vertices.front(), prev_t, *first_t, 0); !r) return r.error();
    }

    return out;
}

Result<std::vector<std::vector<Point2D>>> reproject_polylines(
    const VectorReprojector& xf,
    std::span<const std::vector<Point2D>> polylines,
    const DensifyOptions& opts,
    std::uint32_t max_threads,
    JobContext* job) {
    std::vector<std::vector<Point2D>> out(polylines.size());
    if (polylines.empty()) return out;

    const uint32_t threads = max_threads > 0
                                 ? max_threads
                                 : (job && job->max_threads() > 0 ? job->max_threads() : 0);
    JobContext local_ctx(threads);
    JobContext& ctx = job ? *job : local_ctx;
    JobScheduler sched(threads);

    std::mutex err_mu;
    std::size_t first_err_idx = kNoInvalidIndex;
    core::Error first_err{};

    sched.parallel_for(polylines.size(), 1, ctx, [&](uint64_t b, uint64_t e, JobContext& jc) {
        for (uint64_t i = b; i < e; ++i) {
            if (jc.is_cancelled()) return;
            auto res = reproject_polyline(xf, polylines[i], opts, &jc);
            if (!res) {
                std::lock_guard<std::mutex> lk(err_mu);
                if (i < first_err_idx) {
                    first_err_idx = static_cast<std::size_t>(i);
                    first_err = res.error();
                }
                return;
            }
            out[i] = std::move(*res);
        }
    });

    if (ctx.is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "reproject_polylines cancelled");
    }
    if (first_err_idx != kNoInvalidIndex) return first_err;
    return out;
}

// =============================================================================
//  4. Cosine Lat/Lon Distortion & Local Metric Distortion
// =============================================================================

Result<double> cosine_distortion_factor(double latitude_deg) {
    if (!std::isfinite(latitude_deg) || std::abs(latitude_deg) > 90.0) {
        return core::make_error(ErrorCode::InvalidArgument, "latitude must be in [-90, 90]");
    }
    if (std::abs(latitude_deg) == 90.0) return 0.0;
    return std::cos(latitude_deg * kDegToRad);
}

Result<double> cosine_compression_factor(double latitude_deg) {
    auto c = cosine_distortion_factor(latitude_deg);
    if (!c) return c.error();
    if (*c <= 1e-15) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "cosine_compression_factor undefined at poles");
    }
    return 1.0 / (*c);
}

Result<double> meters_per_degree_longitude(double latitude_deg, const Ellipsoid& ellipsoid) {
    if (!std::isfinite(latitude_deg) || std::abs(latitude_deg) > 90.0) {
        return core::make_error(ErrorCode::InvalidArgument, "latitude must be in [-90, 90]");
    }
    if (std::abs(latitude_deg) == 90.0) return 0.0;
    const double phi = latitude_deg * kDegToRad;
    const double sp = std::sin(phi);
    const double cp = std::cos(phi);
    const double e2 = ellipsoid.eccentricity_sq();
    const double nu = ellipsoid.semi_major_a / std::sqrt(1.0 - e2 * sp * sp);
    return nu * cp * kDegToRad;
}

Result<double> meters_per_degree_latitude(double latitude_deg, const Ellipsoid& ellipsoid) {
    if (!std::isfinite(latitude_deg) || std::abs(latitude_deg) > 90.0) {
        return core::make_error(ErrorCode::InvalidArgument, "latitude must be in [-90, 90]");
    }
    const double phi = latitude_deg * kDegToRad;
    const double sp = std::sin(phi);
    const double e2 = ellipsoid.eccentricity_sq();
    const double w = std::sqrt(1.0 - e2 * sp * sp);
    const double m = ellipsoid.semi_major_a * (1.0 - e2) / (w * w * w);
    return m * kDegToRad;
}

Result<double> cosine_corrected_lon_span(double lon_span_deg, double latitude_deg) {
    if (!std::isfinite(lon_span_deg)) {
        return core::make_error(ErrorCode::InvalidArgument, "lon_span_deg must be finite");
    }
    auto c = cosine_distortion_factor(latitude_deg);
    if (!c) return c.error();
    return lon_span_deg * (*c);
}

Result<double> lon_span_for_ground_distance(double ground_distance_m,
                                            double latitude_deg,
                                            const Ellipsoid& ellipsoid) {
    if (!std::isfinite(ground_distance_m)) {
        return core::make_error(ErrorCode::InvalidArgument, "ground_distance_m must be finite");
    }
    auto mpl = meters_per_degree_longitude(latitude_deg, ellipsoid);
    if (!mpl) return mpl.error();
    if (*mpl <= 1e-12) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "lon_span_for_ground_distance undefined at poles");
    }
    return ground_distance_m / (*mpl);
}

Result<LocalDistortion> local_distortion(const ProjectionEngine& engine,
                                         double lon_deg, double lat_deg,
                                         const Ellipsoid& ellipsoid,
                                         double crs_unit_to_meters) {
    if (!std::isfinite(lon_deg) || !std::isfinite(lat_deg) || std::abs(lat_deg) >= 89.999 ||
        !std::isfinite(crs_unit_to_meters) || crs_unit_to_meters <= 0.0) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "invalid local_distortion inputs");
    }
    auto m_lon = meters_per_degree_longitude(lat_deg, ellipsoid);
    auto m_lat = meters_per_degree_latitude(lat_deg, ellipsoid);
    if (!m_lon) return m_lon.error();
    if (!m_lat) return m_lat.error();

    constexpr double h = 1e-5;  // degrees (~1.1 m)
    auto pxp = engine.forward(lon_deg + h, lat_deg);
    auto pxm = engine.forward(lon_deg - h, lat_deg);
    auto pyp = engine.forward(lon_deg, lat_deg + h);
    auto pym = engine.forward(lon_deg, lat_deg - h);
    if (!pxp || !pxm || !pyp || !pym) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "local_distortion: forward projection failed near point");
    }

    const double ds_east = 2.0 * h * (*m_lon);
    const double ds_north = 2.0 * h * (*m_lat);
    // Partial derivatives of projected meters w.r.t. true ground east/north meters
    const double j_xe = (pxp->x - pxm->x) * crs_unit_to_meters / ds_east;
    const double j_ye = (pxp->y - pxm->y) * crs_unit_to_meters / ds_east;
    const double j_xn = (pyp->x - pym->x) * crs_unit_to_meters / ds_north;
    const double j_yn = (pyp->y - pym->y) * crs_unit_to_meters / ds_north;

    LocalDistortion out;
    out.lon_deg = lon_deg;
    out.lat_deg = lat_deg;
    out.east_scale = std::hypot(j_xe, j_ye);
    out.north_scale = std::hypot(j_xn, j_yn);
    out.area_scale = std::abs(j_xe * j_yn - j_xn * j_ye);
    const double dot = j_xe * j_xn + j_ye * j_yn;
    const double denom = out.east_scale * out.north_scale;
    const double cos_ang = (denom > 1e-18) ? std::clamp(dot / denom, -1.0, 1.0) : 0.0;
    const double ang_deg = std::acos(cos_ang) * kRadToDeg;
    out.angular_distortion_deg = std::abs(90.0 - ang_deg);
    out.meridian_convergence_deg = std::atan2(j_xn, j_yn) * kRadToDeg;
    out.cosine = std::cos(lat_deg * kDegToRad);
    return out;
}

}  // namespace gs::crs
