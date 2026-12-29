// M5 (review integration-ui-project): the grid_inputs binding role
// (docs/schema-grammar.md section 5.3) and cokb3d MM1 (.par "when" entries).
//   parse / encode / role names; the GSLIB schemas that use it
//   binder: Grid band, GridStack realization, Dataset column; geometry and NaN
//           refusals; "when" false; pinned file; postik output geometry
//   orchestrator (fake_gslib): the staged file, the RunRecord binding, staleness
//           of the output when the source changes, prepare_rerun re-stages it
//   cokb3d MM1 fixture: reads, writes back the same parameter lines
#include "gslib_test_support.hpp"

#include "gw/gslib/par_import.hpp"
#include "gw/gslib/rerun.hpp"
#include "gw/gslib/roles.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/number_text.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>

#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// Locale-independent number parsing: the suite also runs under de_DE, where
// std::stod / std::strtod stop at the decimal point.
bool parse_c(const std::string& s, double& v) {
    const char* b = s.data();
    const char* e = s.data() + s.size();
    if (b != e && *b == '+') ++b;
    const auto res = gw::text::from_chars(b, e, v);
    return res.ec == std::errc{} && res.ptr == e;
}
double num(const std::string& s) {
    double v = std::numeric_limits<double>::quiet_NaN();
    return parse_c(s, v) ? v : std::numeric_limits<double>::quiet_NaN();
}

GridDef grid_3x2() {
    GridDef g;
    g.nx = 3;
    g.ny = 2;
    g.nz = 1;
    g.xmn = 10.5;
    g.ymn = 20.5;
    g.xsiz = 1.0;
    g.ysiz = 1.0;
    return g;
}

Grid drift_grid(const GridDef& g) {
    Grid out;
    out.def = g;
    out.band_names = {"estimate", "variance"};
    std::vector<double> e, v;
    for (std::int64_t i = 0; i < g.cell_count(); ++i) {
        e.push_back(100.0 + static_cast<double>(i) + 0.125);
        v.push_back(static_cast<double>(i) * 0.5);
    }
    out.bands = {e, v};
    return out;
}

Operation fake_gridin() {
    auto o = find_operation(fs::path(GW_FAKE_SCHEMAS_DIR), "fake_gridin");
    REQUIRE(o.has_value());
    return std::move(*o);
}

std::vector<std::string> lines_of(const fs::path& f) {
    std::ifstream in(f);
    std::vector<std::string> out;
    std::string l;
    while (std::getline(in, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(l);
    }
    return out;
}

const Refusal* refusal_with(const BoundParameters& b, std::string_view code) {
    for (const auto& r : b.refusals)
        if (detail_code(r.error) == code) return &r;
    return nullptr;
}

}  // namespace

