// json_codec.cpp — JSON image of every object value (docs/gwproj-v1.md §3).
#include "json_codec.hpp"
#include "gw/model/utf8_path.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <utility>

namespace gw::codec {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

[[noreturn]] void fail(const std::string& what) { throw DecodeError(what); }

template <class E, std::size_t N>
std::string_view enum_name(const std::array<std::string_view, N>& names, E v) {
    const auto i = static_cast<std::size_t>(v);
    return i < N ? names[i] : std::string_view{};
}
template <class E, std::size_t N>
E enum_from(const std::array<std::string_view, N>& names, std::string_view s, const char* what) {
    for (std::size_t i = 0; i < N; ++i)
        if (names[i] == s) return static_cast<E>(i);
    fail(std::string("unknown ") + what + " '" + std::string(s) + "'");
}

constexpr std::array<std::string_view, 7> kRoleNames = {"x", "y", "z", "variable", "weight", "secondary", "other"};
constexpr std::array<std::string_view, 10> kEstimatorNames = {
    "semivariogram",     "cross_semivariogram", "covariance", "correlogram", "general_relative",
    "pairwise_relative", "logarithmic",         "madogram",   "indicator",   "standardized_semivariogram"};
constexpr std::array<std::string_view, 5> kEngineNames = {"polar_grid", "directional", "gslib_gamv", "gslib_gam",
                                                          "gridded"};
constexpr std::array<std::string_view, 3> kBinLayoutNames = {"centred_on_multiples", "half_open_from_zero",
                                                             "grid_steps"};
static_assert(kBinLayoutNames[0] == bin_layout_name(BinLayout::CentredOnMultiples) &&
              kBinLayoutNames[1] == bin_layout_name(BinLayout::HalfOpenFromZero) &&
              kBinLayoutNames[2] == bin_layout_name(BinLayout::GridSteps));
constexpr std::array<std::string_view, 2> kTransformKindNames = {"normal_score", "log"};
constexpr std::array<std::string_view, 3> kDeclusMethodNames = {"cell", "polygon", "gslib_declus"};
constexpr std::array<std::string_view, 6> kRunStateNames = {"pending",   "running",   "succeeded",
                                                            "failed",    "cancelled", "interrupted"};
constexpr std::array<std::string_view, 2> kBackendNames = {"native", "gslib"};

std::string get_str(const json& obj, std::string_view key, std::string fallback = {}) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return fallback;
    if (!it->is_string()) fail("'" + std::string(key) + "' is not a string");
    return it->get<std::string>();
}
std::optional<std::string> get_opt_str(const json& obj, std::string_view key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return std::nullopt;
    if (!it->is_string()) fail("'" + std::string(key) + "' is not a string");
    return it->get<std::string>();
}
template <class I>
I get_int(const json& obj, std::string_view key, I fallback) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return fallback;
    if (!it->is_number_integer()) fail("'" + std::string(key) + "' is not an integer");
    return it->get<I>();
}
bool get_bool(const json& obj, std::string_view key, bool fallback) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return fallback;
    if (!it->is_boolean()) fail("'" + std::string(key) + "' is not a boolean");
    return it->get<bool>();
}

json nums(const std::vector<double>& v) {
    json a = json::array();
    for (double d : v) a.push_back(num(d));
    return a;
}
std::vector<double> get_nums(const json& obj, std::string_view key) {
    std::vector<double> out;
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return out;
    if (!it->is_array()) fail("'" + std::string(key) + "' is not an array");
    out.reserve(it->size());
    for (const auto& e : *it) out.push_back(get_num(e));
    return out;
}
template <class I>
std::vector<I> get_ints(const json& obj, std::string_view key) {
    std::vector<I> out;
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return out;
    if (!it->is_array()) fail("'" + std::string(key) + "' is not an array");
    for (const auto& e : *it) {
        if (!e.is_number_integer()) fail("'" + std::string(key) + "' holds a non-integer");
        out.push_back(e.get<I>());
    }
    return out;
}
json strs(const std::vector<std::string>& v) { return json(v); }
std::vector<std::string> get_strs(const json& obj, std::string_view key) {
    std::vector<std::string> out;
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return out;
    if (!it->is_array()) fail("'" + std::string(key) + "' is not an array");
    for (const auto& e : *it) {
        if (!e.is_string()) fail("'" + std::string(key) + "' holds a non-string");
        out.push_back(e.get<std::string>());
    }
    return out;
}
json ids(const std::vector<ObjectId>& v) {
    json a = json::array();
    for (const auto& id : v) a.push_back(id.to_string());
    return a;
}
std::vector<ObjectId> get_ids(const json& obj, std::string_view key) {
    std::vector<ObjectId> out;
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return out;
    if (!it->is_array()) fail("'" + std::string(key) + "' is not an array");
    for (const auto& e : *it) out.push_back(get_id(e));
    return out;
}
template <class T>
json opt_ref(const std::optional<Ref<T>>& r) {
    return r ? id_json(r->id) : json(nullptr);
}
template <class T>
std::optional<Ref<T>> get_opt_ref(const json& obj, std::string_view key) {
    auto it = obj.find(key);
    if (it == obj.end()) return std::nullopt;
    auto id = get_opt_id(*it);
    if (!id) return std::nullopt;
    return Ref<T>{*id};
}

