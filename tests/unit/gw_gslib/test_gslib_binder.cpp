// Binder: data/grid/variogram/search/transform/cutoffs/seed/outputs roles,
// pins, origin shift and refusals.
#include "gslib_test_support.hpp"

#include "gw/model/convention/convert.hpp"
#include "gw/model/convention/par_variogram.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;

namespace {

struct Fixture {
    Project p;
    ObjectId ds, model, grid;
    BindingContext ctx;
    Fixture() {
        ensure_qt_application();
        ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
        model = gwtest::add(p, gwtest::aniso_model(), "aniso");
        grid = gwtest::add(p, gwtest::cluster_grid(), "grid 50x50");
        ctx.data = Ref<Dataset>{ds};
        ctx.model = Ref<VariogramModel>{model};
        ctx.grid = Ref<GridDef>{grid};
    }
    BoundParameters bind(const std::string& program, json user = json::object(), std::set<std::string> pins = {}) {
        auto op = gwtest::op(program);
        auto b = Binder{}.bind(op, ctx, p, user, pins);
        REQUIRE(b.has_value());
        return std::move(*b);
    }
};

std::string refusal_code(const BoundParameters& b) {
    return b.refusals.empty() ? std::string() : std::string(detail_code(b.refusals.front().error));
}

}  // namespace

TEST_CASE("binder: kt3d data, grid, variogram, search and outputs", "[gslib][binder]") {
    Fixture f;
    const auto b = f.bind("kt3d");
    REQUIRE(b.runnable());
    const json& v = b.values_json;
    // data: every column exported in order; 1-based indices into that file.
    REQUIRE(b.data_export.has_value());
    CHECK(b.data_export->file_name == "data.dat");
    CHECK(b.data_export->columns.size() == 5);
    CHECK(b.data_export->weight_sets.empty());
    CHECK(v["datafl"] == "data.dat");
    CHECK(v["ixl"] == 1);
    CHECK(v["iyl"] == 2);
    // 2D data on a grid with zmn = 0.5 (conventions.md §4, I3): a constant Z
    // column holding zmn is appended to the export and bound.
    CHECK(v["izl"] == 6);
    CHECK(b.data_export->constant_z == std::optional<double>(0.5));
    CHECK(v["ivrl"] == 3);
    CHECK(v["iextv"] == 4);   // Secondary role
    CHECK(v["tmin"] == -1e21);
    CHECK(v["tmax"] == 1e21);
    // grid
    CHECK(v["nx"] == 50);
    CHECK(v["xmn"] == 0.5);
    CHECK(v["nz"] == 1);
    REQUIRE(b.grid.has_value());
    // variogram: GSLIB units through the converter
    auto g = convention::to_gslib(gwtest::aniso_model());
    REQUIRE(g.has_value());
    CHECK(v["nst"] == 2);
    CHECK(v["c0"] == Approx(0.2));
    REQUIRE(v["structures"].size() == 2);
    auto back = convention::par::from_values(v, convention::par::Shape::Gslib3d2Line);
    REQUIRE(back.has_value());
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(back->structures[i].it == g->value.structures[i].it);
        CHECK(back->structures[i].aa_hmax == Approx(g->value.structures[i].aa_hmax));
        CHECK(back->structures[i].aa_hmin == Approx(g->value.structures[i].aa_hmin));
        CHECK(back->structures[i].ang2 == Approx(g->value.structures[i].ang2));
    }
    CHECK(back->structures[1].aa_hmax == Approx(45.0));   // exponential A=15 → practical range 45
    // search: the longest structure
    CHECK(v["radius"] == Approx(45.0));
    CHECK(v["radius1"] == Approx(27.0));
    CHECK(v["radius2"] == Approx(13.5));
    CHECK(v["sang1"] == Approx(30.0));
    CHECK(v["sang2"] == Approx(10.0));
    // outputs: bare names
    CHECK(v["outfile"] == "kt3d.out");
    REQUIRE(b.output_files.size() == 1);
    // binding records
    const auto* fb = b.binding("nst");
    REQUIRE(fb);
    CHECK(fb->source == f.model);
    CHECK(fb->rev == f.p.revision_of(f.model));
    CHECK(fb->role == Role::VariogramNst);
    CHECK(b.binding("ixl")->source == f.ds);
    CHECK(b.binding("nx")->source == f.grid);
    const json bj = b.bindings_json();
    CHECK(bj["c0"]["role"] == "variogram.nugget");
    CHECK(bj["c0"]["source"] == f.model.to_string());
    CHECK(b.values.value("nst").toInt() == 2);   // QVariantMap image
}