TEST_CASE("grid_inputs binding: parse, encode, roles, schemas", "[gslib][M5]") {
    auto b = parse_bindings(json::parse(
        R"({"grid_inputs": [{"slot": "drift", "file": "extfl", "column": "iextve", "when": "ktype>=2", "label": "L"},
                            {"slot": "ccdf", "file": "distin", "all_bands": true, "missing": -9.9999}]})"));
    REQUIRE(b.has_value());
    REQUIRE(b->grid_inputs.size() == 2);
    CHECK(b->grid_inputs[0].slot == "drift");
    CHECK(b->grid_inputs[0].column == "iextve");
    CHECK(b->grid_inputs[0].when == "ktype>=2");
    CHECK(b->grid_inputs[1].all_bands);
    CHECK(b->grid_inputs[1].missing == -9.9999);
    auto again = parse_bindings(encode_bindings(*b));
    REQUIRE(again.has_value());
    CHECK(again->grid_inputs[1].file == "distin");
    CHECK(again->grid_inputs[0].label == "L");

    CHECK_FALSE(parse_bindings(json::parse(R"({"grid_inputs": [{"file": "f"}]})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"grid_inputs": [{"slot": "Bad", "file": "f"}]})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"grid_inputs": [{"slot": "a", "file": "f", "x": 1}]})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"grid_inputs": [{"slot": "a", "file": "f"}, {"slot": "a", "file": "g"}]})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"grid_inputs": [{"slot": "a", "file": "f", "when": "k ~ 2"}]})")));

    CHECK(role_name(Role::GridInputFile) == "grid_inputs.file");
    CHECK(role_from_name("grid_inputs.column") == Role::GridInputColumn);
    CHECK(role_group(Role::GridInputFile) == RoleGroup::GridInput);

    const std::map<std::string, std::vector<std::string>> expected = {
        {"kt3d", {"drift"}}, {"sgsim", {"secondary"}}, {"sgsim_fc", {"secondary"}}, {"cokb3d", {"secondary", "lvm"}},
        {"newcokb3d", {"secondary", "lvm"}}, {"postik", {"ccdf"}}, {"sisim_lm", {"prior"}}};
    for (const auto& [prog, slot_names] : expected) {
        auto op = gwtest::op(prog);
        INFO(prog);
        REQUIRE(op.bindings.grid_inputs.size() == slot_names.size());
        for (std::size_t i = 0; i < slot_names.size(); ++i) CHECK(op.bindings.grid_inputs[i].slot == slot_names[i]);
        // The staged file and its column stay linked when a .par is loaded.
        CHECK(par_project_inputs(op).contains(op.bindings.grid_inputs[0].file));
    }
}

TEST_CASE("grid input binder: a Grid band on kt3d's grid", "[gslib][M5]") {
    ensure_qt_application();
    Project p;
    const GridDef g = gwtest::cluster_grid();
    const ObjectId gd = gwtest::add(p, g, "grid");
    const ObjectId drift = gwtest::add(p, drift_grid(g), "drift");
    auto op = gwtest::op("kt3d");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gd};
    ctx.grid_inputs["drift"] = GridInputSource{drift, "variance", 0};

    // ktype 1: the drift file is not read, so the slot is not bound.
    auto ok = Binder{}.bind(op, ctx, p, json{{"ktype", 1}}, {"ktype"});
    REQUIRE(ok.has_value());
    CHECK(ok->grid_input_exports.empty());
    CHECK(ok->binding("extfl") == nullptr);

    auto b = Binder{}.bind(op, ctx, p, json{{"ktype", 3}}, {"ktype"});
    REQUIRE(b.has_value());
    INFO((b->refusals.empty() ? std::string() : b->refusals.front().error.message));
    REQUIRE(b->runnable());
    REQUIRE(b->grid_input_exports.size() == 1);
    const auto& gx = b->grid_input_exports.front();
    CHECK(gx.slot == "drift");
    CHECK(gx.field == "extfl");
    CHECK(gx.source.band == "variance");
    CHECK(gx.kind == ObjectKind::Grid);
    CHECK(b->values_json["extfl"] == "drift.dat");
    CHECK(b->values_json["iextve"] == 1);
    const FieldBinding* fb = b->binding("extfl");
    REQUIRE(fb);
    CHECK(fb->role == Role::GridInputFile);
    CHECK(fb->source == drift);
    CHECK(fb->rev == p.revision_of(drift));
    CHECK(std::find(fb->notes.begin(), fb->notes.end(), "band 'variance'") != fb->notes.end());
    CHECK(b->bindings_json()["iextve"]["role"] == "grid_inputs.column");

    // A drift node without a value is written as 1e30 (>= tmax: kt3d leaves the node unestimated).
    Grid holes = drift_grid(g);
    holes.bands[1][7] = std::numeric_limits<double>::quiet_NaN();
    const ObjectId holey = gwtest::add(p, holes, "drift with a hole");
    BindingContext hctx = ctx;
    hctx.grid_inputs["drift"] = GridInputSource{holey, "variance", 0};
    auto hb = Binder{}.bind(op, hctx, p, json{{"ktype", 3}}, {"ktype"});
    REQUIRE(hb.has_value());
    CHECK(hb->runnable());
    REQUIRE(hb->grid_input_exports.size() == 1);
    CHECK(hb->grid_input_exports[0].missing == 1.0e30);

    // No object for the slot: the form value stays, with a warning.
    BindingContext none = ctx;
    none.grid_inputs.clear();
    auto w = Binder{}.bind(op, none, p, json{{"ktype", 3}, {"extfl", "mydrift.dat"}}, {"ktype"});
    REQUIRE(w.has_value());
    CHECK(w->values_json["extfl"] == "mydrift.dat");
    CHECK(w->grid_input_exports.empty());

    // A pinned file keeps the user's file: nothing staged, nothing checked.
    auto pin = Binder{}.bind(op, ctx, p, json{{"ktype", 3}, {"extfl", "mine.dat"}}, {"ktype", "extfl"});
    REQUIRE(pin.has_value());
    CHECK(pin->values_json["extfl"] == "mine.dat");
    CHECK(pin->grid_input_exports.empty());
    REQUIRE(pin->binding("extfl"));
    CHECK(pin->binding("extfl")->overridden);
}