// ---- experimental ----------------------------------------------------------------------
json encode_direction(const Direction3& d) {
    return json{{"azimuth", num(d.azimuth)}, {"az_tol", num(d.az_tol)}, {"bandh", num(d.bandh)},
                {"dip", num(d.dip)},         {"dip_tol", num(d.dip_tol)}, {"bandv", num(d.bandv)}};
}
Direction3 decode_direction(const json& j) {
    Direction3 d;
    d.azimuth = get_num(j, "azimuth", d.azimuth);
    d.az_tol = get_num(j, "az_tol", d.az_tol);
    d.bandh = get_num(j, "bandh", d.bandh);
    d.dip = get_num(j, "dip", d.dip);
    d.dip_tol = get_num(j, "dip_tol", d.dip_tol);
    d.bandv = get_num(j, "bandv", d.bandv);
    return d;
}
json encode_experimental(const ExperimentalVariogram& ev) {
    json curves = json::array();
    for (const auto& c : ev.curves) {
        json lags = json::array();
        for (const auto& l : c.lags)
            lags.push_back(json{{"lag_center", num(l.lag_center)},
                                {"mean_distance", num(l.mean_distance)},
                                {"pairs", l.pairs},
                                {"weight_sum", num(l.weight_sum)},
                                {"value", num(l.value)},
                                {"head_mean", num(l.head_mean)},
                                {"tail_mean", num(l.tail_mean)},
                                {"head_var", num(l.head_var)},
                                {"tail_var", num(l.tail_var)}});
        json cj{{"dir", encode_direction(c.dir)},
                {"est", estimator_name(c.est)},
                {"head", c.head},
                {"tail", c.tail},
                {"cutoff", num(c.cutoff)},
                {"lags", std::move(lags)}};
        if (c.categorical) cj["categorical"] = true;
        curves.push_back(std::move(cj));
    }
    return json{{"engine", enum_name(kEngineNames, ev.engine)},
                {"curves", std::move(curves)},
                {"lag_spacing", num(ev.lag_spacing)},
                {"lag_tol", num(ev.lag_tol)},
                {"nlags", ev.nlags},
                {"bin_layout", enum_name(kBinLayoutNames, ev.bin_layout)},
                {"standardized", ev.standardized}};
}
ExperimentalVariogram decode_experimental(const json& j) {
    ExperimentalVariogram ev;
    ev.engine = enum_from<ExperimentalVariogram::Engine>(kEngineNames, get_str(j, "engine", "directional"), "engine");
    ev.lag_spacing = get_num(j, "lag_spacing", 0.0);
    ev.lag_tol = get_num(j, "lag_tol", 0.0);
    ev.nlags = get_int<int>(j, "nlags", 0);
    // Saved before bin_layout / standardized were stored: the engine's layout, not standardised.
    if (auto bl = get_opt_str(j, "bin_layout"))
        ev.bin_layout = enum_from<BinLayout>(kBinLayoutNames, *bl, "bin layout");
    else
        ev.bin_layout = default_bin_layout(ev.engine);
    ev.standardized = get_bool(j, "standardized", false);
    if (auto it = j.find("curves"); it != j.end() && it->is_array()) {
        for (const auto& cj : *it) {
            DirectionalCurve c;
            if (auto d = cj.find("dir"); d != cj.end()) c.dir = decode_direction(*d);
            c.est = estimator_from(get_str(cj, "est", "semivariogram"));
            c.head = get_str(cj, "head");
            c.tail = get_str(cj, "tail");
            c.cutoff = get_num(cj, "cutoff", 0.0);
            c.categorical = get_bool(cj, "categorical", false);
            if (auto lit = cj.find("lags"); lit != cj.end() && lit->is_array()) {
                for (const auto& lj : *lit) {
                    LagBin l;
                    l.lag_center = get_num(lj, "lag_center", 0.0);
                    l.mean_distance = get_num(lj, "mean_distance", 0.0);
                    l.pairs = get_int<std::int64_t>(lj, "pairs", 0);
                    l.weight_sum = get_num(lj, "weight_sum", 0.0);
                    l.value = get_num(lj, "value", 0.0);
                    l.head_mean = get_num(lj, "head_mean", 0.0);
                    l.tail_mean = get_num(lj, "tail_mean", 0.0);
                    l.head_var = get_num(lj, "head_var", 0.0);
                    l.tail_var = get_num(lj, "tail_var", 0.0);
                    c.lags.push_back(l);
                }
            }
            ev.curves.push_back(std::move(c));
        }
    }
    return ev;
}

