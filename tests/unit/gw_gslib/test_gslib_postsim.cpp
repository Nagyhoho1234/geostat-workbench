// m7 (E-G-10 / E18): GSLIB postsim bound to a GridStack and imported as a Grid.
//   realizations binding: parse / encode / role names
//   binder: the newest GridStack fills datafl / nx ny nz / nsim and the grid geometry
//   write_realizations round trip; postsim band names
#include "gslib_test_support.hpp"

#include "gw/gslib/importers.hpp"
#include "gw/gslib/roles.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>

using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

GridDef small_grid() {
    GridDef g;
    g.nx = 4;
    g.ny = 3;
    g.nz = 1;
    g.xmn = 105.0;
    g.ymn = 210.0;
    g.zmn = 0.5;
    g.xsiz = 10.0;
    g.ysiz = 20.0;
    return g;
}

GridStack small_stack(const fs::path& storage, std::int64_t nreal = 3) {
    const GridDef g = small_grid();
    auto st = GridStack::create(g, nreal, storage);
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < nreal; ++r) {
        std::vector<float> v(static_cast<std::size_t>(g.cell_count()));
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<float>(i) + 0.25f * static_cast<float>(r);
        if (r == 1) v[5] = std::numeric_limits<float>::quiet_NaN();
        REQUIRE(st->write(r, v).has_value());
    }
    return std::move(*st);
}

}  // namespace

TEST_CASE("realizations binding: parse, encode, roles", "[gslib][postsim]") {
    auto b = parse_bindings(json::parse(R"({"count": "nsim", "realizations": {"file": "datafl", "n": ["nx", "ny", "nz"]}})"));
    REQUIRE(b.has_value());
    REQUIRE(b->realizations);
    CHECK(b->realizations->file == "datafl");
    CHECK(b->realizations->n == std::array<std::string, 3>{"nx", "ny", "nz"});
    CHECK(encode_bindings(*b)["realizations"]["n"][2] == "nz");
    auto again = parse_bindings(encode_bindings(*b));
    REQUIRE(again.has_value());
    CHECK(again->realizations->file == "datafl");

    CHECK_FALSE(parse_bindings(json::parse(R"({"realizations": {"n": ["a", "b", "c"]}})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"realizations": {"file": "f", "n": ["a", "b"]}})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"realizations": {"file": "f", "count": "n"}})")));

    CHECK(role_name(Role::RealizationsFile) == "realizations.file");
    CHECK(role_from_name("realizations.n") == Role::RealizationsDims);
    CHECK(role_group(Role::RealizationsFile) == RoleGroup::Realizations);
}

TEST_CASE("postsim schemas: the realizations binding and the grid output", "[gslib][postsim]") {
    for (const char* prog : {"postsim", "postsim2"}) {
        auto op = gwtest::op(prog);
        INFO(prog);
        REQUIRE(op.bindings.realizations);
        CHECK(op.bindings.realizations->file == "datafl");
        REQUIRE(op.bindings.outputs.size() == 1);
        CHECK(op.bindings.outputs[0].kind == OutputKind::Grid);
        CHECK(op.bindings.outputs[0].unest == -999.0);
    }
}

