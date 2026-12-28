// Variogram blocks of GSLIB .par files, four schema shapes (see par_variogram.hpp).
#include "gw/model/convention/par_variogram.hpp"

#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <utility>

namespace gw::convention::par {
namespace {

using nlohmann::json;

Error bad(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kInvalidModel, std::move(msg)); }

constexpr std::array<std::string_view, 4> kShapeNames = {"gslib3d-2line", "gslib2d-1line", "indicator-nested",
                                                         "coreg-fixed"};

// %.9g round-trips IEEE single precision, which is what GSLIB reads.
// std::to_chars is locale-independent (N-18: snprintf follows LC_NUMERIC).
std::string fmt(double v) {
    char buf[40];
    const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::general, 9);
    return std::string(buf, r.ptr);
}

std::string pad(std::string s, std::size_t width = 34) {
    if (s.size() < width) s.append(width - s.size(), ' ');
    else s.push_back(' ');
    return s;
}

// ---- JSON helpers ---------------------------------------------------------------------
Result<double> num(const json& obj, const std::string& key) {
    if (!obj.is_object() || !obj.contains(key)) return bad("missing field '" + key + "'");
    const auto& v = obj.at(key);
    if (v.is_number()) return v.get<double>();
    if (v.is_string()) {  // form values may arrive as text
        const auto s = v.get<std::string>();
        double d = 0;
        const auto r = std::from_chars(s.data(), s.data() + s.size(), d);
        if (r.ec == std::errc{} && r.ptr == s.data() + s.size()) return d;
    }
    return bad("field '" + key + "' is not a number");
}

Result<int> integer(const json& obj, const std::string& key) {
    auto d = num(obj, key);
    if (!d) return d.error();
    if (*d != std::floor(*d) || std::abs(*d) > 1e9) return bad("field '" + key + "' is not an integer");
    return static_cast<int>(*d);
}

json structure_values(const GslibStructure& s, Shape shape, const FieldNames& f) {
    json o = json::object();
    o[f.it] = s.it;
    o[f.cc] = s.cc;
    o[f.ang1] = s.ang1;
    if (shape == Shape::Gslib2d1Line) {
        o[f.aa] = s.aa_hmax;
        o[f.aa1] = s.aa_hmin;
        return o;
    }
    o[f.ang2] = s.ang2;
    o[f.ang3] = s.ang3;
    o[f.aa] = s.aa_hmax;
    o[f.aa1] = s.aa_hmin;
    o[f.aa2] = s.aa_vert;
    return o;
}

Result<GslibStructure> structure_from_values(const json& o, Shape shape, const FieldNames& f) {
    GslibStructure s;
    auto it = integer(o, f.it);
    if (!it) return it.error();
    s.it = *it;
    std::array<std::pair<const std::string*, double*>, 7> fields3 = {{{&f.cc, &s.cc},
                                                                      {&f.ang1, &s.ang1},
                                                                      {&f.ang2, &s.ang2},
                                                                      {&f.ang3, &s.ang3},
                                                                      {&f.aa, &s.aa_hmax},
                                                                      {&f.aa1, &s.aa_hmin},
                                                                      {&f.aa2, &s.aa_vert}}};
    for (auto [key, dst] : fields3) {
        const bool used = shape != Shape::Gslib2d1Line ||
                          (key != &f.ang2 && key != &f.ang3 && key != &f.aa2);
        if (!used) continue;
        auto v = num(o, *key);
        if (!v) return v.error();
        *dst = *v;
    }
    if (shape == Shape::Gslib2d1Line) s.aa_vert = s.aa_hmax;
    return s;
}