// ---- models -------------------------------------------------------------------------------
json encode_structure(const Structure& s) {
    return json{{"type", structure_type_name(s.type)},
                {"sill", num(s.sill)},
                {"length", num(s.length)},
                {"power", num(s.power)},
                {"aniso", json{{"azimuth", num(s.aniso.azimuth)},
                               {"dip", num(s.aniso.dip)},
                               {"plunge", num(s.aniso.plunge)},
                               {"anis1", num(s.aniso.anis1)},
                               {"anis2", num(s.aniso.anis2)}}}};
}
Structure decode_structure(const json& j) {
    Structure s;
    const std::string t = get_str(j, "type", "spherical");
    auto st = structure_type_from_name(t);
    if (!st) fail("unknown structure type '" + t + "'");
    s.type = *st;
    s.sill = get_num(j, "sill", s.sill);
    s.length = get_num(j, "length", s.length);
    s.power = get_num(j, "power", s.power);
    if (auto a = j.find("aniso"); a != j.end() && a->is_object()) {
        s.aniso.azimuth = get_num(*a, "azimuth", 0.0);
        s.aniso.dip = get_num(*a, "dip", 0.0);
        s.aniso.plunge = get_num(*a, "plunge", 0.0);
        s.aniso.anis1 = get_num(*a, "anis1", 1.0);
        s.aniso.anis2 = get_num(*a, "anis2", 1.0);
    }
    return s;
}

json encode_transform_table(const TransformTable& t) {
    json table = json::array();
    for (const auto& [z, y] : t.table) table.push_back(json::array({num(z), num(y)}));
    return json{{"kind", enum_name(kTransformKindNames, t.kind)},
                {"source_variable", t.source_variable},
                {"weight_set", t.weight_set ? json(*t.weight_set) : json(nullptr)},
                {"table", std::move(table)},
                {"lower", json{{"option", t.lower.option}, {"param", num(t.lower.param)}}},
                {"upper", json{{"option", t.upper.option}, {"param", num(t.upper.param)}}},
                {"zmin", num(t.zmin)},
                {"zmax", num(t.zmax)}};
}
TransformTable decode_transform_table(const json& j) {
    TransformTable t;
    t.kind = enum_from<TransformTable::Kind>(kTransformKindNames, get_str(j, "kind", "normal_score"), "transform kind");
    t.source_variable = get_str(j, "source_variable");
    t.weight_set = get_opt_str(j, "weight_set");
    if (auto it = j.find("table"); it != j.end() && it->is_array())
        for (const auto& p : *it) {
            if (!p.is_array() || p.size() != 2) fail("transform table entry is not a pair");
            t.table.emplace_back(get_num(p[0]), get_num(p[1]));
        }
    auto tail = [&](const char* key, TransformTable::Tail& out) {
        if (auto it = j.find(key); it != j.end() && it->is_object()) {
            out.option = get_int<int>(*it, "option", out.option);
            out.param = get_num(*it, "param", out.param);
        }
    };
    tail("lower", t.lower);
    tail("upper", t.upper);
    t.zmin = get_num(j, "zmin", 0.0);
    t.zmax = get_num(j, "zmax", 0.0);
    return t;
}

json encode_parameter_set(const ParameterSet& ps) {
    json ov = json::object();
    for (const auto& [k, v] : ps.overrides) ov[k] = v;
    return json{{"operation", ps.operation},
                {"values", ps.values},
                {"overrides", std::move(ov)},
                {"last_run", ps.last_run ? id_json(*ps.last_run) : json(nullptr)}};
}
ParameterSet decode_parameter_set(const json& j) {
    ParameterSet ps;
    ps.operation = get_str(j, "operation");
    if (auto it = j.find("values"); it != j.end() && !it->is_null()) ps.values = *it;
    if (auto it = j.find("overrides"); it != j.end() && it->is_object())
        for (auto o = it->begin(); o != it->end(); ++o) ps.overrides[o.key()] = o.value();
    if (auto it = j.find("last_run"); it != j.end()) ps.last_run = get_opt_id(*it);
    return ps;
}

json encode_quantile_rows(const std::vector<std::vector<double>>& rows) {
    json a = json::array();
    for (const auto& r : rows) a.push_back(nums(r));
    return a;
}
std::vector<std::vector<double>> get_quantile_rows(const json& obj, std::string_view key) {
    std::vector<std::vector<double>> out;
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return out;
    if (!it->is_array()) fail("'" + std::string(key) + "' is not an array");
    for (const auto& r : *it) {
        std::vector<double> row;
        if (!r.is_array()) fail("'" + std::string(key) + "' row is not an array");
        for (const auto& v : r) row.push_back(get_num(v));
        out.push_back(std::move(row));
    }
    return out;
}

// ---- time helpers ------------------------------------------------------------------------
constexpr int fraction_digits() {
    using P = std::chrono::system_clock::period;
    static_assert(P::num == 1, "system_clock period must be 1/10^k seconds");
    int d = 0;
    for (auto den = P::den; den > 1; den /= 10) ++d;
    return d;
}

}  // namespace

// ---- scalars -----------------------------------------------------------------------------
json num(double v) { return std::isfinite(v) ? json(v) : json(nullptr); }

double get_num(const json& j) {
    if (j.is_null()) return kNaN;
    if (!j.is_number()) fail("expected a number");
    return j.get<double>();
}
double get_num(const json& obj, std::string_view key, double fallback) {
    auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    return get_num(*it);
}
json id_json(const ObjectId& id) { return id.is_null() ? json(nullptr) : json(id.to_string()); }
ObjectId get_id(const json& j) {
    if (j.is_null()) return {};
    if (!j.is_string()) fail("object id is not a string");
    auto id = ObjectId::parse(j.get<std::string>());
    if (!id) fail("malformed object id '" + j.get<std::string>() + "'");
    return *id;
}
std::optional<ObjectId> get_opt_id(const json& j) {
    if (j.is_null()) return std::nullopt;
    return get_id(j);
}
const json& at(const json& obj, std::string_view key) {
    if (!obj.is_object()) fail("expected a JSON object");
    auto it = obj.find(key);
    if (it == obj.end()) fail("missing key '" + std::string(key) + "'");
    return *it;
}