TEST_CASE("grid input binder: geometry, missing values and sources are checked", "[gslib][M5]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_gridin_binder");
    Project p;
    const GridDef g = gwtest::cluster_grid();
    const ObjectId gd = gwtest::add(p, g, "grid");
    GridDef other = g;
    other.nx += 1;
    const ObjectId wrong = gwtest::add(p, drift_grid(other), "wrong size");
    GridDef shifted = g;
    shifted.xmn += 0.5 * g.xsiz;
    const ObjectId moved = gwtest::add(p, drift_grid(shifted), "moved");
    Grid holes = drift_grid(g);
    holes.bands[0][3] = std::numeric_limits<double>::quiet_NaN();
    const ObjectId holey = gwtest::add(p, holes, "holes");
    auto op = gwtest::op("sgsim");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gd};
    auto bind = [&](GridInputSource s) {
        ctx.grid_inputs["secondary"] = std::move(s);
        auto b = Binder{}.bind(op, ctx, p, json{{"ktype", 2}}, {"ktype"});
        REQUIRE(b.has_value());
        return std::move(*b);
    };

    auto a = bind({wrong, "", 0});
    const Refusal* r = refusal_with(a, kGridInputGeometry);
    REQUIRE(r);
    CHECK(r->group == RoleGroup::GridInput);
    CHECK(r->error.message.find("wrong size") != std::string::npos);
    CHECK(r->error.message.find("the geometries must match") != std::string::npos);
    CHECK(refusal_with(bind({moved, "", 0}), kGridInputGeometry));
    auto h = bind({holey, "estimate", 0});
    REQUIRE(refusal_with(h, kGridInputMissing));
    CHECK(refusal_with(h, kGridInputMissing)->error.message.find("1 of ") != std::string::npos);
    CHECK(bind({holey, "variance", 0}).runnable());   // the other band has no hole
    CHECK(refusal_with(bind({holey, "nope", 0}), kMissingSource));
    CHECK(refusal_with(bind({gd, "", 0}), kMissingSource));   // a GridDef is not a grid input

    // GridStack: one realization; out of range is refused.
    auto st = GridStack::create(g, 2, dir / "s.gwgrid");
    REQUIRE(st.has_value());
    const ObjectId sid = gwtest::add(p, std::move(*st), "stack");
    auto s = bind({sid, "", 1});
    CHECK(s.runnable());
    REQUIRE(s.grid_input_exports.size() == 1);
    CHECK(s.grid_input_exports[0].kind == ObjectKind::GridStack);
    CHECK(s.grid_input_exports[0].source.realization == 1);
    CHECK(std::find(s.binding("lvmfl")->notes.begin(), s.binding("lvmfl")->notes.end(), "realization 2") !=
          s.binding("lvmfl")->notes.end());
    CHECK(refusal_with(bind({sid, "", 2}), kMissingSource));

    // Dataset: rows are the nodes; with X/Y roles the coordinates must be the node centres.
    Dataset nodes;
    nodes.name = "nodes";
    Column cx{"X", {}}, cy{"Y", {}}, cv{"drift", {}};
    for (std::int64_t iy = 0; iy < g.ny; ++iy)
        for (std::int64_t ix = 0; ix < g.nx; ++ix) {
            cx.values.push_back(g.xmn + static_cast<double>(ix) * g.xsiz);
            cy.values.push_back(g.ymn + static_cast<double>(iy) * g.ysiz);
            cv.values.push_back(static_cast<double>(ix + iy));
        }
    nodes.columns = {cx, cy, cv};
    nodes.roles[ColumnRole::X] = {0};
    nodes.roles[ColumnRole::Y] = {1};
    Dataset swapped = nodes;   // y fastest: not GSLIB order
    swapped.columns[0].values.swap(swapped.columns[1].values);
    const ObjectId nid = gwtest::add(p, nodes, "nodes");
    const ObjectId swid = gwtest::add(p, swapped, "swapped");
    auto d = bind({nid, "drift", 0});
    INFO((d.refusals.empty() ? std::string() : d.refusals.front().error.message));
    CHECK(d.runnable());
    CHECK(d.grid_input_exports.at(0).kind == ObjectKind::Dataset);
    CHECK(refusal_with(bind({swid, "drift", 0}), kGridInputGeometry));
    CHECK(refusal_with(bind({nid, "missing column", 0}), kMissingSource));
}