TEST_CASE("binder: 2D data are exported on the grid's first layer (zmn)", "[gslib][binder]") {
    Fixture f;
    SECTION("zmn != 0: constant Z column after the weight set") {
        Dataset d = *f.p.get(Ref<Dataset>{f.ds});
        WeightSet w;
        w.name = "declus";
        w.w.assign(d.row_count(), 1.0);
        d.weights.push_back(w);
        REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{d})));
        f.ctx.weight_set = "declus";
        const auto b = f.bind("sgsim");
        REQUIRE(b.data_export);
        CHECK(b.data_export->constant_z == std::optional<double>(0.5));
        CHECK(b.values_json["izl"] == 7);   // 5 columns, weight (6), z (7)
        const auto* fb = b.binding("izl");
        REQUIRE(fb);
        REQUIRE_FALSE(fb->notes.empty());
        CHECK(fb->notes.front().find("first layer") != std::string::npos);
    }
    SECTION("zmn = 0: GSLIB's absent Z (column 0) already lies on the grid") {
        GridDef g = *f.p.get(Ref<GridDef>{f.grid});
        g.zmn = 0.0;
        REQUIRE(f.p.execute(replace_object(f.p, f.grid, ObjectValue{g})));
        const auto b = f.bind("kt3d");
        CHECK(b.values_json["izl"] == 0);
        CHECK_FALSE(b.data_export->constant_z);
    }
    SECTION("data with Z keep their coordinates") {
        Dataset d = *f.p.get(Ref<Dataset>{f.ds});
        d.columns.push_back(Column{"z", std::vector<double>(d.row_count(), 3.0)});
        d.roles[ColumnRole::Z] = {d.columns.size() - 1};
        REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{d})));
        const auto b = f.bind("kt3d");
        CHECK(b.values_json["izl"] == 6);
        CHECK_FALSE(b.data_export->constant_z);
    }
    SECTION("programs without a grid are not affected") {
        const auto b = f.bind("gamv");
        if (b.data_export) CHECK_FALSE(b.data_export->constant_z);
    }
}

TEST_CASE("binder: pins keep user values; pinning a variogram field keeps the block", "[gslib][binder]") {
    Fixture f;
    json user = {{"radius", 99.0}, {"nst", 1}, {"c0", 0.5}};
    const auto b = f.bind("kt3d", user, {"radius", "c0"});
    CHECK(b.values_json["radius"] == 99.0);
    CHECK(b.values_json["radius1"] == Approx(27.0));
    CHECK(b.values_json["nst"] == 1);
    CHECK(b.values_json["c0"] == 0.5);
    CHECK(b.values_json["structures"].size() == 1);
    CHECK(b.binding("radius")->overridden);
    CHECK(b.binding("structures")->overridden);
    CHECK_FALSE(b.binding("radius1")->overridden);
}

TEST_CASE("binder: model edits re-bind (link 1 revision tracking)", "[gslib][binder]") {
    Fixture f;
    const auto b1 = f.bind("kt3d");
    VariogramModel m = gwtest::aniso_model();
    m.structures[0].length = 30.0;
    REQUIRE(f.p.execute(replace_object(f.p, f.model, ObjectValue{m})).has_value());
    const auto b2 = f.bind("kt3d");
    CHECK(b2.binding("nst")->rev > b1.binding("nst")->rev);
    CHECK(b2.values_json["structures"][0]["aa"] == Approx(30.0));
    CHECK(b1.values_json["structures"][0]["aa"] == Approx(20.0));
}