std::string_view column_role_name(ColumnRole r) { return enum_name(kRoleNames, r); }
ColumnRole column_role_from(std::string_view s) { return enum_from<ColumnRole>(kRoleNames, s, "column role"); }
std::string_view estimator_name(Estimator e) { return enum_name(kEstimatorNames, e); }
Estimator estimator_from(std::string_view s) { return enum_from<Estimator>(kEstimatorNames, s, "estimator"); }
RunRecord::State run_state_from(std::string_view s) {
    return enum_from<RunRecord::State>(kRunStateNames, s, "run state");
}
RunRecord::Backend backend_from(std::string_view s) {
    return enum_from<RunRecord::Backend>(kBackendNames, s, "backend");
}

// ---- composite ------------------------------------------------------------------------------
json encode_griddef(const GridDef& g) {
    return json{{"nx", g.nx},     {"ny", g.ny},     {"nz", g.nz},     {"xmn", num(g.xmn)},
                {"ymn", num(g.ymn)}, {"zmn", num(g.zmn)}, {"xsiz", num(g.xsiz)}, {"ysiz", num(g.ysiz)},
                {"zsiz", num(g.zsiz)}, {"azimuth", num(g.azimuth)}};
}
GridDef decode_griddef(const json& j) {
    if (!j.is_object()) fail("grid definition is not an object");
    GridDef g;
    g.nx = get_int<std::int64_t>(j, "nx", 1);
    g.ny = get_int<std::int64_t>(j, "ny", 1);
    g.nz = get_int<std::int64_t>(j, "nz", 1);
    g.xmn = get_num(j, "xmn", 0.0);
    g.ymn = get_num(j, "ymn", 0.0);
    g.zmn = get_num(j, "zmn", 0.0);
    g.xsiz = get_num(j, "xsiz", 1.0);
    g.ysiz = get_num(j, "ysiz", 1.0);
    g.zsiz = get_num(j, "zsiz", 1.0);
    g.azimuth = get_num(j, "azimuth", 0.0);
    if (g.nx < 1 || g.ny < 1 || g.nz < 1) fail("grid sizes must be >= 1");
    if (g.nx > GridDef::kMaxCells / g.ny || g.nx * g.ny > GridDef::kMaxCells / g.nz)   // N-21
        fail("grid has too many cells");
    return g;
}

json encode_variogram_model(const VariogramModel& m) {
    json st = json::array();
    for (const auto& s : m.structures) st.push_back(encode_structure(s));
    return json{{"nugget_error", num(m.nugget_error)},
                {"nugget_micro", num(m.nugget_micro)},
                {"structures", std::move(st)},
                {"vertical_defined", m.vertical_defined},
                {"notes", m.notes}};
}
VariogramModel decode_variogram_model(const json& j) {
    if (!j.is_object()) fail("variogram model is not an object");
    VariogramModel m;
    m.nugget_error = get_num(j, "nugget_error", 0.0);
    m.nugget_micro = get_num(j, "nugget_micro", 0.0);
    if (auto it = j.find("structures"); it != j.end() && it->is_array())
        for (const auto& s : *it) m.structures.push_back(decode_structure(s));
    m.vertical_defined = get_bool(j, "vertical_defined", true);
    m.notes = get_str(j, "notes");
    return m;
}

// ---- coregionalization (schema 2, leftovers round item 3) ----------------------------------
namespace {
json encode_matrix(const std::vector<std::vector<double>>& b) {
    json rows = json::array();
    for (const auto& row : b) rows.push_back(nums(row));
    return rows;
}
std::vector<std::vector<double>> decode_matrix(const json& j, std::size_t n, const char* what) {
    if (!j.is_array() || j.size() != n) fail(std::string(what) + " is not an n×n matrix");
    std::vector<std::vector<double>> b;
    for (const auto& row : j) {
        if (!row.is_array() || row.size() != n) fail(std::string(what) + " is not an n×n matrix");
        std::vector<double> r;
        for (const auto& v : row) r.push_back(get_num(v));
        b.push_back(std::move(r));
    }
    return b;
}
// Version-1 payload: {"variables", "models": rows of variogram models}.
CoregionalizationModel decode_coregionalization_v1(const json& j) {
    CoregionalizationModel c;
    c.variables = get_strs(j, "variables");
    if (auto it = j.find("models"); it != j.end() && it->is_array())
        for (const auto& row : *it) {
            std::vector<VariogramModel> r;
            for (const auto& m : row) r.push_back(decode_variogram_model(m));
            c.models.push_back(std::move(r));
        }
    return c;
}
}  // namespace