TEST_CASE("grid input binder: postik takes the ccdf grid's geometry for its output", "[gslib][M5]") {
    ensure_qt_application();
    Project p;
    GridDef g = grid_3x2();
    Grid ccdf;
    ccdf.def = g;
    ccdf.band_names = {"c1", "c2", "c3"};
    for (int k = 0; k < 3; ++k) ccdf.bands.emplace_back(static_cast<std::size_t>(g.cell_count()), 0.25 * (k + 1));
    ccdf.bands[2][1] = std::numeric_limits<double>::quiet_NaN();   // written as -9.9999 (unestimated)
    const ObjectId id = gwtest::add(p, ccdf, "ik3d");
    auto op = gwtest::op("postik");
    BindingContext ctx;
    auto nogrid = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(nogrid.has_value());
    CHECK_FALSE(nogrid->grid);
    ctx.grid_inputs["ccdf"] = GridInputSource{id, "", 0};
    auto b = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK(b->runnable());
    REQUIRE(b->grid);
    CHECK(*b->grid == g);
    REQUIRE(b->grid_input_exports.size() == 1);
    CHECK(b->grid_input_exports[0].all_bands);
    CHECK(b->grid_input_exports[0].missing == -9.9999);
    CHECK(b->values_json["distin"] == "ccdf.dat");
}