TEST_CASE("binder: refusals are reported per section, other roles still bind", "[gslib][binder]") {
    Fixture f;
    SECTION("error nugget refused, fold accepted with a note") {
        VariogramModel m = gwtest::aniso_model();
        m.nugget_error = 0.05;
        REQUIRE(f.p.execute(replace_object(f.p, f.model, ObjectValue{m})).has_value());
        auto b = f.bind("kt3d");
        CHECK_FALSE(b.runnable());
        CHECK(refusal_code(b) == "gw.convert.error_nugget");
        CHECK(b.values_json["nx"] == 50);   // grid still bound
        f.ctx.fold_error_nugget = true;
        auto ok = f.bind("kt3d");
        CHECK(ok.runnable());
        CHECK(ok.values_json["c0"] == Approx(0.25));
        bool noted = false;
        for (const auto& n : ok.all_notes()) noted = noted || n.find("approximation") != std::string::npos;
        CHECK(noted);
    }
    SECTION("unsupported type") {
        VariogramModel m = gwtest::aniso_model();
        m.structures[0].type = StructureType::Cubic;
        REQUIRE(f.p.execute(replace_object(f.p, f.model, ObjectValue{m})).has_value());
        CHECK(refusal_code(f.bind("kt3d")) == "gw.convert.unsupported_type");
    }
    SECTION("kb2d refuses a dipping model; horizontal model binds the 1-line shape") {
        CHECK(refusal_code(f.bind("kb2d")) == "gw.convert.not_2d");
        VariogramModel m = gwtest::aniso_model();
        m.structures[1].aniso.dip = 0.0;
        REQUIRE(f.p.execute(replace_object(f.p, f.model, ObjectValue{m})).has_value());
        auto b = f.bind("kb2d");
        REQUIRE(b.runnable());
        CHECK(b.values_json["structures"][0]["ang"] == Approx(30.0));
        CHECK(b.values_json["structures"][0]["aa"] == Approx(20.0));
        CHECK(b.values_json["structures"][0]["a2"] == Approx(10.0));
        CHECK(b.values_json["xColumn"] == 1);
    }
    SECTION("normal-score programs: unit sill required, rescale or as-is on request") {
        CHECK(refusal_code(f.bind("sgsim")) == "gw.convert.sill_not_normalized");
        f.ctx.sill_policy = SillPolicy::Rescale;
        auto r = f.bind("sgsim");
        REQUIRE(r.runnable());
        CHECK(r.values_json["c0"] == Approx(0.1));
        f.ctx.sill_policy = SillPolicy::AsIs;
        auto a = f.bind("sgsim");
        REQUIRE(a.runnable());
        CHECK(a.values_json["c0"] == Approx(0.2));
        // kt3d has no normalize_sill: the sill is written unchanged.
        f.ctx.sill_policy = SillPolicy::Require;
        CHECK(f.bind("kt3d").runnable());
    }
    SECTION("missing sources") {
        f.ctx.model = Ref<VariogramModel>{ObjectId::generate()};
        CHECK(refusal_code(f.bind("kt3d")) == "gw.gslib.missing_source");
        f.ctx.model.reset();
        f.ctx.variables = {"NoSuchColumn"};
        CHECK(refusal_code(f.bind("kt3d")) == "gw.gslib.missing_source");
        f.ctx.variables.clear();
        f.ctx.weight_set = "nope";
        CHECK(refusal_code(f.bind("nscore")) == "gw.gslib.missing_source");
    }
    SECTION("2D program with a 3D grid") {
        GridDef g = gwtest::cluster_grid();
        g.nz = 5;
        REQUIRE(f.p.execute(replace_object(f.p, f.grid, ObjectValue{g})).has_value());
        CHECK(refusal_code(f.bind("kb2d")) == "gw.gslib.grid_not_2d");
    }
}

TEST_CASE("binder: origin shift for large coordinates", "[gslib][binder]") {
    Fixture f;
    Dataset d = gwtest::cluster_dataset();
    for (auto& x : d.columns[0].values) x += 650000.0;
    for (auto& y : d.columns[1].values) y += 5200000.0;
    REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{d})).has_value());
    GridDef g = gwtest::cluster_grid();
    g.xmn += 650000.0;
    g.ymn += 5200000.0;
    REQUIRE(f.p.execute(replace_object(f.p, f.grid, ObjectValue{g})).has_value());
    auto b = f.bind("kt3d");
    CHECK(b.origin_shift[0] == 650000.0);
    CHECK(b.origin_shift[1] == 5200000.0);
    CHECK(b.origin_shift[2] == 0.0);
    CHECK(b.values_json["xmn"] == Approx(0.5));
    CHECK(b.values_json["ymn"] == Approx(0.5));
    CHECK(b.grid->xmn == Approx(650000.5));   // importers use the unshifted grid
    REQUIRE(b.data_export.has_value());
    CHECK(b.data_export->origin_shift[0] == 650000.0);
    // An explicit dataset shift wins.
    d.origin_shift = std::array<double, 3>{600000.0, 5000000.0, 0.0};
    REQUIRE(f.p.execute(replace_object(f.p, f.ds, ObjectValue{d})).has_value());
    auto b2 = f.bind("kt3d");
    CHECK(b2.origin_shift[0] == 600000.0);
    CHECK(b2.values_json["xmn"] == Approx(50000.5));
}