json encode_coregionalization(const CoregionalizationModel& c) {
    auto mats = c.matrices();
    if (!mats) {
        // Not an LMC layout (cannot be grouped): kept member by member as in version 1.
        json rows = json::array();
        for (const auto& row : c.models) {
            json r = json::array();
            for (const auto& m : row) r.push_back(encode_variogram_model(m));
            rows.push_back(std::move(r));
        }
        return json{{"variables", strs(c.variables)}, {"models", std::move(rows)}, {"notes", c.notes}};
    }
    // Member notes of a version-1 object are kept in the model's notes.
    std::string notes = c.notes;
    if (notes.empty())
        for (const auto& row : c.models)
            for (const auto& m : row)
                if (!m.notes.empty() && notes.find(m.notes) == std::string::npos)
                    notes += (notes.empty() ? "" : "; ") + m.notes;
    json basic = json::array();
    json sills = json::array();
    for (std::size_t k = 0; k < mats->basic.size(); ++k) {
        json s = encode_structure(mats->basic[k]);
        s.erase("sill");
        basic.push_back(std::move(s));
        sills.push_back(encode_matrix(mats->sills[k]));
    }
    return json{{"variables", strs(c.variables)},
                {"structures", std::move(basic)},
                {"sills", std::move(sills)},
                {"nugget_micro", encode_matrix(mats->nugget_micro)},
                {"nugget_error", encode_matrix(mats->nugget_error)},
                {"vertical_defined", mats->vertical_defined},
                {"notes", notes}};
}

CoregionalizationModel decode_coregionalization(const json& j) {
    if (!j.contains("sills")) {   // version-1 layout (also written for a non-LMC layout)
        CoregionalizationModel c = decode_coregionalization_v1(j);
        c.notes = get_str(j, "notes");
        return c;
    }
    const auto vars = get_strs(j, "variables");
    const std::size_t n = vars.size();
    LmcMatrices m;
    m.nugget_micro = decode_matrix(at(j, "nugget_micro"), n, "nugget_micro");
    m.nugget_error = decode_matrix(at(j, "nugget_error"), n, "nugget_error");
    const auto& st = at(j, "structures");
    const auto& sl = at(j, "sills");
    if (!st.is_array() || !sl.is_array() || st.size() != sl.size())
        fail("'structures' and 'sills' differ in size");
    for (std::size_t k = 0; k < st.size(); ++k) {
        m.basic.push_back(decode_structure(st[k]));
        m.sills.push_back(decode_matrix(sl[k], n, "sills"));
    }
    m.vertical_defined = get_bool(j, "vertical_defined", true);
    CoregionalizationModel c = CoregionalizationModel::from_matrices(vars, m);
    c.notes = get_str(j, "notes");
    return c;
}

json migrate_coregionalization_v1(const json& v1) {
    if (!v1.is_object()) return v1;
    try {
        return encode_coregionalization(decode_coregionalization_v1(v1));
    } catch (const DecodeError&) {
        return v1;   // decoded (and refused) by the version-2 reader with its message
    }
}

json encode_run_record(const RunRecord& r) {
    return json{{"operation", r.operation},
                {"backend", enum_name(kBackendNames, r.backend)},
                {"backend_version", r.backend_version},
                {"parameter_set", r.parameter_set ? id_json(*r.parameter_set) : json(nullptr)},
                {"parameters", r.parameters},
                {"par_text", r.par_text},
                {"bindings", r.bindings},
                {"notes", strs(r.notes)},
                {"seeds", r.seeds},
                {"workdir", generic_utf8_of(r.workdir)},
                {"state", enum_name(kRunStateNames, r.state)},
                {"exit_code", r.exit_code},
                {"outputs", ids(r.outputs)},
                {"log_tail", r.log_tail},
                {"started", format_time(r.started)},
                {"finished", format_time(r.finished)}};
}
RunRecord decode_run_record(const json& j) {
    if (!j.is_object()) fail("run record is not an object");
    RunRecord r;
    r.operation = get_str(j, "operation");
    r.backend = backend_from(get_str(j, "backend", "native"));
    r.backend_version = get_str(j, "backend_version");
    if (auto it = j.find("parameter_set"); it != j.end()) r.parameter_set = get_opt_id(*it);
    if (auto it = j.find("parameters"); it != j.end() && !it->is_null()) r.parameters = *it;
    r.par_text = get_str(j, "par_text");
    if (auto it = j.find("bindings"); it != j.end() && !it->is_null()) r.bindings = *it;
    r.notes = get_strs(j, "notes");
    r.seeds = get_ints<std::int64_t>(j, "seeds");
    r.workdir = path_from_utf8(get_str(j, "workdir"));
    r.state = run_state_from(get_str(j, "state", "pending"));
    r.exit_code = get_int<int>(j, "exit_code", 0);
    r.outputs = get_ids(j, "outputs");
    r.log_tail = get_str(j, "log_tail");
    if (auto s = get_opt_str(j, "started")) r.started = parse_time(*s);
    if (auto s = get_opt_str(j, "finished")) r.finished = parse_time(*s);
    return r;
}

json encode_crs(const Crs& c) {
    if (c.empty()) return nullptr;
    return json{{"name", c.name}, {"epsg", c.epsg ? json(*c.epsg) : json(nullptr)}, {"wkt", c.wkt}};
}

