#include "gslib_test_support.hpp"

#include "gw/model/geoeas.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace fs = std::filesystem;
using namespace gw;

namespace gwtest {

fs::path repo_root() { return fs::path(GW_REPO_ROOT); }
fs::path schemas_dir() { return fs::path(GW_SCHEMAS_DIR_TEST); }
fs::path oracle_dir() { return fs::path(GW_ORACLE_DIR_TEST); }
fs::path gslib_bin() { return fs::path(GW_GSLIB_BIN_TEST); }

bool gslib_available(const char* program) {
    const fs::path b = gslib_bin();
    if (b.empty()) return false;
    std::error_code ec;
#ifdef _WIN32
    return fs::is_regular_file(b / (std::string(program) + ".exe"), ec);
#else
    return fs::is_regular_file(b / program, ec);
#endif
}

bool gslib_is_oracle_compiler() {
    std::ifstream in(gslib_bin() / "gslib_build.json", std::ios::binary);
    if (!in) return true;   // no build record: keep the strict margin
    const auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded()) return true;
    return j.value(nlohmann::json::json_pointer("/compiler/id"), std::string("IntelLLVM")) == "IntelLLVM";
}

double oracle_margin(double same_compiler_margin, double largest_abs_value) {
    if (gslib_is_oracle_compiler()) return same_compiler_margin;
    return std::max(same_compiler_margin, 1e-3 * std::abs(largest_abs_value));
}

fs::path work_dir(const std::string& name) {
    const fs::path d = fs::path(GW_TEST_WORK_DIR) / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

gslib::Operation op(const std::string& program) {
    auto o = gslib::find_operation(schemas_dir(), program);
    if (!o) FAIL("cannot load schema " << program << ": " << o.error().message);
    return std::move(*o);
}

Dataset cluster_dataset() {
    geoeas::PointSpec spec;
    spec.x = 0;
    spec.y = 1;
    spec.variables = {2, 3, 4};
    auto ds = geoeas::read_points(repo_root() / "third_party/gslib/data/cluster.dat", spec);
    if (!ds) FAIL("cannot read cluster.dat: " << ds.error().message);
    Dataset d = std::move(*ds);
    d.name = "cluster";
    // Primary = Variable, Secondary = Secondary role; the weight column becomes a WeightSet.
    const auto prim = *d.column_index("Primary");
    const auto sec = *d.column_index("Secondary");
    const auto wcol = *d.column_index("Declustering Weight");
    d.roles[ColumnRole::Variable] = {prim};
    d.roles[ColumnRole::Secondary] = {sec};
    WeightSet w;
    w.name = "file";
    w.w = d.columns[wcol].values;
    d.weights.push_back(w);
    d.roles.erase(ColumnRole::Other);
    return d;
}

VariogramModel aniso_model() {
    VariogramModel m;
    m.nugget_micro = 0.2;
    Structure s1;
    s1.type = StructureType::Spherical;
    s1.sill = 1.0;
    s1.length = 20.0;
    s1.aniso = Anisotropy3{30.0, 0.0, 0.0, 0.5, 0.25};
    Structure s2;
    s2.type = StructureType::Exponential;
    s2.sill = 0.8;
    s2.length = 15.0;   // practical range 45
    s2.aniso = Anisotropy3{30.0, 10.0, 0.0, 0.6, 0.3};
    m.structures = {s1, s2};
    return m;
}

VariogramModel unit_sill_model() {
    VariogramModel m = aniso_model();
    const double t = m.total_sill();
    m.nugget_micro /= t;
    for (auto& s : m.structures) s.sill /= t;
    return m;
}

GridDef cluster_grid() {
    GridDef g;
    g.nx = 50;
    g.ny = 50;
    g.nz = 1;
    g.xmn = 0.5;
    g.ymn = 0.5;
    g.zmn = 0.5;
    return g;
}

}  // namespace gwtest
