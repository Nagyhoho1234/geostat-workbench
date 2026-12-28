// make_sample_project — writes the sample project shipped in the package
// (samples/cluster-kt3d.gwproj): GSLIB cluster.dat, an anisotropic variogram
// model and a 50 x 50 grid, all three set as the active selection, so that
// "gwb gslib run kt3d --project <copy>" works out of the box (and is what
// tools/package_smoke.ps1 runs).
//
// usage: make_sample_project <cluster.dat> <output.gwproj>
#include "gw/model/geoeas.hpp"
#include "gw/model/project.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace fs = std::filesystem;
using namespace gw;

namespace {

template <class T>
bool add(Project& p, ObjectId id, T value, std::string name) {
    auto r = p.execute(add_object(p, id, ObjectValue{std::move(value)}, std::move(name), {}));
    if (!r) std::fprintf(stderr, "make_sample_project: add_object failed: %s\n", r.error().message.c_str());
    return static_cast<bool>(r);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fputs("usage: make_sample_project <cluster.dat> <output.gwproj>\n", stderr);
        return 2;
    }
    const fs::path data_file = argv[1];
    const fs::path out = argv[2];

    geoeas::PointSpec spec;
    spec.x = 0;
    spec.y = 1;
    spec.variables = {2, 3, 4};
    auto read = geoeas::read_points(data_file, spec);
    if (!read) {
        std::fprintf(stderr, "make_sample_project: cannot read %s: %s\n", data_file.string().c_str(),
                     read.error().message.c_str());
        return 1;
    }
    Dataset d = std::move(*read);
    d.name = "cluster";
    const auto prim = d.column_index("Primary");
    const auto sec = d.column_index("Secondary");
    const auto wcol = d.column_index("Declustering Weight");
    if (!prim || !sec || !wcol) {
        std::fputs("make_sample_project: cluster.dat lacks the expected columns\n", stderr);
        return 1;
    }
    d.roles[ColumnRole::Variable] = {*prim};
    d.roles[ColumnRole::Secondary] = {*sec};
    WeightSet w;
    w.name = "file";
    w.w = d.columns[*wcol].values;
    d.weights.push_back(std::move(w));
    d.roles.erase(ColumnRole::Other);

    // Nugget 0.2 + spherical (1.0, a = 20, anisotropy 0.5/0.25, azimuth 30)
    // + exponential (0.8, practical range 45, azimuth 30), horizontal.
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
    s2.length = 15.0;
    s2.aniso = Anisotropy3{30.0, 0.0, 0.0, 0.6, 0.3};
    m.structures = {s1, s2};

    GridDef g;
    g.nx = 50;
    g.ny = 50;
    g.nz = 1;
    g.xmn = 0.5;
    g.ymn = 0.5;
    g.zmn = 0.5;

    Project p;
    const ObjectId ds = ObjectId::generate(), model = ObjectId::generate(), grid = ObjectId::generate();
    if (!add(p, ds, std::move(d), "cluster") || !add(p, model, std::move(m), "model") ||
        !add(p, grid, std::move(g), "grid"))
        return 1;
    ActiveSelection a;
    a.dataset = Ref<Dataset>{ds};
    a.model = Ref<VariogramModel>{model};
    a.grid = Ref<GridDef>{grid};
    p.set_active(a);

    std::error_code ec;
    fs::remove_all(out, ec);
    if (auto r = p.save_as(out); !r) {
        std::fprintf(stderr, "make_sample_project: cannot save %s: %s\n", out.string().c_str(),
                     r.error().message.c_str());
        return 1;
    }
    return 0;
}