Crs decode_crs(const json& j) {
    Crs c;
    if (!j.is_object()) return c;
    c.name = get_str(j, "name");
    c.wkt = get_str(j, "wkt");
    if (auto it = j.find("epsg"); it != j.end() && it->is_number_integer()) c.epsg = it->get<int>();
    return c;
}

json encode_dataset_meta(const Dataset& ds) {
    json cols = json::array();
    for (const auto& c : ds.columns) cols.push_back(c.name);
    json roles = json::object();
    for (const auto& [role, idx] : ds.roles) roles[std::string(column_role_name(role))] = idx;
    json weights = json::array();
    for (const auto& w : ds.weights)
        weights.push_back(json{{"name", w.name},
                               {"w", nums(w.w)},
                               {"producer", w.producer ? id_json(*w.producer) : json(nullptr)}});
    json transforms = json::array();
    for (const auto& t : ds.transforms) transforms.push_back(t.id.to_string());
    json shift = nullptr;
    if (ds.origin_shift) shift = json::array({num((*ds.origin_shift)[0]), num((*ds.origin_shift)[1]), num((*ds.origin_shift)[2])});
    return json{{"name", ds.name},     {"columns", std::move(cols)},           {"roles", std::move(roles)},
                {"weights", std::move(weights)}, {"transforms", std::move(transforms)}, {"origin_shift", std::move(shift)},
                {"crs", encode_crs(ds.crs)}};
}

void decode_dataset_meta(const json& j, Dataset& ds) {
    if (!j.is_object()) fail("dataset payload is not an object");
    ds.name = get_str(j, "name");
    const auto ncol = ds.columns.size();
    const auto nrow = ds.row_count();
    ds.roles.clear();
    if (auto it = j.find("roles"); it != j.end() && it->is_object())
        for (auto r = it->begin(); r != it->end(); ++r) {
            std::vector<std::size_t> idx;
            for (const auto& v : r.value()) {
                if (!v.is_number_unsigned() && !v.is_number_integer()) fail("role index is not an integer");
                const auto i = v.get<std::size_t>();
                if (i >= ncol) fail("role index out of range");
                idx.push_back(i);
            }
            ds.roles[column_role_from(r.key())] = std::move(idx);
        }
    ds.weights.clear();
    if (auto it = j.find("weights"); it != j.end() && it->is_array())
        for (const auto& wj : *it) {
            WeightSet w;
            w.name = get_str(wj, "name");
            w.w = get_nums(wj, "w");
            if (w.w.size() != nrow) fail("weight set '" + w.name + "' length differs from row count");
            if (auto p = wj.find("producer"); p != wj.end()) w.producer = get_opt_id(*p);
            ds.weights.push_back(std::move(w));
        }
    ds.transforms.clear();
    for (const auto& id : get_ids(j, "transforms")) ds.transforms.push_back(Ref<TransformTable>{id});
    ds.origin_shift.reset();
    if (auto it = j.find("origin_shift"); it != j.end() && it->is_array()) {
        if (it->size() != 3) fail("origin_shift must have 3 values");
        ds.origin_shift = std::array<double, 3>{get_num((*it)[0]), get_num((*it)[1]), get_num((*it)[2])};
    }
    ds.crs = {};
    if (auto it = j.find("crs"); it != j.end()) ds.crs = decode_crs(*it);
}

json encode_active(const ActiveSelection& a) {
    return json{{"dataset", opt_ref(a.dataset)},
                {"variables", strs(a.variables)},
                {"weight_set", a.weight_set ? json(*a.weight_set) : json(nullptr)},
                {"model", opt_ref(a.model)},
                {"indicator_models", opt_ref(a.indicator_models)},
                {"coregionalization", opt_ref(a.coregionalization)},
                {"grid", opt_ref(a.grid)},
                {"transform", opt_ref(a.transform)}};
}
ActiveSelection decode_active(const json& j) {
    ActiveSelection a;
    if (!j.is_object()) return a;
    a.dataset = get_opt_ref<Dataset>(j, "dataset");
    a.variables = get_strs(j, "variables");
    a.weight_set = get_opt_str(j, "weight_set");
    a.model = get_opt_ref<VariogramModel>(j, "model");
    a.indicator_models = get_opt_ref<IndicatorModelSet>(j, "indicator_models");
    a.coregionalization = get_opt_ref<CoregionalizationModel>(j, "coregionalization");
    a.grid = get_opt_ref<GridDef>(j, "grid");
    a.transform = get_opt_ref<TransformTable>(j, "transform");
    return a;
}