TEST_CASE("grid input staging: file, record, staleness and re-run", "[gslib][M5][rerun]") {
    ensure_qt_application();
    Project p;
    GslibEnvironment env;
    env.bin_dir = fs::path(GW_FAKE_BIN_DIR);
    env.stage_root = gwtest::work_dir("m5_gridin_stage_" + std::to_string(QCoreApplication::applicationPid()));
    const GridDef g = grid_3x2();
    const ObjectId gd = gwtest::add(p, g, "grid 3x2");
    const ObjectId drift = gwtest::add(p, drift_grid(g), "drift");
    auto op = fake_gridin();
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gd};
    ctx.grid_inputs["drift"] = GridInputSource{drift, "estimate", 0};
    auto b = Binder{}.bind(op, ctx, p, json{{"mode", 0}}, {});
    REQUIRE(b.has_value());
    REQUIRE(b->runnable());
    RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    INFO(r->message);
    REQUIRE(r->state == RunRecord::State::Succeeded);   // fake_gslib requires infile to exist
    REQUIRE(r->outputs.size() == 1);
    const ObjectId out = r->outputs[0];

    // The staged file: GeoEAS, one column, rows in grid order, exact values.
    const auto staged = lines_of(r->workdir / "drift.dat");
    REQUIRE(staged.size() == 3 + 6);
    CHECK(staged[0] == "drift");
    CHECK(staged[1].find('1') == 0);
    CHECK(staged[2] == "estimate");
    for (int i = 0; i < 6; ++i) CHECK(num(staged[static_cast<std::size_t>(3 + i)]) == 100.0 + i + 0.125);

    // The RunRecord names the source; it is a dependency of the output.
    const RunRecord* rec = p.get(Ref<RunRecord>{r->run});
    REQUIRE(rec);
    CHECK(rec->bindings["infile"]["role"] == "grid_inputs.file");
    CHECK(rec->bindings["infile"]["source"] == drift.to_string());
    const auto info = p.info(out);
    REQUIRE(info);
    CHECK(std::any_of(info->dependencies.begin(), info->dependencies.end(), [&](const Dependency& d) { return d.id == drift; }));
    CHECK_FALSE(p.is_stale(out));

    // The drift grid changes: the output turns stale; the re-run stages the new values.
    Grid changed = *p.get(Ref<Grid>{drift});
    for (auto& v : changed.bands[0]) v += 1000.0;
    REQUIRE(p.execute(replace_object(p, drift, ObjectValue{changed})).has_value());
    CHECK(p.is_stale(out));

    RerunBinding rb = rerun_binding(p, *rec, op);
    REQUIRE(rb.context.grid_inputs.contains("drift"));
    CHECK(rb.context.grid_inputs["drift"].object == drift);
    CHECK(rb.context.grid_inputs["drift"].band == "estimate");
    CHECK_FALSE(rb.context.data);   // a grid input is not the data role

    auto prep = prepare_rerun(p, r->run, op, orch);
    REQUIRE(prep.has_value());
    const auto restaged = lines_of(prep->stage / "drift.dat");
    REQUIRE(restaged.size() == 9);
    CHECK(num(restaged[3]) == 1100.125);
    auto outcome = orch.execute(*prep, job);
    auto r2 = orch.complete(p, std::move(*prep), std::move(outcome));
    REQUIRE(r2.has_value());
    CHECK(r2->state == RunRecord::State::Succeeded);
    CHECK(r2->outputs == std::vector<ObjectId>{out});
    CHECK_FALSE(p.is_stale(out));

    // The source removed: the re-run is refused.
    REQUIRE(p.execute(remove_object(p, drift)).has_value());
    auto gone = prepare_rerun(p, r2->run, op, orch);
    REQUIRE_FALSE(gone.has_value());
    CHECK(detail_code(gone.error()) == kRerunInputRemoved);
}

TEST_CASE("cokb3d MM1: the fixture reads and writes back without the residual block", "[gslib][par][M5]") {
    ensure_qt_application();
    for (const char* prog : {"cokb3d", "newcokb3d"}) {
        INFO(prog);
        auto op = gwtest::op(prog);
        auto r = read_par_file(op, gwtest::oracle_dir() / "cokb3d_coloc_mm1/cokb3d.par");
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.has_value());
        CHECK(r->values["imodel"] == 1);
        auto text = write_par_text(op, r->values, false);
        REQUIRE(text.has_value());
        // Every parameter line of the fixture, value for value, and nothing after the MM1 block.
        std::vector<std::vector<std::string>> want, got;
        auto tokens = [](const std::string& line, std::size_t n) {
            std::istringstream ss(line.substr(0, line.find('\\')));
            std::vector<std::string> t;
            std::string s;
            while (ss >> s && t.size() < n) t.push_back(s);
            return t;
        };
        const auto fixture = lines_of(gwtest::oracle_dir() / "cokb3d_coloc_mm1/cokb3d.par");
        std::istringstream written(*text);
        std::string line;
        bool started = false;
        std::vector<std::string> wl;
        while (std::getline(written, line))
            if (started) wl.push_back(line);
            else started = line.rfind("STAR", 0) == 0;
        std::size_t k = 0;
        while (k < fixture.size() && fixture[k].rfind("STAR", 0) != 0) ++k;
        std::vector<std::string> fl(fixture.begin() + static_cast<std::ptrdiff_t>(k + 1), fixture.end());
        while (!fl.empty() && fl.back().find_first_not_of(" \t") == std::string::npos) fl.pop_back();
        REQUIRE(wl.size() == fl.size());
        for (std::size_t i = 0; i < wl.size(); ++i) {
            const auto w = tokens(wl[i], 99);
            const auto f = tokens(fl[i], w.size());
            INFO("line " << i + 1 << ": '" << wl[i] << "' vs '" << fl[i] << "'");
            REQUIRE(f.size() == w.size());
            for (std::size_t j = 0; j < w.size(); ++j) {
                double a = 0.0, c = 0.0;
                if (parse_c(w[j], a) && parse_c(f[j], c)) CHECK(a == Approx(c));
                else CHECK(w[j] == f[j]);
            }
        }
        // MM2 still writes (and needs) the residual block.
        json mm2 = r->values;
        mm2["imodel"] = 2;
        auto full = complete_values(op, mm2);   // the residual block with its defaults
        REQUIRE(full.has_value());
        auto t2 = write_par_text(op, *full, false);
        REQUIRE(t2.has_value());
        CHECK(std::count(t2->begin(), t2->end(), '\n') == std::count(text->begin(), text->end(), '\n') + 4);
    }
}

