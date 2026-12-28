// Headless links 1 and 3 (docs/plan.md §2.5, §8.2 WS8), binding level.
//   link1_model_to_all_forms   a VarioWin-fitted model reaches every form with
//                              a variogram binding (14 single-block schemas,
//                              the indicator family incl. ik3d, cokb3d and
//                              newcokb3d) in GSLIB units; edits re-bind; refusals
//                              surface on every form
//   link3_weights_and_trn      declustering weights and normal-score tables
//                              reach every form with data.weight / transform
// The GSLIB runs of the same links are in test_links_ws8_live.cpp.
#include "gslib_test_support.hpp"

#include "gw/engines/services.hpp"
#include "gw/gslib/importers.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/convention/par_variogram.hpp"

#include "core/ParFile.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QTemporaryDir>

#include <cmath>
#include <fstream>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using namespace gw::engines;
namespace par = gw::convention::par;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// Every operation with a variogram binding.
std::vector<Operation> variogram_forms() {
    std::vector<Operation> out;
    for (const auto& f : list_operation_files(gwtest::schemas_dir())) {
        auto op = load_operation(f);
        REQUIRE(op.has_value());
        if (op->bindings.variogram) out.push_back(std::move(*op));
    }
    return out;
}

par::FieldNames names(const VariogramBinding& vb, const std::string& nst, const std::string& c0,
                      const std::string& structures) {
    par::FieldNames f = vb.shape == VariogramShape::Gslib2d1Line ? par::FieldNames::gslib2d() : par::FieldNames{};
    f.nst = nst;
    f.c0 = c0;
    f.structures = structures;
    for (const auto& [k, v] : vb.item_fields) {
        if (k == "aa") f.aa = v;
        else if (k == "aa1" || k == "a2") f.aa1 = v;
        else if (k == "aa2") f.aa2 = v;
        else if (k == "ang1" || k == "ang") f.ang1 = v;
        else if (k == "it") f.it = v;
        else if (k == "cc") f.cc = v;
    }
    return f;
}

// Every GSLIB variogram block a form's values hold, in schema order.
std::vector<convention::GslibModel> blocks_of(const Operation& op, const json& v) {
    const auto& vb = *op.bindings.variogram;
    std::vector<convention::GslibModel> out;
    switch (vb.shape) {
        case VariogramShape::Gslib3d2Line:
        case VariogramShape::Gslib2d1Line: {
            auto m = par::from_values(v, vb.shape == VariogramShape::Gslib2d1Line ? par::Shape::Gslib2d1Line
                                                                                   : par::Shape::Gslib3d2Line,
                                      names(vb, vb.nst, vb.nugget, vb.structures));
            REQUIRE(m.has_value());
            out.push_back(*m);
            break;
        }
        case VariogramShape::IndicatorNested: {
            auto ms = par::indicator_from_values(v, names(vb, vb.nst, vb.nugget, vb.structures), vb.per_cutoff);
            REQUIRE(ms.has_value());
            out = *ms;
            break;
        }
        case VariogramShape::CoregFixed: {
            auto s = par::from_values(v, par::Shape::Gslib3d2Line,
                                      names(vb, vb.secondary_nst, vb.secondary_nugget, vb.secondary_structures));
            auto r = par::from_values(v, par::Shape::Gslib3d2Line,
                                      names(vb, vb.residual_nst, vb.residual_nugget, vb.residual_structures));
            REQUIRE(s.has_value());
            REQUIRE(r.has_value());
            out = {*s, *r};
            break;
        }
    }
    return out;
}

void check_same(const convention::GslibModel& a, const convention::GslibModel& b, bool two_d, double rel = 1e-9) {
    CHECK(a.c0 == Approx(b.c0).epsilon(rel));
    REQUIRE(a.structures.size() == b.structures.size());
    for (std::size_t i = 0; i < a.structures.size(); ++i) {
        const auto& x = a.structures[i];
        const auto& y = b.structures[i];
        CHECK(x.it == y.it);
        CHECK(x.cc == Approx(y.cc).epsilon(rel));
        CHECK(x.aa_hmax == Approx(y.aa_hmax).epsilon(rel));
        CHECK(x.aa_hmin == Approx(y.aa_hmin).epsilon(rel));
        CHECK(x.ang1 == Approx(y.ang1).epsilon(rel).margin(1e-9));
        if (!two_d) {
            CHECK(x.aa_vert == Approx(y.aa_vert).epsilon(rel));
            CHECK(x.ang2 == Approx(y.ang2).epsilon(rel).margin(1e-9));
            CHECK(x.ang3 == Approx(y.ang3).epsilon(rel).margin(1e-9));
        }
    }
}