// ---- payloads ---------------------------------------------------------------------------------
json encode_payload(const ObjectId& id, const ObjectValue& v) {
    const std::string sid = id.to_string();
    return std::visit(
        [&](const auto& x) -> json {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, Dataset>) {
                json j = encode_dataset_meta(x);
                j["columns_file"] = "data/" + sid + ".gwcol";
                return j;
            } else if constexpr (std::is_same_v<T, VariogramModel>) {
                return encode_variogram_model(x);
            } else if constexpr (std::is_same_v<T, IndicatorModelSet>) {
                json models = json::array();
                for (const auto& m : x.models) models.push_back(encode_variogram_model(m));
                return json{{"cutoffs", nums(x.cutoffs)}, {"models", std::move(models)}, {"median_ik", x.median_ik}};
            } else if constexpr (std::is_same_v<T, CoregionalizationModel>) {
                return encode_coregionalization(x);
            } else if constexpr (std::is_same_v<T, ExperimentalVariogram>) {
                return encode_experimental(x);
            } else if constexpr (std::is_same_v<T, VariogramMap>) {
                return json{{"lag_grid", encode_griddef(x.lag_grid)},
                            {"est", estimator_name(x.est)},
                            {"standardized", x.standardized},
                            {"lag_spacing", num(x.lag_spacing)},
                            {"nlags", x.nlags},
                            {"head", x.head},
                            {"tail", x.tail},
                            {"values", nums(x.values)},
                            {"pairs", x.pairs}};
            } else if constexpr (std::is_same_v<T, GridDef>) {
                return encode_griddef(x);
            } else if constexpr (std::is_same_v<T, Grid>) {
                json g{{"grid", encode_griddef(x.def)},
                       {"band_names", strs(x.band_names)},
                       {"file", "grids/" + sid + ".gwgrid"}};
                // M3: informative copy; the .gwgrid header is what is read back.
                if (!x.band_notes.empty()) {
                    json notes = json::object();
                    for (const auto& [band, note] : x.band_notes) notes[band] = note;
                    g["band_notes"] = std::move(notes);
                }
                if (!x.crs.empty()) g["crs"] = encode_crs(x.crs);   // D47: informative copy too
                return g;
            } else if constexpr (std::is_same_v<T, GridStack>) {
                return json{{"grid", encode_griddef(x.def())},
                            {"nreal", x.realizations()},
                            {"file", "grids/" + sid + ".gwgrid"}};
            } else if constexpr (std::is_same_v<T, TransformTable>) {
                return encode_transform_table(x);
            } else if constexpr (std::is_same_v<T, DeclusterResult>) {
                return json{{"method", enum_name(kDeclusMethodNames, x.method)},
                            {"variable", x.variable},
                            {"weight_set", x.weight_set},
                            {"cell_sizes", nums(x.cell_sizes)},
                            {"declustered_means", nums(x.declustered_means)},
                            {"chosen_cell_size", num(x.chosen_cell_size)},
                            {"naive_mean", num(x.naive_mean)},
                            {"declustered_mean", num(x.declustered_mean)}};
            } else if constexpr (std::is_same_v<T, CrossValidation>) {
                return json{{"rows", x.rows},
                            {"true_value", nums(x.true_value)},
                            {"estimate", nums(x.estimate)},
                            {"variance", nums(x.variance)},
                            {"mean_error", num(x.mean_error)},
                            {"mean_squared_error", num(x.mean_squared_error)},
                            {"mean_standardized_squared_error", num(x.mean_standardized_squared_error)},
                            {"correlation", num(x.correlation)}};
            } else if constexpr (std::is_same_v<T, ReproductionCheck>) {
                json rv = json::array();
                for (const auto& e : x.realization_variograms) rv.push_back(encode_experimental(e));
                return json{{"data_variogram", encode_experimental(x.data_variogram)},
                            {"realization_variograms", std::move(rv)},
                            {"p05", encode_quantile_rows(x.p05)},
                            {"p50", encode_quantile_rows(x.p50)},
                            {"p95", encode_quantile_rows(x.p95)},
                            {"quantile_levels", nums(x.quantile_levels)},
                            {"data_quantiles", nums(x.data_quantiles)},
                            {"realization_quantiles", encode_quantile_rows(x.realization_quantiles)},
                            {"realizations", x.realizations}};
            } else if constexpr (std::is_same_v<T, ParameterSet>) {
                return encode_parameter_set(x);
            } else {
                static_assert(std::is_same_v<T, RunRecord>);
                return encode_run_record(x);
            }
        },
        v);
}