TEST_CASE("binder: postsim takes nx/ny/nz/nsim and the geometry from the newest GridStack", "[gslib][postsim]") {
    const fs::path dir = gwtest::work_dir("postsim_binder");
    Project p;
    const ObjectId old_id = gwtest::add(p, small_stack(dir / "old.gwgrid", 2), "old");
    const ObjectId id = gwtest::add(p, small_stack(dir / "s.gwgrid"), "sgsim realizations");
    auto op = gwtest::op("postsim");

    auto ctx = BindingContext::from_active(p);
    REQUIRE(ctx.realizations_input);
    CHECK(ctx.realizations_input->id == id);
    auto b = Binder{}.bind(op, ctx, p, json{{"iout", 1}}, {});
    REQUIRE(b.has_value());
    CHECK(b->runnable());
    CHECK(b->values_json["nx"] == 4);
    CHECK(b->values_json["ny"] == 3);
    CHECK(b->values_json["nz"] == 1);
    CHECK(b->values_json["nsim"] == 3);
    CHECK(b->values_json["datafl"] == "realiz.dat");
    REQUIRE(b->realizations_export);
    CHECK(b->realizations_export->stack == id);
    REQUIRE(b->grid);
    CHECK(*b->grid == small_grid());
    const FieldBinding* fb = b->binding("datafl");
    REQUIRE(fb);
    CHECK(fb->role == Role::RealizationsFile);
    CHECK(fb->source == id);
    CHECK(b->binding("nsim")->role == Role::Count);
    CHECK(b->binding("nx")->role == Role::RealizationsDims);

    // An explicit stack wins over --nsim; a pinned file takes nothing from the stack.
    ctx.realizations_input = Ref<GridStack>{old_id};
    ctx.realizations = 50;
    b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK(b->values_json["nsim"] == 2);
    b = Binder{}.bind(op, ctx, p, json{{"datafl", "mine.out"}, {"nx", 7}}, {"datafl", "nx"});
    REQUIRE(b.has_value());
    CHECK_FALSE(b->realizations_export);
    CHECK(b->values_json["datafl"] == "mine.out");
    CHECK(b->values_json["nx"] == 7);
    CHECK(b->binding("datafl")->overridden);

    // A removed stack blocks the run; no stack leaves the form values.
    ctx.realizations_input = Ref<GridStack>{ObjectId::generate()};
    b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK_FALSE(b->runnable());
    ctx.realizations_input.reset();
    b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK(b->runnable());
    CHECK_FALSE(b->realizations_export);
}

TEST_CASE("write_realizations round trip (NaN as -1e30, below every tmin)", "[gslib][postsim]") {
    const fs::path dir = gwtest::work_dir("postsim_write");
    const GridStack st = small_stack(dir / "s.gwgrid");
    REQUIRE(importers::write_realizations(dir / "r.dat", st).has_value());
    // D-01: postsim trims only "v < tmin"; the sentinel must lie below the bound tmin = -1e21.
    {
        std::ifstream in(dir / "r.dat");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(text.find("-1e+30") != std::string::npos);
        CHECK(text.find("-999") == std::string::npos);
    }
    geoeas::ReadOptions ro;   // default trimming limits: values < -1e21 are missing
    auto back = geoeas::read_realizations(dir / "r.dat", st.def(), 0, 0, dir / "back.gwgrid", ro);
    REQUIRE(back.has_value());
    REQUIRE(back->realizations() == 3);
    for (std::int64_t r = 0; r < 3; ++r) {
        auto a = st.read(r);
        auto c = back->read(r);
        REQUIRE((a && c));
        for (std::size_t i = 0; i < a->size(); ++i) {
            if (std::isnan((*a)[i])) CHECK(std::isnan((*c)[i]));
            else CHECK((*a)[i] == (*c)[i]);
        }
    }
}

TEST_CASE("postsim band names follow the native postsim", "[gslib][postsim]") {
    using V = std::vector<std::string>;
    CHECK(importers::postsim_band_names("postsim", 1) == V{"etype", "variance"});
    CHECK(importers::postsim_band_names("postsim", 2) == V{"prob_above", "mean_above", "mean_below", "variance"});
    CHECK(importers::postsim_band_names("postsim", 3) == V{"quantile", "variance"});
    CHECK(importers::postsim_band_names("postsim", 4) == V{"lower", "upper", "variance"});
    CHECK(importers::postsim_band_names("postsim", 5) == V{"etype", "variance"});
    CHECK(importers::postsim_band_names("postsim2", 1) == V{"etype"});
    CHECK(importers::postsim_band_names("postsim2", 2) == V{"prob_above", "mean_above", "mean_below"});
    CHECK(importers::postsim_band_names("postsim2", 4) == V{"lower", "upper"});
    CHECK(importers::postsim_band_names("postsim2", 5) == V{"variance"});
    CHECK(importers::postsim_band_names("postsim", 6).empty());
    CHECK(importers::postsim_band_names("sgsim", 1).empty());
}
