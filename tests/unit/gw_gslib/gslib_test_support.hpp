#pragma once
// Shared helpers of the WS8 tests (unit and links).
#include "gw/gslib/binder.hpp"
#include "gw/gslib/operation.hpp"
#include "gw/gslib/orchestrator.hpp"
#include "gw/model/project.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>

namespace gwtest {

std::filesystem::path repo_root();
std::filesystem::path schemas_dir();          // the repository schemas/
std::filesystem::path oracle_dir();           // tests/oracle/v1
std::filesystem::path gslib_bin();            // "" when the GSLIB executables are absent
bool gslib_available(const char* program = "kt3d");
// The oracle fixtures were made with ifx (IntelLLVM). A live run with another
// compiler (gslib_build.json in gslib_bin()) compares with the cross-compiler
// tolerance of tools/generate_gslib_oracle.py: 1e-3 of the largest |value|
// (CROSS_COMPILER_LINE_RTOL). With ifx the margin stays as given.
bool gslib_is_oracle_compiler();
double oracle_margin(double same_compiler_margin, double largest_abs_value);
// Empty work directory <build>/work/<name>.
std::filesystem::path work_dir(const std::string& name);

gw::gslib::Operation op(const std::string& program);   // REQUIREs success

// cluster.dat: X, Y roles; Primary (Variable), Secondary (Secondary role);
// the file's declustering weights as WeightSet "file".
gw::Dataset cluster_dataset();

template <class T>
gw::ObjectId add(gw::Project& p, T value, std::string name, std::vector<gw::Dependency> deps = {}) {
    const gw::ObjectId id = gw::ObjectId::generate();
    auto r = p.execute(gw::add_object(p, id, gw::ObjectValue{std::move(value)}, std::move(name), std::move(deps)));
    if (!r) throw std::runtime_error("add_object failed: " + r.error().message);
    return id;
}

// Nugget 0.2 + spherical (1.0, a = 20, anis 0.5/0.25, az 30) + exponential
// (0.8, practical range 45 → A = 15, az 30, dip 10).
gw::VariogramModel aniso_model();
// The same structures with sills scaled to a total sill of 1.
gw::VariogramModel unit_sill_model();

// 50 x 50 grid of 1 x 1 cells starting at 0.5 (cluster.dat area).
gw::GridDef cluster_grid();

}  // namespace gwtest