// ---- M5 continuation: sasim secfl, anneal, trans, pfsim ----------------------------------

TEST_CASE("grid_inputs surface and realizations column/cells/explicit: parse, encode, roles", "[gslib][M5]") {
    auto b = parse_bindings(json::parse(
        R"({"realizations": {"file": "datafl", "n": ["nx", "ny", "nz"], "column": "ivrd", "cells": "nxyz", "explicit": true},
            "grid_inputs": [{"slot": "secondary", "file": "secfl", "surface": "vertAvgFlag==1"}]})"));
    REQUIRE(b.has_value());
    CHECK(b->realizations->column == "ivrd");
    CHECK(b->realizations->cells == "nxyz");
    CHECK(b->realizations->explicit_only);
    CHECK(b->grid_inputs[0].surface == "vertAvgFlag==1");
    auto again = parse_bindings(encode_bindings(*b));
    REQUIRE(again.has_value());
    CHECK(again->realizations->cells == "nxyz");
    CHECK(again->realizations->explicit_only);
    CHECK(again->grid_inputs[0].surface == "vertAvgFlag==1");
    CHECK_FALSE(parse_bindings(json::parse(R"({"realizations": {"file": "f", "explicit": 1}})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"grid_inputs": [{"slot": "a", "file": "f", "surface": "v ~ 1"}]})")));
    CHECK(role_from_name("realizations.column") == Role::RealizationsColumn);
    CHECK(role_name(Role::RealizationsCells) == "realizations.cells");
    CHECK(role_group(Role::RealizationsCells) == RoleGroup::Realizations);

    for (const auto& [prog, slot] : std::map<std::string, std::string>{{"sasim", "secondary"}, {"anneal", "training"}, {"pfsim", "ccdf"}}) {
        INFO(prog);
        auto op = gwtest::op(prog);
        REQUIRE(op.bindings.grid_inputs.size() == 1);
        CHECK(op.bindings.grid_inputs[0].slot == slot);
        CHECK(par_project_inputs(op).contains(op.bindings.grid_inputs[0].file));
    }
    for (const char* prog : {"anneal", "pfsim", "trans"}) CHECK(gwtest::op(prog).bindings.realizations);
    CHECK(gwtest::op("trans").bindings.realizations->explicit_only);
    CHECK(par_project_inputs(gwtest::op("trans")).contains("nxyz"));
}