// A horizontal start model; the VarioWin LM fitter refines it on cluster.dat.
VariogramModel fit_with_variowin(const Dataset& ds) {
    ServiceRegistry reg;
    register_engine_services(reg);
    JobContext job;
    auto engine = reg.create<IExperimentalEngine>(ids::kDirectional);
    REQUIRE(engine);
    ExpVarParams p;
    p.variables = {{"Primary", "Primary"}};
    p.directions = {Direction3{0.0, 90.0, 1e21, 0.0, 90.0, 1e21}};
    p.lag_spacing = 2.5;
    p.lag_tol = 1.25;
    p.nlags = 12;
    auto ev = engine->compute(ds, p, job);
    REQUIRE(ev.has_value());
    auto fitter = reg.create<IVariogramFitter>(ids::kLevenbergMarquardt);
    REQUIRE(fitter);
    VariogramModel start;
    start.nugget_micro = 10.0;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 30.0;
    s.length = 12.0;
    s.aniso = Anisotropy3{30.0, 0.0, 0.0, 0.6, 0.5};
    start.structures = {s};
    FitSpec spec;
    auto fit = fitter->fit(*ev, start, spec, job);
    REQUIRE(fit.has_value());
    VariogramModel m = fit->model;
    // GSLIB needs dip = plunge = 0 for kb2d; the VarioWin fit is 2D anyway.
    for (auto& st : m.structures) {
        st.aniso.dip = 0.0;
        st.aniso.plunge = 0.0;
    }
    m.vertical_defined = true;
    REQUIRE(m.validate().has_value());
    return m;
}

}  // namespace

