// gw/model/crs.hpp — coordinate reference system label (D47).
#include "gw/model/crs.hpp"

#include <cctype>

namespace gw {
namespace {

std::string squash(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool space = false;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            space = !out.empty();
            continue;
        }
        if (space) out.push_back(' ');
        space = false;
        out.push_back(c);
    }
    return out;
}

}  // namespace

std::string Crs::label() const {
    if (empty()) return "none";
    const std::string code = epsg ? "EPSG:" + std::to_string(*epsg) : std::string();
    if (!name.empty()) return code.empty() ? name : name + " (" + code + ")";
    return code.empty() ? std::string("(unnamed CRS)") : code;
}

bool same_crs(const Crs& a, const Crs& b) {
    if (a.empty() || b.empty()) return a.empty() && b.empty();
    if (a.epsg && b.epsg) return *a.epsg == *b.epsg;
    if (!a.wkt.empty() && !b.wkt.empty()) return squash(a.wkt) == squash(b.wkt);
    return false;
}

}  // namespace gw
