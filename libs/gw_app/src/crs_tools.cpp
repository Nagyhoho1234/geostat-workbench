// gw/app/crs_tools.hpp — CRS text through PROJ (D47).
#include "gw/app/crs_tools.hpp"

#if defined(GW_APP_HAVE_GS_IO)
#include "sidecars.hpp"
#endif

#include <cctype>
#include <charconv>

namespace gw::app {
namespace {

std::string trim(std::string_view s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// "EPSG:23700", "epsg:23700", "23700" → 23700.
std::optional<int> epsg_code(const std::string& t) {
    std::string_view v = t;
    if (lower(t).rfind("epsg:", 0) == 0) v.remove_prefix(5);
    if (v.empty()) return std::nullopt;
    int code = 0;
    auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), code);
    if (ec != std::errc() || p != v.data() + v.size() || code <= 0) return std::nullopt;
    return code;
}

#if !defined(GW_APP_HAVE_GS_IO)
bool looks_like_wkt(const std::string& t) {
    const auto b = t.find('[');
    return b != std::string::npos && b > 0 && t.back() == ']';
}
#endif

Error bad_crs(const std::string& text, const std::string& why) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.app.bad_crs",
                         "not a coordinate reference system: '" + text.substr(0, 60) + "'" + (why.empty() ? "" : " (" + why + ")"));
}

#if defined(GW_APP_HAVE_GS_IO)
Crs from_sidecar(const gs::crs::SpatialReferenceSidecar& sc, std::string wkt) {
    Crs c;
    c.name = sc.name;
    if (sc.epsg) c.epsg = static_cast<int>(*sc.epsg);
    c.wkt = wkt.empty() ? (sc.crs_wkt2.empty() ? sc.crs_wkt1_esri : sc.crs_wkt2) : std::move(wkt);
    return c;
}
#endif

}  // namespace

bool crs_tools_available() noexcept {
#if defined(GW_APP_HAVE_GS_IO)
    return true;
#else
    return false;
#endif
}

Result<Crs> parse_crs(std::string_view text) {
    const std::string t = trim(text);
    if (t.empty() || lower(t) == "none") return Crs{};
    const auto code = epsg_code(t);
#if defined(GW_APP_HAVE_GS_IO)
    auto sc = code ? gs::crs::sidecar_from_epsg(*code) : gs::crs::parse_wkt(t);
    if (!sc) return bad_crs(t, sc.error().message);
    if (!sc->has_crs()) return bad_crs(t, {});
    Crs c = from_sidecar(*sc, {});
    if (code && !c.epsg) c.epsg = *code;
    return c;
#else
    if (code) return Crs{"", *code, ""};
    if (looks_like_wkt(t)) return Crs{"", std::nullopt, t};
    return bad_crs(t, "only EPSG:n and WKT are understood without PROJ");
#endif
}

Crs crs_from_wkt(std::string wkt) {
    const std::string t = trim(wkt);
    if (t.empty()) return {};
#if defined(GW_APP_HAVE_GS_IO)
    if (auto sc = gs::crs::parse_wkt(t); sc && sc->has_crs()) return from_sidecar(*sc, t);
#endif
    Crs c;
    c.wkt = t;
    return c;
}

bool crs_equivalent(const Crs& a, const Crs& b) {
    if (same_crs(a, b)) return true;
    if (a.empty() || b.empty()) return false;
#if defined(GW_APP_HAVE_GS_IO)
    const std::string wa = crs_export_wkt(a), wb = crs_export_wkt(b);
    if (!wa.empty() && !wb.empty()) return gs::crs::crs_equivalent(wa, wb);
#endif
    return false;
}

std::string crs_export_wkt(const Crs& c) {
    if (!c.wkt.empty()) return c.wkt;
    if (!c.epsg) return {};
#if defined(GW_APP_HAVE_GS_IO)
    if (auto sc = gs::crs::sidecar_from_epsg(*c.epsg); sc && sc->has_crs())
        return sc->crs_wkt2.empty() ? sc->crs_wkt1_esri : sc->crs_wkt2;
#endif
    return {};
}

}  // namespace gw::app