TEST_CASE("link1_model_to_all_forms", "[links][link1]") {
    ensure_qt_application();
    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const ObjectId grid = gwtest::add(p, gwtest::cluster_grid(), "grid");
    const VariogramModel fitted = fit_with_variowin(*p.get(Ref<Dataset>{ds}));
    // The fitted model gets a second, exponential structure so every form sees nesting.
    VariogramModel m = fitted;
    Structure e;
    e.type = StructureType::Exponential;
    e.sill = 5.0;
    e.length = 10.0;
    e.aniso = Anisotropy3{120.0, 0.0, 0.0, 0.5, 0.4};
    m.structures.push_back(e);
    const ObjectId model = gwtest::add(p, m, "VarioWin fit");

    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.grid = Ref<GridDef>{grid};
    ctx.model = Ref<VariogramModel>{model};
    ctx.sill_policy = SillPolicy::Rescale;   // normal-score programs get the rescaled model

    const auto forms = variogram_forms();
    REQUIRE(forms.size() == 19);
    std::set<std::string> covered;
    QTemporaryDir tmp;
    for (const auto& op : forms) {
        INFO(op.id());
        const auto& vb = *op.bindings.variogram;
        auto b = Binder{}.bind(op, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        REQUIRE(b->runnable());
        convention::ToGslibOptions o;
        o.target_2d = vb.shape == VariogramShape::Gslib2d1Line;
        o.rescale_to_unit_sill = vb.normalize_sill;
        auto expected = convention::to_gslib(m, o);
        REQUIRE(expected.has_value());
        const bool two_d = o.target_2d;
        const auto blocks = blocks_of(op, b->values_json);
        REQUIRE_FALSE(blocks.empty());
        for (const auto& blk : blocks) check_same(blk, expected->value, two_d);
        // Bindings name the model and its revision.
        const std::string first = vb.shape == VariogramShape::CoregFixed      ? vb.secondary_structures
                                  : vb.shape == VariogramShape::IndicatorNested ? vb.per_cutoff
                                                                                : vb.structures;
        const auto* fb = b->binding(first);
        REQUIRE(fb);
        CHECK(fb->source == model);
        CHECK(fb->rev == p.revision_of(model));
        // Search radii follow the longest structure.
        if (op.bindings.search && op.bindings.search->radii) {
            double longest = 0;
            for (const auto& s : expected->value.structures) longest = std::max(longest, s.aa_hmax);
            CHECK(b->values_json[(*op.bindings.search->radii)[0]] == Approx(longest));
        }
        // The .par text reads back (WinGslib reader) to the same GSLIB model at float32 precision.
        auto text = write_par_text(op, b->values_json);
        REQUIRE(text.has_value());
        const fs::path pf = fs::path(tmp.path().toStdWString()) / (op.program() + ".par");
        { std::ofstream(pf, std::ios::binary) << *text; }
        QString err;
        auto back = readParFile(op.schema, QString::fromStdWString(pf.wstring()), &err);
        REQUIRE(back.has_value());
        for (const auto& blk : blocks_of(op, from_variant_map(*back))) check_same(blk, expected->value, two_d, 1e-7);
        covered.insert(op.program());
    }
    for (const char* must : {"kt3d", "sgsim", "sgsim_fc", "lusim", "sasim", "dssim", "dual3d", "bigaus", "vmodel",
                             "gammabar", "varscale", "kb2d", "ik3d", "sisim", "sisim_gs", "sisim_lm", "iksim",
                             "cokb3d", "newcokb3d"})
        CHECK(covered.contains(must));

    SECTION("a model edit re-binds every form; pinned forms keep their values") {
        VariogramModel m2 = m;
        m2.structures[0].length *= 1.5;
        REQUIRE(p.execute(replace_object(p, model, ObjectValue{m2})).has_value());
        auto expected = convention::to_gslib(m2);
        REQUIRE(expected.has_value());
        auto kt3d = gwtest::op("kt3d");
        auto b = Binder{}.bind(kt3d, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        check_same(blocks_of(kt3d, b->values_json).front(), expected->value, false);
        CHECK(b->binding("nst")->rev == p.revision_of(model));
        json pinned = {{"nst", 1}, {"c0", 1.0}};
        auto bp = Binder{}.bind(kt3d, ctx, p, pinned, {"nst"});
        REQUIRE(bp.has_value());
        CHECK(bp->values_json["nst"] == 1);
        CHECK(bp->binding("structures")->overridden);
    }
    SECTION("refusals surface on every form and block the run") {
        VariogramModel bad = m;
        bad.nugget_error = 1.0;
        REQUIRE(p.execute(replace_object(p, model, ObjectValue{bad})).has_value());
        for (const auto& op : forms) {
            INFO(op.id());
            auto b = Binder{}.bind(op, ctx, p, json::object(), {});
            REQUIRE(b.has_value());
            REQUIRE_FALSE(b->runnable());
            CHECK(detail_code(b->refusals.front().error) == "gw.convert.error_nugget");
            RunOrchestrator orch;
            JobContext job;
            auto r = orch.run(p, op, *b, job);
            REQUIRE_FALSE(r.has_value());
            CHECK(detail_code(r.error()) == "gw.convert.error_nugget");
        }
        CHECK(p.runs().empty());
    }
    SECTION("indicator model sets and coregionalization models bind their own shapes") {
        IndicatorModelSet set;
        set.cutoffs = {0.5, 1.5, 3.0, 8.0};
        for (std::size_t i = 0; i < set.cutoffs.size(); ++i) {
            VariogramModel mi = gwtest::unit_sill_model();
            for (auto& s : mi.structures) s.aniso.dip = 0.0;
            mi.structures[0].length = 8.0 + 4.0 * static_cast<double>(i);
            set.models.push_back(mi);
        }
        ctx.indicator_models = Ref<IndicatorModelSet>{gwtest::add(p, set, "ik models")};
        auto ik3d = gwtest::op("ik3d");
        auto b = Binder{}.bind(ik3d, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        REQUIRE(b->runnable());
        CHECK(b->values_json["ncut"] == 4);
        auto blocks = blocks_of(ik3d, b->values_json);
        REQUIRE(blocks.size() == 4);
        for (std::size_t i = 0; i < 4; ++i) {
            auto ei = convention::to_gslib(set.models[i]);
            REQUIRE(ei.has_value());
            check_same(blocks[i], ei->value, false);
        }
        CHECK(b->binding("thresholds")->source == ctx.indicator_models->id);

        CoregionalizationModel lmc;
        lmc.variables = {"Primary", "Secondary"};
        VariogramModel d1 = gwtest::unit_sill_model(), d2 = gwtest::unit_sill_model(), x = gwtest::unit_sill_model();
        for (auto* mm : {&d1, &d2, &x})
            for (auto& s : mm->structures) s.aniso.dip = 0.0;
        for (auto& s : d2.structures) s.sill *= 2.0;
        d2.nugget_micro *= 2.0;
        for (auto& s : x.structures) s.sill *= 0.5;
        x.nugget_micro *= 0.5;
        lmc.models = {{d1, x}, {x, d2}};
        ctx.coregionalization = Ref<CoregionalizationModel>{gwtest::add(p, lmc, "lmc")};
        auto cokb3d = gwtest::op("cokb3d");
        auto bc = Binder{}.bind(cokb3d, ctx, p, json::object(), {});
        REQUIRE(bc.has_value());
        REQUIRE(bc->runnable());
        auto cb = blocks_of(cokb3d, bc->values_json);
        REQUIRE(cb.size() == 2);
        check_same(cb[0], convention::to_gslib(d2)->value, false);   // secondary block
        check_same(cb[1], convention::to_gslib(d1)->value, false);   // residual block
        bool noted = false;
        for (const auto& n : bc->binding("secondaryStructures")->notes) noted = noted || n.find("MM2") != std::string::npos;
        CHECK(noted);
    }
}

TEST_CASE("link3_weights_and_trn", "[links][link3]") {
    ensure_qt_application();
    ServiceRegistry reg;
    register_engine_services(reg);
    JobContext job;
    Project p;
    Dataset d = gwtest::cluster_dataset();
    d.weights.clear();
    const ObjectId ds = gwtest::add(p, d, "cluster");

    // Native cell declustering → WeightSet on the dataset.
    auto declus = reg.create<IDeclusterer>(ids::kCellDeclus);
    REQUIRE(declus);
    DeclusParams dp;
    dp.variable = "Primary";
    dp.ncell = 24;
    dp.noff = 5;
    auto dout = declus->run(*p.get(Ref<Dataset>{ds}), dp, job);
    REQUIRE(dout.has_value());
    Dataset with_w = *p.get(Ref<Dataset>{ds});
    with_w.weights.push_back(dout->weights);
    REQUIRE(p.execute(replace_object(p, ds, ObjectValue{with_w})).has_value());

    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.weight_set = dout->weights.name;

    // Every form with a data.weight role gets the weight set's column in the export.
    int weighted = 0;
    for (const auto& f : list_operation_files(gwtest::schemas_dir())) {
        auto op = load_operation(f);
        REQUIRE(op.has_value());
        if (!op->bindings.data || op->bindings.data->weight.empty()) continue;
        INFO(op->id());
        auto b = Binder{}.bind(*op, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        REQUIRE(b->data_export.has_value());
        REQUIRE(b->data_export->weight_sets == std::vector<std::string>{dout->weights.name});
        const auto ncols = static_cast<std::int64_t>(with_w.columns.size());
        CHECK(b->values_json[op->bindings.data->weight] == ncols + 1);
        CHECK(b->binding(op->bindings.data->weight)->source == ds);
        // The exported table really has the weights in that column.
        Dataset shifted = with_w;
        auto t = geoeas::from_dataset(shifted, geoeas::PointExport{b->data_export->columns, b->data_export->weight_sets});
        REQUIRE(t.has_value());
        CHECK(t->columns[static_cast<std::size_t>(ncols)] == dout->weights.w);
        ++weighted;
    }
    CHECK(weighted >= 3);   // nscore, sgsim, sgsim_fc (+ any later schema)

    // Native weighted normal scores → TransformTable + Primary_ns column.
    auto ns = reg.create<ITransform>(ids::kNormalScore);
    REQUIRE(ns);
    NscoreParams np;
    np.variable = "Primary";
    np.weight_set = dout->weights.name;
    np.zmin = 0.0;
    np.zmax = 60.0;
    np.upper = {4, 1.5};
    auto nout = ns->forward(*p.get(Ref<Dataset>{ds}), np, job);
    REQUIRE(nout.has_value());
    const ObjectId table = gwtest::add(p, nout->table, "ns Primary", {{ds, p.revision_of(ds)}});
    Dataset with_ns = *p.get(Ref<Dataset>{ds});
    nout->scores.name = "Primary_ns";
    with_ns.columns.push_back(nout->scores);
    with_ns.transforms.push_back(Ref<TransformTable>{table});
    REQUIRE(p.execute(replace_object(p, ds, ObjectValue{with_ns})).has_value());
    ctx.transform = Ref<TransformTable>{table};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, gwtest::unit_sill_model(), "ns model")};
    ctx.grid = Ref<GridDef>{gwtest::add(p, gwtest::cluster_grid(), "grid")};

    SECTION("sgsim transforms with the same weights (itrans = 1 + iwt)") {
        for (const char* prog : {"sgsim", "sgsim_fc"}) {
            INFO(prog);
            auto op = gwtest::op(prog);
            auto b = Binder{}.bind(op, ctx, p, json::object(), {});
            REQUIRE(b.has_value());
            REQUIRE(b->runnable());
            const json& v = b->values_json;
            CHECK(v["itrans"] == 1);
            CHECK(v["iwt"] == static_cast<std::int64_t>(with_ns.columns.size() + 1));
            CHECK(v["ivrl"] == 3);
            CHECK(v["zmin"] == 0.0);
            CHECK(v["zmax"] == 60.0);
            CHECK(v["utail"] == 4);
            CHECK(v["utpar"] == 1.5);
            CHECK(b->binding("itrans")->source == table);
        }
    }
    SECTION("sgsim on my normal scores (itrans = 0, variable = Primary_ns)") {
        ctx.variables = {"Primary_ns"};
        auto op = gwtest::op("sgsim");
        auto b = Binder{}.bind(op, ctx, p, json{{"itrans", 0}}, {"itrans"});
        REQUIRE(b.has_value());
        CHECK(b->values_json["itrans"] == 0);
        CHECK(b->values_json["ivrl"] == static_cast<std::int64_t>(with_ns.columns.size()));
        // Outputs then hold normal scores: the itrans==0 realizations output is the expected one.
        bool expects_ns = false;
        for (const auto& o : op.bindings.outputs)
            if (o.kind == OutputKind::Realizations && *evaluate_condition(o.when, b->values_json))
                expects_ns = !o.back_transformed;
        CHECK(expects_ns);
    }
    SECTION("backtr gets the table as a .trn file with its tails") {
        auto op = gwtest::op("backtr");
        ctx.variables = {"Primary_ns"};
        auto b = Binder{}.bind(op, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        REQUIRE(b->transform_export.has_value());
        CHECK(b->transform_export->table == table);
        CHECK(b->values_json["transfile"] == "table.trn");
        CHECK(b->values_json["upperTailOption"] == 4);
        CHECK(b->values_json["zmax"] == 60.0);
        QTemporaryDir tmp;
        const fs::path f = fs::path(tmp.path().toStdWString()) / "t.trn";
        REQUIRE(importers::write_trn(f, nout->table).has_value());
        auto back = importers::trn(f);
        REQUIRE(back.has_value());
        REQUIRE(back->table.size() == nout->table.table.size());
        for (std::size_t i = 0; i < back->table.size(); ++i) {
            CHECK(back->table[i].first == Approx(nout->table.table[i].first).epsilon(1e-8));
            CHECK(back->table[i].second == Approx(nout->table.table[i].second).epsilon(1e-8));
        }
    }
    SECTION("ik3d cutoffs come from the declustered distribution") {
        auto op = gwtest::op("ik3d");
        auto b = Binder{}.bind(op, ctx, p, json{{"ncut", 3}}, {});
        REQUIRE(b.has_value());
        CHECK(b->values_json["gcdf"] == json({0.25, 0.5, 0.75}));
        CHECK(b->binding("thres")->notes.front().find("declustered") != std::string::npos);
    }
}