// ---- text helpers ---------------------------------------------------------------------
// The first n numbers of a list-directed line.
Result<std::vector<double>> numbers(std::span<const std::string> lines, std::size_t& pos, std::size_t n,
                                    std::string_view what) {
    if (pos >= lines.size()) return bad("unexpected end of file reading " + std::string(what));
    std::string line = lines[pos];
    for (char& c : line) {
        // N-45: CR (CRLF files), VT and FF separate like blanks too.
        if (c == ',' || c == '\t' || c == '\r' || c == '\v' || c == '\f') c = ' ';
        else if (c == 'd' || c == 'D') c = 'e';  // Fortran double exponent
    }
    std::vector<double> out;
    std::size_t i = 0;
    while (out.size() < n) {
        while (i < line.size() && line[i] == ' ') ++i;
        if (i >= line.size()) break;
        std::size_t j = i;
        while (j < line.size() && line[j] != ' ') ++j;
        const char* b = line.data() + i;
        const char* e = line.data() + j;
        if (*b == '+') ++b;
        double v = 0;
        const auto r = std::from_chars(b, e, v);
        if (r.ec != std::errc{} || r.ptr != e)
            return bad("line " + std::to_string(pos + 1) + ": expected " + std::to_string(n) + " numbers for " +
                       std::string(what));
        out.push_back(v);
        i = j;
    }
    if (out.size() < n)
        return bad("line " + std::to_string(pos + 1) + ": expected " + std::to_string(n) + " numbers for " +
                   std::string(what));
    ++pos;
    return out;
}

Result<int> as_int(double v, std::size_t line, std::string_view what) {
    if (v != std::floor(v) || std::abs(v) > 1e9)
        return bad("line " + std::to_string(line) + ": " + std::string(what) + " must be an integer");
    return static_cast<int>(v);
}

}  // namespace

std::string_view shape_name(Shape s) noexcept {
    const auto i = static_cast<std::size_t>(s);
    return i < kShapeNames.size() ? kShapeNames[i] : std::string_view{};
}

std::optional<Shape> shape_from_name(std::string_view n) noexcept {
    for (std::size_t i = 0; i < kShapeNames.size(); ++i)
        if (kShapeNames[i] == n) return static_cast<Shape>(i);
    return std::nullopt;
}

FieldNames FieldNames::gslib2d() {
    FieldNames f;
    f.ang1 = "ang";
    f.aa1 = "a2";
    return f;
}
FieldNames FieldNames::cokb3d_secondary() {
    FieldNames f;
    f.nst = "secNst";
    f.c0 = "secC0";
    f.structures = "secondaryStructures";
    return f;
}
FieldNames FieldNames::cokb3d_residual() {
    FieldNames f;
    f.nst = "residNst";
    f.c0 = "residC0";
    f.structures = "residualStructures";
    return f;
}

// ---- values ---------------------------------------------------------------------------
Result<json> to_values(const GslibModel& m, Shape shape, const FieldNames& f) {
    if (shape != Shape::Gslib3d2Line && shape != Shape::Gslib2d1Line)
        return bad("to_values(GslibModel) needs a single-block shape");
    json o = json::object();
    o[f.nst] = static_cast<int>(m.structures.size());
    o[f.c0] = m.c0;
    json arr = json::array();
    for (const auto& s : m.structures) arr.push_back(structure_values(s, shape, f));
    o[f.structures] = std::move(arr);
    return o;
}

Result<GslibModel> from_values(const json& o, Shape shape, const FieldNames& f) {
    if (shape != Shape::Gslib3d2Line && shape != Shape::Gslib2d1Line)
        return bad("from_values(GslibModel) needs a single-block shape");
    GslibModel m;
    auto nst = integer(o, f.nst);
    if (!nst) return nst.error();
    auto c0 = num(o, f.c0);
    if (!c0) return c0.error();
    m.c0 = *c0;
    if (!o.contains(f.structures) || !o.at(f.structures).is_array())
        return bad("missing repeat group '" + f.structures + "'");
    const auto& arr = o.at(f.structures);
    if (*nst < 0 || static_cast<std::size_t>(*nst) > arr.size())
        return bad("'" + f.nst + "' = " + std::to_string(*nst) + " but " + std::to_string(arr.size()) +
                   " structures are present");
    for (int i = 0; i < *nst; ++i) {
        auto s = structure_from_values(arr[static_cast<std::size_t>(i)], shape, f);
        if (!s) return s.error();
        m.structures.push_back(*s);
    }
    return m;
}