TEST_CASE("binder: weights, transform tables, seeds, counts", "[gslib][binder]") {
    Fixture f;
    f.ctx.weight_set = "file";
    auto ns = f.bind("nscore");
    REQUIRE(ns.runnable());
    CHECK(ns.values_json["weightColumn"] == 6);   // 5 columns, then the weight set
    REQUIRE(ns.data_export.has_value());
    CHECK(ns.data_export->weight_sets == std::vector<std::string>{"file"});
    CHECK(ns.values_json["variableColumn"] == 3);
    f.ctx.weight_set.reset();
    CHECK(f.bind("nscore").values_json["weightColumn"] == 0);

    TransformTable t;
    t.source_variable = "Primary";
    t.table = {{0.1, -2.0}, {1.0, 0.0}, {10.0, 2.0}};
    t.zmin = 0.0;
    t.zmax = 60.0;
    t.lower = {1, 0.0};
    t.upper = {4, 1.5};
    const ObjectId tid = gwtest::add(f.p, t, "ns table");
    f.ctx.transform = Ref<TransformTable>{tid};
    f.ctx.sill_policy = SillPolicy::Rescale;
    auto sg = f.bind("sgsim");
    REQUIRE(sg.runnable());
    CHECK(sg.values_json["itrans"] == 1);
    CHECK(sg.values_json["zmax"] == 60.0);
    CHECK(sg.values_json["utail"] == 4);
    CHECK(sg.values_json["utpar"] == 1.5);
    CHECK_FALSE(sg.transform_export.has_value());   // sgsim writes transfl itself
    CHECK(sg.seed_deferred);
    CHECK(sg.binding("seed") != nullptr);

    auto bt = f.bind("backtr");
    REQUIRE(bt.transform_export.has_value());
    CHECK(bt.values_json["transfile"] == "table.trn");
    CHECK(bt.values_json["upperTailOption"] == 4);

    f.ctx.seed = 12345;
    f.ctx.realizations = 7;
    auto sg2 = f.bind("sgsim");
    CHECK_FALSE(sg2.seed_deferred);
    CHECK(sg2.values_json["seed"] == 12345);
    CHECK(sg2.values_json["nsim"] == 7);
}

TEST_CASE("binder: cutoffs from the declustered distribution or an indicator set", "[gslib][binder]") {
    Fixture f;
    f.ctx.weight_set = "file";
    auto b = f.bind("ik3d");
    REQUIRE(b.runnable());
    const json& v = b.values_json;
    CHECK(v["ncut"] == 5);
    REQUIRE(v["thres"].size() == 5);
    for (std::size_t i = 1; i < 5; ++i) CHECK(v["thres"][i].get<double>() > v["thres"][i - 1].get<double>());
    CHECK(v["gcdf"][0] == Approx(1.0 / 6.0));
    // No indicator set: the active model for every cutoff, with a warning note.
    REQUIRE(v["thresholds"].size() == 5);
    CHECK(v["thresholds"][4]["nst"] == 2);
    bool warned = false;
    for (const auto& n : b.binding("thresholds")->notes) warned = warned || n.find("every cutoff") != std::string::npos;
    CHECK(warned);

    IndicatorModelSet set;
    set.cutoffs = {0.5, 2.5, 7.0};
    for (int i = 0; i < 3; ++i) {
        VariogramModel m = gwtest::unit_sill_model();
        m.structures[0].length = 10.0 + 5.0 * i;
        set.models.push_back(m);
    }
    f.ctx.indicator_models = Ref<IndicatorModelSet>{gwtest::add(f.p, set, "ik set")};
    auto bi = f.bind("ik3d");
    REQUIRE(bi.runnable());
    CHECK(bi.values_json["ncut"] == 3);
    CHECK(bi.values_json["thres"] == json({0.5, 2.5, 7.0}));
    REQUIRE(bi.values_json["thresholds"].size() == 3);
    CHECK(bi.values_json["thresholds"][2]["structures"][0]["aa"] == Approx(20.0));
    CHECK(bi.values_json["gcdf"][2].get<double>() > bi.values_json["gcdf"][0].get<double>());
    // The .par text of the nested shape reads back with the converter helpers.
    auto op = gwtest::op("ik3d");
    auto text = write_par_text(op, bi.values_json);
    REQUIRE(text.has_value());
    CHECK(text->find("START OF PARAMETERS") != std::string::npos);
}

TEST_CASE("binder: long output names are shortened to bare names", "[gslib][binder]") {
    Fixture f;
    json user = {{"outfile", "C:/some/very/long/directory/name/kt3d_estimates_for_the_cluster_dataset.out"}};
    auto b = f.bind("kt3d", user);
    const std::string name = b.values_json["outfile"].get<std::string>();
    CHECK(name.size() <= kMaxParPath);
    CHECK(name.find('/') == std::string::npos);
    json user2 = {{"outfile", "C:/tmp/est.out"}};
    CHECK(f.bind("kt3d", user2).values_json["outfile"] == "est.out");
}