TEST_CASE("grid input binder: sasim reads nz layers, or one layer with vertical averaging", "[gslib][M5]") {
    ensure_qt_application();
    Project p;
    GridDef g = grid_3x2();
    g.nz = 4;
    g.zmn = 0.5;
    g.zsiz = 1.0;
    GridDef layer = g;
    layer.nz = 1;
    layer.zmn = 12.0;   // z of a 2-D map is not compared
    const ObjectId gd = gwtest::add(p, g, "grid 3x2x4");
    const ObjectId vol = gwtest::add(p, drift_grid(g), "seismic volume");
    const ObjectId map = gwtest::add(p, drift_grid(layer), "seismic map");
    auto op = gwtest::op("sasim");
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gd};
    auto bind = [&](ObjectId src, int vertavg) {
        ctx.grid_inputs["secondary"] = GridInputSource{src, "estimate", 0};
        auto b = Binder{}.bind(op, ctx, p, json{{"vertAvgFlag", vertavg}, {"icsecmod", 4}}, {"vertAvgFlag"});
        REQUIRE(b.has_value());
        return std::move(*b);
    };
    auto avg = bind(map, 1);
    INFO((avg.refusals.empty() ? std::string() : avg.refusals.front().error.message));
    REQUIRE(avg.runnable());
    CHECK(avg.values_json["secfl"] == "secondary.dat");
    CHECK(avg.values_json["icsecmod"] == 1);
    const auto& notes = avg.binding("secfl")->notes;
    CHECK(std::find(notes.begin(), notes.end(), "one layer (3 x 2)") != notes.end());
    CHECK(bind(vol, 0).runnable());
    const BoundParameters vol_avg = bind(vol, 1);   // averaging: one layer expected
    const Refusal* r = refusal_with(vol_avg, kGridInputGeometry);
    REQUIRE(r);
    CHECK(r->error.message.find("reads one layer of") != std::string::npos);
    CHECK(refusal_with(bind(map, 0), kGridInputGeometry));                // no averaging: nz layers expected

    // A Dataset with one row per (x, y) node, in GSLIB order.
    Dataset rows;
    rows.columns = {Column{"v", std::vector<double>(6, 1.0)}};
    const ObjectId rid = gwtest::add(p, rows, "map rows");
    ctx.grid_inputs["secondary"] = GridInputSource{rid, "v", 0};
    auto d = Binder{}.bind(op, ctx, p, json{{"vertAvgFlag", 1}}, {"vertAvgFlag"});
    REQUIRE(d.has_value());
    CHECK(d->runnable());
    auto d3 = Binder{}.bind(op, ctx, p, json{{"vertAvgFlag", 0}}, {"vertAvgFlag"});
    REQUIRE(d3.has_value());
    CHECK(refusal_with(*d3, kGridInputGeometry));   // 6 rows, 24 nodes
}