json to_values(const std::vector<GslibModel>& set, const FieldNames& f, std::string_view group) {
    json arr = json::array();
    for (const auto& m : set) arr.push_back(*to_values(m, Shape::Gslib3d2Line, f));
    json o = json::object();
    o[std::string(group)] = std::move(arr);
    return o;
}

Result<std::vector<GslibModel>> indicator_from_values(const json& o, const FieldNames& f, std::string_view group) {
    const std::string g(group);
    if (!o.is_object() || !o.contains(g) || !o.at(g).is_array()) return bad("missing repeat group '" + g + "'");
    std::vector<GslibModel> out;
    for (const auto& item : o.at(g)) {
        auto m = from_values(item, Shape::Gslib3d2Line, f);
        if (!m) return m.error();
        out.push_back(std::move(*m));
    }
    return out;
}

json to_values(const CoregFixed& c) {
    json o = *to_values(c.secondary, Shape::Gslib3d2Line, FieldNames::cokb3d_secondary());
    o.update(*to_values(c.residual, Shape::Gslib3d2Line, FieldNames::cokb3d_residual()));
    o["secI"] = c.sec_i;
    o["secJ"] = c.sec_j;
    o["residI"] = c.resid_i;
    o["residJ"] = c.resid_j;
    return o;
}

Result<CoregFixed> coreg_from_values(const json& o) {
    CoregFixed c;
    for (auto [key, dst] : std::array<std::pair<const char*, int*>, 4>{
             {{"secI", &c.sec_i}, {"secJ", &c.sec_j}, {"residI", &c.resid_i}, {"residJ", &c.resid_j}}}) {
        auto v = integer(o, key);
        if (!v) return v.error();
        *dst = *v;
    }
    auto s = from_values(o, Shape::Gslib3d2Line, FieldNames::cokb3d_secondary());
    if (!s) return s.error();
    auto r = from_values(o, Shape::Gslib3d2Line, FieldNames::cokb3d_residual());
    if (!r) return r.error();
    c.secondary = std::move(*s);
    c.residual = std::move(*r);
    return c;
}

// ---- text -----------------------------------------------------------------------------
std::vector<std::string> write_lines(const GslibModel& m, Shape shape) {
    std::vector<std::string> out;
    out.push_back(pad(std::to_string(m.structures.size()) + "  " + fmt(m.c0)) + "-nst, nugget effect");
    for (const auto& s : m.structures) {
        if (shape == Shape::Gslib2d1Line) {
            out.push_back(pad(std::to_string(s.it) + "  " + fmt(s.cc) + "  " + fmt(s.ang1) + "  " + fmt(s.aa_hmax) +
                              "  " + fmt(s.aa_hmin)) +
                          "-it, c, azm, a_max, a_min");
        } else {
            out.push_back(pad(std::to_string(s.it) + "  " + fmt(s.cc) + "  " + fmt(s.ang1) + "  " + fmt(s.ang2) +
                              "  " + fmt(s.ang3)) +
                          "-it, cc, ang1, ang2, ang3");
            out.push_back(pad("    " + fmt(s.aa_hmax) + "  " + fmt(s.aa_hmin) + "  " + fmt(s.aa_vert)) +
                          "-a_hmax, a_hmin, a_vert");
        }
    }
    return out;
}

std::vector<std::string> write_lines(const std::vector<GslibModel>& set) {
    std::vector<std::string> out;
    for (const auto& m : set) {
        auto block = write_lines(m, Shape::Gslib3d2Line);
        out.insert(out.end(), block.begin(), block.end());
    }
    return out;
}

