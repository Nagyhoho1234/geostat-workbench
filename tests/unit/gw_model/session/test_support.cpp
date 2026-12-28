#include "test_support.hpp"

#include "json_codec.hpp"

namespace gwtest {

using nlohmann::json;

json project_image(const gw::Project& p) {
    json objs = json::array();
    for (const auto& id : p.list_all()) {
        const auto info = p.info(id);
        REQUIRE(info);
        const gw::ObjectValue* v = p.find(id);
        REQUIRE(v);
        json deps = json::array();
        for (const auto& d : info->dependencies) deps.push_back({d.id.to_string(), d.rev});
        json o{{"id", id.to_string()},
               {"kind", gw::object_kind_name(info->kind)},
               {"name", info->name},
               {"rev", info->rev},
               {"stale", info->stale},
               {"deps", deps},
               {"payload", gw::codec::encode_payload(id, *v)}};
        o["payload"].erase("file");
        if (const auto* ds = std::get_if<gw::Dataset>(v)) {
            json cols = json::array();
            for (const auto& c : ds->columns) {
                json vals = json::array();
                for (double x : c.values) vals.push_back(gw::codec::num(x));
                cols.push_back(vals);
            }
            o["columns"] = cols;
        } else if (const auto* g = std::get_if<gw::Grid>(v)) {
            json bands = json::array();
            for (const auto& b : g->bands) {
                json vals = json::array();
                for (double x : b) vals.push_back(gw::codec::num(x));
                bands.push_back(vals);
            }
            o["bands"] = bands;
        } else if (const auto* s = std::get_if<gw::GridStack>(v)) {
            json reals = json::array();
            for (std::int64_t r = 0; r < s->realizations(); ++r) {
                auto vals = s->read(r);
                REQUIRE(vals);
                json a = json::array();
                for (float x : *vals) a.push_back(gw::codec::num(static_cast<double>(x)));
                reals.push_back(a);
            }
            o["realizations"] = reals;
        }
        objs.push_back(o);
    }
    return objs;
}

gw::Dataset sample_dataset(unsigned seed, std::size_t rows) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1000.0);
    gw::Dataset ds;
    ds.name = "data" + std::to_string(seed);
    for (const char* n : {"x", "y", "z", "Cu", "Au"}) {
        gw::Column c{n, {}};
        for (std::size_t i = 0; i < rows; ++i) c.values.push_back(u(rng));
        ds.columns.push_back(std::move(c));
    }
    if (rows > 3) ds.columns[4].values[3] = kNaN;   // missing value
    ds.roles[gw::ColumnRole::X] = {0};
    ds.roles[gw::ColumnRole::Y] = {1};
    ds.roles[gw::ColumnRole::Z] = {2};
    ds.roles[gw::ColumnRole::Variable] = {3, 4};
    gw::WeightSet w{"declus", std::vector<double>(rows, 1.0), std::nullopt};
    if (rows > 1) {
        w.w[0] = 0.5;
        w.w[1] = 1.5;
    }
    ds.weights.push_back(w);
    ds.origin_shift = std::array<double, 3>{500000.0, 5000000.0, 0.0};
    return ds;
}

gw::VariogramModel sample_model(unsigned seed) {
    gw::VariogramModel m;
    m.nugget_micro = 0.1 * (seed % 7);
    m.nugget_error = 0.05;
    gw::Structure s1;
    s1.type = gw::StructureType::Spherical;
    s1.sill = 1.0 + seed % 3;
    s1.length = 100.0 + seed;
    s1.aniso = {30.0, 10.0, 5.0, 0.5, 0.25};
    gw::Structure s2;
    s2.type = gw::StructureType::Power;
    s2.sill = 0.3;
    s2.power = 1.25;
    m.structures = {s1, s2};
    m.notes = "model " + std::to_string(seed);
    return m;
}

gw::Grid sample_grid(unsigned seed) {
    gw::Grid g;
    g.def.nx = 4;
    g.def.ny = 3;
    g.def.nz = 2;
    g.def.xmn = 0.5 + seed;
    g.def.xsiz = 2.0;
    g.band_names = {"estimate", "variance"};
    for (int b = 0; b < 2; ++b) {
        std::vector<double> v(static_cast<std::size_t>(g.def.cell_count()));
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<double>(i * static_cast<std::size_t>(b + 1) + static_cast<std::size_t>(seed));
        v[1] = kNaN;
        g.bands.push_back(v);
    }
    return g;
}

gw::ExperimentalVariogram sample_experimental(unsigned seed) {
    gw::ExperimentalVariogram ev;
    ev.engine = gw::ExperimentalVariogram::Engine::GslibGamv;
    ev.lag_spacing = 10.0;
    ev.lag_tol = 5.0;
    ev.nlags = 3;
    gw::DirectionalCurve c;
    c.dir.azimuth = 45.0;
    c.dir.dip = -10.0;
    c.est = gw::Estimator::Indicator;
    c.head = "Cu";
    c.tail = "Cu";
    c.cutoff = 0.5;
    for (int i = 0; i < 3; ++i) {
        gw::LagBin l;
        l.lag_center = 10.0 * i;
        l.mean_distance = 10.0 * i + 0.3;
        l.pairs = 100 + i + static_cast<int>(seed);
        l.weight_sum = 99.5;
        l.value = 0.1 * i;
        l.head_var = kNaN;
        c.lags.push_back(l);
    }
    ev.curves.push_back(c);
    return ev;
}

}  // namespace gwtest