TEST_CASE("grid input binder: pfsim and anneal take the GridStack's geometry", "[gslib][M5]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_gridin_pfsim");
    Project p;
    const GridDef g = grid_3x2();
    auto st = GridStack::create(g, 3, dir / "p.gwgrid");
    REQUIRE(st.has_value());
    const ObjectId sid = gwtest::add(p, std::move(*st), "p-fields");
    const ObjectId ccdf = gwtest::add(p, drift_grid(g), "kt3d");
    GridDef other = g;
    other.ny = 3;
    const ObjectId wrong = gwtest::add(p, drift_grid(other), "3x3");

    auto pf = gwtest::op("pfsim");
    BindingContext ctx;
    ctx.realizations_input = Ref<GridStack>{sid};
    ctx.grid_inputs["ccdf"] = GridInputSource{ccdf, "", 0};
    auto b = Binder{}.bind(pf, ctx, p, json{{"ipcol", 3}}, {});
    REQUIRE(b.has_value());
    INFO((b->refusals.empty() ? std::string() : b->refusals.front().error.message));
    REQUIRE(b->runnable());
    CHECK(b->values_json["ipcol"] == 1);
    CHECK(b->values_json["nsim"] == 3);
    CHECK(b->values_json["nx"] == 3);
    CHECK(b->values_json["ny"] == 2);
    CHECK(b->values_json["condDistFile"] == "ccdf.dat");
    CHECK(b->grid_input_exports.at(0).all_bands);
    REQUIRE(b->grid);
    CHECK(*b->grid == g);
    CHECK(b->binding("ipcol")->role == Role::RealizationsColumn);

    ctx.grid_inputs["ccdf"] = GridInputSource{wrong, "", 0};
    auto w = Binder{}.bind(pf, ctx, p, json::object(), {});
    REQUIRE(w.has_value());
    CHECK(refusal_with(*w, kGridInputGeometry));

    // Without a stack the grid input gives the geometry; nx/ny/nz of the form must agree.
    BindingContext nostack;
    nostack.grid_inputs["ccdf"] = GridInputSource{ccdf, "", 0};
    auto mism = Binder{}.bind(pf, nostack, p, json{{"nx", 50}, {"ny", 2}, {"nz", 1}}, {});
    REQUIRE(mism.has_value());
    REQUIRE(refusal_with(*mism, kGridInputGeometry));
    CHECK(refusal_with(*mism, kGridInputGeometry)->error.message.find("nx = 50") != std::string::npos);
    auto okn = Binder{}.bind(pf, nostack, p, json{{"nx", 3}, {"ny", 2}, {"nz", 1}}, {});
    REQUIRE(okn.has_value());
    CHECK(okn->runnable());
    REQUIRE(okn->grid);
    CHECK(*okn->grid == g);

    auto an = gwtest::op("anneal");
    BindingContext actx;
    actx.realizations_input = Ref<GridStack>{sid};
    actx.grid_inputs["training"] = GridInputSource{ccdf, "estimate", 0};
    auto a = Binder{}.bind(an, actx, p, json::object(), {});
    REQUIRE(a.has_value());
    CHECK(a->runnable());
    CHECK(a->values_json["simFile1"] == "realiz.dat");
    CHECK(a->values_json["simFile2"] == "training.dat");
    CHECK(a->values_json["nreal"] == 3);
    actx.grid_inputs["training"] = GridInputSource{wrong, "estimate", 0};
    auto aw = Binder{}.bind(an, actx, p, json::object(), {});
    REQUIRE(aw.has_value());
    CHECK(refusal_with(*aw, kGridInputGeometry));
}

TEST_CASE("realizations binder: trans uses a GridStack only when it is chosen", "[gslib][M5]") {
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_trans_bind");
    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const GridDef g = grid_3x2();
    auto st = GridStack::create(g, 2, dir / "r.gwgrid");
    REQUIRE(st.has_value());
    const ObjectId sid = gwtest::add(p, std::move(*st), "realizations");
    auto op = gwtest::op("trans");

    BindingContext ctx = BindingContext::from_active(p);
    ctx.data = Ref<Dataset>{ds};
    REQUIRE(ctx.realizations_input);
    CHECK(ctx.realizations_input_is_default);
    auto pts = Binder{}.bind(op, ctx, p, json::object(), {});
    REQUIRE(pts.has_value());
    CHECK(pts->data_export);
    CHECK_FALSE(pts->realizations_export);
    CHECK(pts->binding("datafl")->role == Role::DataFile);
    CHECK_FALSE(pts->grid);   // the output stays in the run directory

    ctx.realizations_input_is_default = false;   // chosen (Toolbox picker, --stack)
    auto r = Binder{}.bind(op, ctx, p, json{{"ivrd", 3}, {"nxyz", 1000}}, {});
    REQUIRE(r.has_value());
    REQUIRE(r->runnable());
    CHECK_FALSE(r->data_export);
    REQUIRE(r->realizations_export);
    CHECK(r->binding("datafl")->role == Role::RealizationsFile);
    CHECK(r->binding("datafl")->source == sid);
    CHECK(r->values_json["ivrd"] == 1);
    CHECK(r->values_json["nxyz"] == 6);
    CHECK(r->values_json["nsim"] == 2);
    CHECK(r->values_json["nx"] == 3);
    REQUIRE(r->grid);
    CHECK(*r->grid == g);
    CHECK(std::any_of(r->warnings.begin(), r->warnings.end(),
                      [](const std::string& w) { return w.find("the active dataset is not used") != std::string::npos; }));
}