std::vector<std::string> write_lines(const CoregFixed& c) {
    std::vector<std::string> out;
    out.push_back(pad(std::to_string(c.sec_i) + "  " + std::to_string(c.sec_j)) + "-semivariogram for i and j");
    auto a = write_lines(c.secondary, Shape::Gslib3d2Line);
    out.insert(out.end(), a.begin(), a.end());
    out.push_back(pad(std::to_string(c.resid_i) + "  " + std::to_string(c.resid_j)) + "-semivariogram for i and j");
    auto b = write_lines(c.residual, Shape::Gslib3d2Line);
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

Result<GslibModel> read_lines(std::span<const std::string> lines, std::size_t& pos, Shape shape) {
    if (shape != Shape::Gslib3d2Line && shape != Shape::Gslib2d1Line)
        return bad("read_lines(GslibModel) needs a single-block shape");
    std::size_t p = pos;
    auto head = numbers(lines, p, 2, "nst, c0");
    if (!head) return head.error();
    auto nst = as_int((*head)[0], p, "nst");
    if (!nst) return nst.error();
    if (*nst < 0) return bad("line " + std::to_string(p) + ": nst must be >= 0");
    GslibModel m;
    m.c0 = (*head)[1];
    for (int i = 0; i < *nst; ++i) {
        GslibStructure s;
        if (shape == Shape::Gslib2d1Line) {
            auto v = numbers(lines, p, 5, "it, cc, ang, aa, a2");
            if (!v) return v.error();
            auto it = as_int((*v)[0], p, "it");
            if (!it) return it.error();
            s.it = *it;
            s.cc = (*v)[1];
            s.ang1 = (*v)[2];
            s.aa_hmax = (*v)[3];
            s.aa_hmin = (*v)[4];
            s.aa_vert = s.aa_hmax;
        } else {
            auto v = numbers(lines, p, 5, "it, cc, ang1, ang2, ang3");
            if (!v) return v.error();
            auto it = as_int((*v)[0], p, "it");
            if (!it) return it.error();
            s.it = *it;
            s.cc = (*v)[1];
            s.ang1 = (*v)[2];
            s.ang2 = (*v)[3];
            s.ang3 = (*v)[4];
            auto a = numbers(lines, p, 3, "aa, aa1, aa2");
            if (!a) return a.error();
            s.aa_hmax = (*a)[0];
            s.aa_hmin = (*a)[1];
            s.aa_vert = (*a)[2];
        }
        m.structures.push_back(s);
    }
    pos = p;
    return m;
}

Result<std::vector<GslibModel>> read_indicator_lines(std::span<const std::string> lines, std::size_t& pos,
                                                     std::size_t ncut) {
    std::size_t p = pos;
    std::vector<GslibModel> out;
    for (std::size_t k = 0; k < ncut; ++k) {
        auto m = read_lines(lines, p, Shape::Gslib3d2Line);
        if (!m) return m.error();
        out.push_back(std::move(*m));
    }
    pos = p;
    return out;
}

Result<CoregFixed> read_coreg_lines(std::span<const std::string> lines, std::size_t& pos) {
    std::size_t p = pos;
    CoregFixed c;
    for (int block = 0; block < 2; ++block) {
        auto ij = numbers(lines, p, 2, "i, j");
        if (!ij) return ij.error();
        auto i = as_int((*ij)[0], p, "i");
        if (!i) return i.error();
        auto j = as_int((*ij)[1], p, "j");
        if (!j) return j.error();
        auto m = read_lines(lines, p, Shape::Gslib3d2Line);
        if (!m) return m.error();
        if (block == 0) {
            c.sec_i = *i;
            c.sec_j = *j;
            c.secondary = std::move(*m);
        } else {
            c.resid_i = *i;
            c.resid_j = *j;
            c.residual = std::move(*m);
        }
    }
    pos = p;
    return c;
}

}  // namespace gw::convention::par