TEST_CASE("binder: from_active builds the context from the project selection", "[gslib][binder]") {
    Fixture f;
    ActiveSelection a;
    a.dataset = Ref<Dataset>{f.ds};
    a.model = Ref<VariogramModel>{f.model};
    a.grid = Ref<GridDef>{f.grid};
    a.variables = {"Secondary"};
    f.p.set_active(a);
    auto ctx = BindingContext::from_active(f.p);
    auto op = gwtest::op("kt3d");
    auto b = Binder{}.bind(op, ctx, f.p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK(b->values_json["ivrl"] == 4);
    CHECK(b->values_json["nst"] == 2);
}

// E-D-4 (wave 4): an overridden grid field (gwb --set nx=20, a typed value in
// the Toolbox form = a pin) defines the grid the importers read with.
TEST_CASE("binder: overridden grid fields give the effective grid (E-D-4)", "[gslib][binder][e-d-4]") {
    Fixture f;
    const auto plain = f.bind("sgsim");
    REQUIRE(plain.grid.has_value());
    CHECK(*plain.grid == gwtest::cluster_grid());   // unchanged without pins: exactly the bound GridDef

    const auto b = f.bind("sgsim", json{{"nx", 20}, {"xsiz", 2.5}}, {"nx", "xsiz"});
    REQUIRE(b.grid.has_value());
    CHECK(b.values_json["nx"] == 20);
    CHECK(b.grid->nx == 20);
    CHECK(b.grid->xsiz == 2.5);
    CHECK(b.grid->ny == gwtest::cluster_grid().ny);
    CHECK(b.grid->xmn == gwtest::cluster_grid().xmn);
    bool warned = false;
    for (const auto& w : b.warnings) warned = warned || w.find("effective grid 20 x") != std::string::npos;
    CHECK(warned);

    // Without an active GridDef the typed grid fields define the output grid.
    f.ctx.grid.reset();
    const auto typed = f.bind("sgsim", json{{"nx", 7}, {"ny", 6}, {"nz", 1}, {"xmn", 1.0}, {"ymn", 2.0}, {"xsiz", 3.0},
                                           {"ysiz", 4.0}});
    REQUIRE(typed.grid.has_value());
    CHECK(typed.grid->nx == 7);
    CHECK(typed.grid->ny == 6);
    CHECK(typed.grid->ymn == Approx(2.0));
    CHECK(typed.grid->ysiz == 4.0);
}

TEST_CASE("binder: non-default binding options are noted; refusals name the switch (E41)", "[gslib][binder][e41]") {
    Fixture f;
    auto has = [](const BoundParameters& b, const std::string& text) {
        for (const auto& w : b.warnings)
            if (w == text) return true;
        return false;
    };
    auto plain = f.bind("sgsim");
    for (const auto& w : plain.warnings) CHECK(w.find(kBindingOptionNote) == std::string::npos);
    f.ctx.sill_policy = SillPolicy::Rescale;
    f.ctx.fold_error_nugget = true;
    auto r = f.bind("sgsim");
    CHECK(has(r, "binding option: sill policy rescale"));
    CHECK(has(r, "binding option: fold error nugget"));
    // The notes reach the run record (all_notes) for a later re-run.
    bool in_notes = false;
    for (const auto& n : r.all_notes()) in_notes = in_notes || n == "binding option: sill policy rescale";
    CHECK(in_notes);
    // kt3d has no normalize_sill: the sill policy is not an option there.
    auto k = f.bind("kt3d");
    CHECK_FALSE(has(k, "binding option: sill policy rescale"));
    CHECK(has(k, "binding option: fold error nugget"));

    CHECK(sill_policy_name(SillPolicy::AsIs) == "as-is");
    for (SillPolicy s : {SillPolicy::Require, SillPolicy::Rescale, SillPolicy::AsIs})
        CHECK(sill_policy_from_name(sill_policy_name(s)) == s);
    CHECK_FALSE(sill_policy_from_name("maybe").has_value());
    CHECK(refusal_hint("gw.convert.sill_not_normalized", false).find("Sill policy") != std::string::npos);
    CHECK(refusal_hint("gw.convert.sill_not_normalized", true).find("--sill-policy") != std::string::npos);
    CHECK(refusal_hint("gw.convert.error_nugget", false).find("Fold error nugget") != std::string::npos);
    CHECK(refusal_hint("gw.convert.error_nugget", true).find("--fold-error-nugget") != std::string::npos);
    CHECK(refusal_hint("gw.convert.not_2d", false).empty());
}