ObjectValue decode_inline_payload(ObjectKind kind, const json& j) {
    if (!j.is_object()) fail("payload is not an object");
    switch (kind) {
        case ObjectKind::VariogramModel: return decode_variogram_model(j);
        case ObjectKind::IndicatorModelSet: {
            IndicatorModelSet s;
            s.cutoffs = get_nums(j, "cutoffs");
            if (auto it = j.find("models"); it != j.end() && it->is_array())
                for (const auto& m : *it) s.models.push_back(decode_variogram_model(m));
            s.median_ik = get_bool(j, "median_ik", false);
            return s;
        }
        case ObjectKind::CoregionalizationModel: return decode_coregionalization(j);
        case ObjectKind::ExperimentalVariogram: return decode_experimental(j);
        case ObjectKind::VariogramMap: {
            VariogramMap m;
            m.lag_grid = decode_griddef(at(j, "lag_grid"));
            m.est = estimator_from(get_str(j, "est", "semivariogram"));
            m.standardized = get_bool(j, "standardized", false);
            m.lag_spacing = get_num(j, "lag_spacing", 0.0);
            m.nlags = get_int<int>(j, "nlags", 0);
            m.head = get_str(j, "head");
            m.tail = get_str(j, "tail");
            m.values = get_nums(j, "values");
            m.pairs = get_ints<std::int64_t>(j, "pairs");
            return m;
        }
        case ObjectKind::GridDef: return decode_griddef(j);
        case ObjectKind::TransformTable: return decode_transform_table(j);
        case ObjectKind::DeclusterResult: {
            DeclusterResult d;
            d.method = enum_from<DeclusterResult::Method>(kDeclusMethodNames, get_str(j, "method", "cell"), "method");
            d.variable = get_str(j, "variable");
            d.weight_set = get_str(j, "weight_set");
            d.cell_sizes = get_nums(j, "cell_sizes");
            d.declustered_means = get_nums(j, "declustered_means");
            d.chosen_cell_size = get_num(j, "chosen_cell_size", 0.0);
            d.naive_mean = get_num(j, "naive_mean", 0.0);
            d.declustered_mean = get_num(j, "declustered_mean", 0.0);
            return d;
        }
        case ObjectKind::CrossValidation: {
            CrossValidation c;
            c.rows = get_ints<std::size_t>(j, "rows");
            c.true_value = get_nums(j, "true_value");
            c.estimate = get_nums(j, "estimate");
            c.variance = get_nums(j, "variance");
            c.mean_error = get_num(j, "mean_error", 0.0);
            c.mean_squared_error = get_num(j, "mean_squared_error", 0.0);
            c.mean_standardized_squared_error = get_num(j, "mean_standardized_squared_error", 0.0);
            c.correlation = get_num(j, "correlation", 0.0);
            return c;
        }
        case ObjectKind::ReproductionCheck: {
            ReproductionCheck r;
            if (auto it = j.find("data_variogram"); it != j.end() && it->is_object())
                r.data_variogram = decode_experimental(*it);
            if (auto it = j.find("realization_variograms"); it != j.end() && it->is_array())
                for (const auto& e : *it) r.realization_variograms.push_back(decode_experimental(e));
            r.p05 = get_quantile_rows(j, "p05");
            r.p50 = get_quantile_rows(j, "p50");
            r.p95 = get_quantile_rows(j, "p95");
            r.quantile_levels = get_nums(j, "quantile_levels");
            r.data_quantiles = get_nums(j, "data_quantiles");
            r.realization_quantiles = get_quantile_rows(j, "realization_quantiles");
            r.realizations = get_ints<std::int64_t>(j, "realizations");
            return r;
        }
        case ObjectKind::ParameterSet: return decode_parameter_set(j);
        case ObjectKind::RunRecord: return decode_run_record(j);
        case ObjectKind::Dataset:
        case ObjectKind::Grid:
        case ObjectKind::GridStack: break;
    }
    fail("kind has sidecar data and cannot be decoded inline");
}

// ---- time -----------------------------------------------------------------------------------------
std::string format_time(std::chrono::system_clock::time_point tp) {
    using namespace std::chrono;
    const auto day = floor<days>(tp);
    const year_month_day ymd{day};
    const auto tod = tp - day;
    const auto secs = duration_cast<seconds>(tod);
    const auto frac = (tod - secs).count();
    const long long s = secs.count();
    char buf[96];
    std::snprintf(buf, sizeof buf, "%04d-%02u-%02uT%02lld:%02lld:%02lld", static_cast<int>(ymd.year()),
                  static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()), s / 3600, (s / 60) % 60,
                  s % 60);
    std::string out(buf);
    constexpr int digits = fraction_digits();
    if constexpr (digits > 0) {
        char fb[32];
        std::snprintf(fb, sizeof fb, ".%0*lld", digits, static_cast<long long>(frac));
        out += fb;
    }
    out += 'Z';
    return out;
}

std::chrono::system_clock::time_point parse_time(std::string_view s) {
    using namespace std::chrono;
    auto digits_at = [&](std::size_t pos, std::size_t n) -> long long {
        if (pos + n > s.size()) fail("malformed time '" + std::string(s) + "'");
        long long v = 0;
        for (std::size_t i = pos; i < pos + n; ++i) {
            if (s[i] < '0' || s[i] > '9') fail("malformed time '" + std::string(s) + "'");
            v = v * 10 + (s[i] - '0');
        }
        return v;
    };
    // YYYY-MM-DDThh:mm:ss[.f+]Z
    if (s.size() < 20 || s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != ' ') || s[13] != ':' || s[16] != ':')
        fail("malformed time '" + std::string(s) + "'");
    const year_month_day ymd{year{static_cast<int>(digits_at(0, 4))}, month{static_cast<unsigned>(digits_at(5, 2))},
                             day{static_cast<unsigned>(digits_at(8, 2))}};
    if (!ymd.ok()) fail("invalid date '" + std::string(s) + "'");
    system_clock::time_point tp = sys_days{ymd};
    tp += hours{digits_at(11, 2)} + minutes{digits_at(14, 2)} + seconds{digits_at(17, 2)};
    std::size_t pos = 19;
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        long long frac = 0;
        int nd = 0;
        constexpr int digits = fraction_digits();
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            if (nd < digits) {
                frac = frac * 10 + (s[pos] - '0');
                ++nd;
            }
            ++pos;
        }
        for (; nd < digits; ++nd) frac *= 10;
        tp += system_clock::duration{frac};
    }
    if (pos >= s.size() || s[pos] != 'Z') fail("time must be UTC ('Z'): '" + std::string(s) + "'");
    return tp;
}

}  // namespace gw::codec
