// E18 / D38 leftovers: the dual3d, fluvsim and anneal outputs.
//   bindings   outputs[].headerless / stratigraphic_z / snapshots and unimported[]
//              parse, encode and are used by the three schemas
//   importers  headerless_grid (dual3d), stratigraphic_grid (fluvsim),
//              snapshot_counts + last_snapshots (anneal), on small synthetic files
//   binder     unimported outputs are named in the warnings (Toolbox, run notes)
//   orchestrator  prepare -> synthetic output files in the stage -> complete():
//              the imported objects, their geometry and the run notes (the
//              program is a renamed fake_gslib that is never executed)
#include "gslib_test_support.hpp"

#include "gw/gslib/importers.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

void write_file(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
    REQUIRE(static_cast<bool>(out));
}

bool has_note(const std::vector<std::string>& notes, std::string_view part) {
    return std::any_of(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(part) != std::string::npos; });
}

GridDef grid_3x2() {
    GridDef g;
    g.nx = 3;
    g.ny = 2;
    g.xmn = 10.5;
    g.ymn = 20.5;
    g.xsiz = 1.0;
    g.ysiz = 2.0;
    return g;
}

// The anneal console of a real run (3 realizations, reportInterval 3, maxIterations 8,
// tolerance 0.03): 5, 8 and 8 iterations.
std::vector<std::string> anneal_console() {
    std::vector<std::string> c = {" ANNEAL - GSLIB2-OPT v 2026.1 (64-bit, OpenMP)", "There are  2 rock types:"};
    for (int k : {5, 8, 8})
        for (int i = 1; i <= k; ++i) {
            char buf[80];
            std::snprintf(buf, sizeof buf, " Working on %2d objective function:  0.050345678", i);
            c.emplace_back(buf);
        }
    c.emplace_back(" ANNEAL - GSLIB2-OPT v 2026.1 Finished");
    return c;
}

// Prepares runs with a renamed fake_gslib (never executed): the test writes the
// output files into the stage and completes the run with a made-up console.
struct Fixture {
    Project p;
    GslibEnvironment env;
    explicit Fixture(const std::string& name) {
        ensure_qt_application();
        const std::string tag = name + "_" + std::to_string(QCoreApplication::applicationPid());
        const fs::path bin = gwtest::work_dir("e18_bin_" + tag);
#ifdef _WIN32
        const std::string ext = ".exe";
#else
        const std::string ext;
#endif
        for (const char* prog : {"dual3d", "fluvsim", "anneal"}) {
            std::error_code ec;
            fs::copy_file(fs::path(GW_FAKE_BIN_DIR) / ("fake_stdin" + ext), bin / (std::string(prog) + ext),
                          fs::copy_options::overwrite_existing, ec);
            REQUIRE_FALSE(ec);
        }
        env.bin_dir = bin;
        env.stage_root = gwtest::work_dir("e18_stage_" + tag);
    }
    BoundParameters bind(const Operation& op, const BindingContext& ctx, json user = json::object(),
                         std::set<std::string> pins = {}) {
        auto b = Binder{}.bind(op, ctx, p, std::move(user), std::move(pins));
        REQUIRE(b.has_value());
        INFO((b->refusals.empty() ? std::string() : b->refusals.front().error.message));
        REQUIRE(b->runnable());
        return std::move(*b);
    }
    // files: field -> content, written under the field's final file name.
    RunResult complete(const Operation& op, const BoundParameters& b, const std::map<std::string, std::string>& files,
                       std::vector<std::string> console = {}) {
        RunOrchestrator orch(env);
        auto prep = orch.prepare(p, op, b);
        REQUIRE(prep.has_value());
        for (const auto& [field, text] : files) write_file(prep->stage / prep->values.at(field).get<std::string>(), text);
        ProcessOutcome outcome;
        outcome.started = true;
        outcome.console = std::move(console);
        auto r = orch.complete(p, std::move(*prep), std::move(outcome));
        REQUIRE(r.has_value());
        INFO(r->message);
        REQUIRE(r->state == RunRecord::State::Succeeded);
        return std::move(*r);
    }
    const RunRecord& record(const RunResult& r) const {
        const RunRecord* rec = p.get(Ref<RunRecord>{r.run});
        REQUIRE(rec);
        return *rec;
    }
};

const GridStack* stack_output(const Project& p, const RunResult& r) {
    for (const ObjectId& id : r.outputs)
        if (const GridStack* s = p.get(Ref<GridStack>{id})) return s;
    return nullptr;
}

ObjectId add_stack(Project& p, const GridDef& g, std::int64_t nreal, const fs::path& file) {
    auto st = GridStack::create(g, nreal, file);
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < nreal; ++r) {
        std::vector<float> v;
        for (std::int64_t i = 0; i < g.cell_count(); ++i) v.push_back(static_cast<float>((i + r) % 2));
        REQUIRE(st->write(r, v).has_value());
    }
    return gwtest::add(p, std::move(*st), "initial images");
}

}  // namespace

// ---- bindings --------------------------------------------------------------------------------

TEST_CASE("E18 bindings: headerless, stratigraphic_z, snapshots and unimported parse and encode", "[gslib][E18]") {
    const json j = json::parse(R"({
        "grid": {"x": ["nx", "xmn", "xsiz"], "y": ["ny", "ymn", "ysiz"]},
        "outputs": [
            {"field": "a", "kind": "grid", "grid": "grid", "bands": ["estimate"], "when": "k==0", "headerless": true},
            {"field": "b", "kind": "realizations", "grid": "grid", "count": "n", "back_transformed": true, "stratigraphic_z": "nz"},
            {"field": "c", "kind": "realizations", "grid": "grid", "count": "n", "back_transformed": true,
             "snapshots": {"interval": "every", "iterations": "maxit"}}
        ],
        "unimported": [
            {"field": "a", "when": "k>0", "note": "jackknife rows"},
            {"field": "d", "note": "geometry"}
        ]
    })");
    auto b = parse_bindings(j);
    REQUIRE(b.has_value());
    REQUIRE(b->outputs.size() == 3);
    CHECK(b->outputs[0].headerless);
    CHECK(b->outputs[1].stratigraphic_z == "nz");
    REQUIRE(b->outputs[2].snapshots);
    CHECK(b->outputs[2].snapshots->interval == "every");
    CHECK(b->outputs[2].snapshots->iterations == "maxit");
    REQUIRE(b->unimported.size() == 2);
    CHECK(b->unimported[0].when == "k>0");
    CHECK(b->unimported[1].note == "geometry");
    CHECK(encode_bindings(*b) == j);

    auto rejects = [](const char* text) {
        auto r = parse_bindings(json::parse(text));
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == "gw.gslib.bad_binding");
    };
    rejects(R"({"outputs": [{"field": "a", "kind": "realizations", "grid": "grid", "count": "n", "headerless": true}]})");
    rejects(R"({"outputs": [{"field": "a", "kind": "grid", "headerless": true}]})");
    rejects(R"({"outputs": [{"field": "a", "kind": "grid", "grid": "grid", "headerless": 1}]})");
    rejects(R"({"outputs": [{"field": "a", "kind": "grid", "grid": "grid", "stratigraphic_z": "nz"}]})");
    rejects(R"({"outputs": [{"field": "a", "kind": "realizations", "grid": "grid", "count": "n", "snapshots": {"interval": "i"}}]})");
    rejects(R"({"outputs": [{"field": "a", "kind": "realizations", "grid": "grid", "count": "n",
                "snapshots": {"interval": "i", "iterations": "m", "every": "x"}}]})");
    rejects(R"({"outputs": [{"field": "a", "kind": "realizations", "grid": "grid", "count": "n", "stratigraphic_z": "nz",
                "snapshots": {"interval": "i", "iterations": "m"}}]})");
    rejects(R"({"unimported": [{"field": "a"}]})");
    rejects(R"({"unimported": [{"field": "a", "note": ""}]})");
    rejects(R"({"unimported": [{"field": "a", "note": "x", "other": 1}]})");
    rejects(R"({"unimported": {"field": "a", "note": "x"}})");
    auto bad_when = parse_bindings(json::parse(R"({"unimported": [{"field": "a", "note": "x", "when": "k>>0"}]})"));
    CHECK_FALSE(bad_when.has_value());
}

TEST_CASE("E18 schemas: dual3d, fluvsim and anneal declare their outputs", "[gslib][E18][schemas]") {
    const auto dual = gwtest::op("dual3d");
    REQUIRE(dual.bindings.outputs.size() == 1);
    CHECK(dual.bindings.outputs[0].kind == OutputKind::Grid);
    CHECK(dual.bindings.outputs[0].headerless);
    CHECK(dual.bindings.outputs[0].when == "koption==0");
    REQUIRE(dual.bindings.unimported.size() == 1);
    CHECK(dual.bindings.unimported[0].when == "koption>0");

    const auto fl = gwtest::op("fluvsim");
    REQUIRE(fl.bindings.outputs.size() == 1);
    CHECK(fl.bindings.outputs[0].kind == OutputKind::Realizations);
    CHECK(fl.bindings.outputs[0].stratigraphic_z == "nz");
    CHECK(fl.bindings.outputs[0].back_transformed);
    CHECK_FALSE(fl.bindings.grid->z);   // the active grid's Z is not fluvsim's
    CHECK(fl.bindings.unimported.size() == 4);

    const auto an = gwtest::op("anneal");
    REQUIRE(an.bindings.outputs.size() == 1);
    REQUIRE(an.bindings.outputs[0].snapshots);
    CHECK(an.bindings.outputs[0].snapshots->interval == "reportInterval");
    CHECK(an.bindings.outputs[0].snapshots->iterations == "maxIterations");
    CHECK(an.bindings.outputs[0].count == "nreal");
}

// ---- importers -------------------------------------------------------------------------------

TEST_CASE("E18 importers: a grid file without a header (dual3d)", "[gslib][E18][importers]") {
    const fs::path dir = gwtest::work_dir("e18_headerless");
    const GridDef g = grid_3x2();
    // gfortran list-directed output, CRLF; two values on one line and 1e21 (no value) are accepted.
    write_file(dir / "d.out", "   5.012085    \r\n   5.135046    \r\n 7.237418 8.647495\r\n   1.0E+21\r\n  -0.25    \r\n\r\n");
    auto r = importers::headerless_grid(dir / "d.out", g, "estimate");
    REQUIRE(r.has_value());
    CHECK(r->def == g);
    REQUIRE(r->band_names == std::vector<std::string>{"estimate"});
    REQUIRE(r->bands.size() == 1);
    const auto& v = r->bands[0];
    REQUIRE(v.size() == 6);
    CHECK(v[0] == Approx(5.012085));
    CHECK(v[3] == Approx(8.647495));
    CHECK(std::isnan(v[4]));
    CHECK(v[5] == -0.25);

    write_file(dir / "short.out", "1\n2\n3\n");
    auto s = importers::headerless_grid(dir / "short.out", g, "estimate");
    REQUIRE_FALSE(s.has_value());
    CHECK(s.error().message.find("3 values, the grid has 6 nodes") != std::string::npos);
    // A GeoEAS file is not headerless: its title line is refused.
    write_file(dir / "geoeas.out", "title\n1\nvalue\n1\n2\n3\n4\n5\n6\n");
    auto h = importers::headerless_grid(dir / "geoeas.out", g, "estimate");
    REQUIRE_FALSE(h.has_value());
    CHECK(h.error().message.find("line 1") != std::string::npos);
    CHECK_FALSE(importers::headerless_grid(dir / "missing.out", g, "estimate").has_value());
}

TEST_CASE("E18 importers: the stratigraphic Z axis of fluvsim", "[gslib][E18][importers]") {
    const GridDef xy = grid_3x2();
    const GridDef s = importers::stratigraphic_grid(xy, 20);
    CHECK(s.nx == 3);
    CHECK(s.ny == 2);
    CHECK(s.xmn == 10.5);
    CHECK(s.ysiz == 2.0);
    CHECK(s.nz == 20);
    CHECK(s.zsiz == Approx(0.05));
    CHECK(s.zmn == Approx(0.025));
    CHECK(s.validate().has_value());
}

TEST_CASE("E18 importers: anneal snapshot counts from the console", "[gslib][E18][importers]") {
    // anneal.f: K iterations -> (K - 1) / interval + 1 snapshots (5 -> 2, 8 -> 3 with interval 3).
    auto c = importers::snapshot_counts(anneal_console(), 3, 3, 8);
    REQUIRE(c.has_value());
    CHECK(*c == std::vector<std::int64_t>{2, 3, 3});
    // interval >= maxIterations: one snapshot each, the console is not needed.
    CHECK(importers::snapshot_counts({}, 4, 10, 5) == std::vector<std::int64_t>{1, 1, 1, 1});
    CHECK(importers::snapshot_counts({}, 2, 5, 5) == std::vector<std::int64_t>{1, 1});
    // The console must show exactly nreal realizations with consecutive iterations.
    CHECK_FALSE(importers::snapshot_counts(anneal_console(), 2, 3, 8).has_value());
    CHECK_FALSE(importers::snapshot_counts({}, 1, 3, 8).has_value());
    CHECK_FALSE(importers::snapshot_counts({" Working on  2 objective function: 1.0"}, 1, 3, 8).has_value());
    CHECK_FALSE(importers::snapshot_counts({" Working on  1 objective function: 1.0", " Working on  3 objective function: 1.0"}, 1, 1, 8)
                    .has_value());
    CHECK_FALSE(importers::snapshot_counts(anneal_console(), 3, 3, 6).has_value());   // more iterations than allowed
    CHECK_FALSE(importers::snapshot_counts(anneal_console(), 3, 0, 8).has_value());
    CHECK_FALSE(importers::snapshot_counts(anneal_console(), 3, 3, 0).has_value());
    // i2 format: iterations from 100 on print as "**".
    std::vector<std::string> long_run;
    for (int i = 1; i <= 120; ++i) {
        char buf[80];
        if (i < 100) std::snprintf(buf, sizeof buf, " Working on %2d objective function:  0.5", i);
        else std::snprintf(buf, sizeof buf, " Working on ** objective function:  0.5");
        long_run.emplace_back(buf);
    }
    CHECK(importers::snapshot_counts(long_run, 1, 10, 200) == std::vector<std::int64_t>{12});
    long_run[50] = " Working on ** objective function:  0.5";
    CHECK_FALSE(importers::snapshot_counts(long_run, 1, 10, 200).has_value());
}

TEST_CASE("E18 importers: the last snapshot of each realization", "[gslib][E18][importers]") {
    const fs::path dir = gwtest::work_dir("e18_snapshots");
    GridDef g;
    g.nx = 2;
    g.ny = 2;
    // Block b holds 10*b + cell; realizations have 2, 1 and 3 snapshots (blocks 0-1, 2, 3-5).
    std::string text = "ANNEAL SIMULATIONS: training\n1\nsimulation\n";
    for (int b = 0; b < 6; ++b)
        for (int i = 0; i < 4; ++i) text += "  " + std::to_string(10 * b + i) + "\n";
    write_file(dir / "a.out", text);
    auto st = importers::last_snapshots(dir / "a.out", g, {2, 1, 3}, std::nullopt, dir / "a.gwgrid");
    REQUIRE(st.has_value());
    REQUIRE(st->realizations() == 3);
    CHECK(st->def() == g);
    const std::vector<float> want[3] = {{10, 11, 12, 13}, {20, 21, 22, 23}, {50, 51, 52, 53}};
    for (std::int64_t r = 0; r < 3; ++r) {
        auto v = st->read(r);
        REQUIRE(v.has_value());
        CHECK(*v == want[r]);
    }
    // Empty counts: one realization, the file's last block.
    auto one = importers::last_snapshots(dir / "a.out", g, {}, std::nullopt, dir / "one.gwgrid");
    REQUIRE(one.has_value());
    REQUIRE(one->realizations() == 1);
    CHECK(*one->read(0) == want[2]);
    // The record count must match the snapshot counts exactly.
    auto more = importers::last_snapshots(dir / "a.out", g, {2, 1, 2}, std::nullopt, dir / "m.gwgrid");
    REQUIRE_FALSE(more.has_value());
    CHECK(more.error().message.find("5 snapshot(s) x 4 cells") != std::string::npos);
    auto fewer = importers::last_snapshots(dir / "a.out", g, {2, 2, 3}, std::nullopt, dir / "f.gwgrid");
    REQUIRE_FALSE(fewer.has_value());
    CHECK(fewer.error().message.find("24 records") != std::string::npos);
    CHECK_FALSE(importers::last_snapshots(dir / "a.out", g, {2, 0, 4}, std::nullopt, dir / "z.gwgrid").has_value());
    write_file(dir / "partial.out", text + "  99\n");
    CHECK_FALSE(importers::last_snapshots(dir / "partial.out", g, {}, std::nullopt, dir / "p.gwgrid").has_value());
    write_file(dir / "bad.out", "t\n1\nv\n1\nx\n3\n4\n");
    CHECK_FALSE(importers::last_snapshots(dir / "bad.out", g, {}, std::nullopt, dir / "b.gwgrid").has_value());
    write_file(dir / "header.out", "t\n1\nv\n");
    CHECK_FALSE(importers::last_snapshots(dir / "header.out", g, {}, std::nullopt, dir / "h.gwgrid").has_value());
}

// ---- binder ----------------------------------------------------------------------------------

TEST_CASE("E18 binder: unimported outputs are named in the warnings", "[gslib][E18][binder]") {
    ensure_qt_application();
    Project p;
    auto warned = [](const BoundParameters& b, std::string_view part) { return has_note(b.warnings, part); };
    auto dual = gwtest::op("dual3d");
    auto j = Binder{}.bind(dual, BindingContext{}, p, json{{"koption", 1}}, {"koption"});
    REQUIRE(j.has_value());
    CHECK(warned(*j, "dual3d.out (outfl) is not imported, it stays in the run directory: the jackknife output"));
    CHECK(has_note(j->all_notes(), "jackknife output"));   // recorded in RunRecord::notes
    auto g = Binder{}.bind(dual, BindingContext{}, p, json{{"koption", 0}}, {"koption"});
    REQUIRE(g.has_value());
    CHECK_FALSE(warned(*g, "not imported"));

    auto fl = gwtest::op("fluvsim");
    auto f0 = Binder{}.bind(fl, BindingContext{}, p, json::object(), {});
    REQUIRE(f0.has_value());
    CHECK(warned(*f0, "fluvsim.geo (geofl) is not imported"));
    CHECK_FALSE(warned(*f0, "(pcurout)"));
    auto f1 = Binder{}.bind(fl, BindingContext{}, p, json{{"i2", 1}, {"i3", 1}, {"i4", 1}}, {"i2", "i3", "i4"});
    REQUIRE(f1.has_value());
    CHECK(warned(*f1, "fluvsim.vp (pcurout) is not imported"));
    CHECK(warned(*f1, "(pmapout)"));
    CHECK(warned(*f1, "(wellout)"));
}

// ---- orchestrator ----------------------------------------------------------------------------

TEST_CASE("E18 orchestrator: the headerless dual3d grid is imported on the bound grid", "[gslib][E18][orchestrator]") {
    Fixture f("dual3d");
    const GridDef g = grid_3x2();
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gwtest::add(f.p, g, "grid 3x2")};
    ctx.data = Ref<Dataset>{gwtest::add(f.p, gwtest::cluster_dataset(), "cluster")};
    ctx.model = Ref<VariogramModel>{gwtest::add(f.p, gwtest::aniso_model(), "model")};
    auto op = gwtest::op("dual3d");
    auto b = f.bind(op, ctx);
    CHECK(b.values_json["koption"] == 0);
    auto r = f.complete(op, b, {{"outfl", "   1.5    \r\n   2.5    \r\n   3.5    \r\n   4.5    \r\n   5.5    \r\n   6.5    \r\n"}});
    REQUIRE(r.outputs.size() == 1);
    const Grid* out = f.p.get(Ref<Grid>{r.outputs[0]});
    REQUIRE(out);
    CHECK(out->def == g);
    CHECK(out->band_names == std::vector<std::string>{"estimate"});
    CHECK(out->bands[0] == std::vector<double>{1.5, 2.5, 3.5, 4.5, 5.5, 6.5});
    CHECK(has_note(f.record(r).notes, "has no GeoEAS header; read as 6 values"));

    // A wrong value count fails the run, nothing is imported.
    RunOrchestrator orch(f.env);
    auto prep = orch.prepare(f.p, op, b);
    REQUIRE(prep.has_value());
    write_file(prep->stage / prep->values.at("outfl").get<std::string>(), "1\n2\n");
    ProcessOutcome outcome;
    outcome.started = true;
    auto bad = orch.complete(f.p, std::move(*prep), std::move(outcome));
    REQUIRE(bad.has_value());
    CHECK(bad->state == RunRecord::State::Failed);
    CHECK(bad->outputs.empty());

    // Jackknife: nothing is expected, the run succeeds with the note.
    auto jb = f.bind(op, ctx, json{{"koption", 1}}, {"koption"});
    auto jr = f.complete(op, jb, {{"outfl", "  1.0 2.0 0.0 5.0 5.1\n"}});
    CHECK(jr.outputs.empty());
    CHECK(has_note(f.record(jr).notes, "jackknife output"));
}

TEST_CASE("E18 orchestrator: fluvsim realizations get the stratigraphic Z and a run note", "[gslib][E18][orchestrator]") {
    Fixture f("fluvsim");
    const GridDef g = grid_3x2();
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gwtest::add(f.p, g, "grid 3x2")};
    auto op = gwtest::op("fluvsim");
    auto b = f.bind(op, ctx, json{{"nz", 4}, {"nsim", 2}, {"avgthick", 12.5}}, {"nz", "nsim", "avgthick"});
    std::string text = "FLUVSIM Realizations\n1\nfacies code\n";
    for (int r = 0; r < 2; ++r)
        for (int i = 0; i < 24; ++i) text += " " + std::to_string((i + r) % 5) + "\n";
    auto r = f.complete(op, b, {{"outfl", text}});
    const GridStack* st = stack_output(f.p, r);
    REQUIRE(st);
    REQUIRE(st->realizations() == 2);
    const GridDef& d = st->def();
    CHECK(d.nx == 3);
    CHECK(d.ny == 2);
    CHECK(d.xmn == g.xmn);
    CHECK(d.ysiz == g.ysiz);
    CHECK(d.nz == 4);
    CHECK(d.zsiz == 0.25);
    CHECK(d.zmn == 0.125);
    auto v = st->read(1);
    REQUIRE(v.has_value());
    CHECK((*v)[0] == 1.0f);
    CHECK((*v)[23] == 4.0f);
    const auto& notes = f.record(r).notes;
    CHECK(has_note(notes, "fluvsim: Z is the relative stratigraphic position in [0, 1), not an elevation: 4 layers"));
    CHECK(has_note(notes, "avgthick = 12.5 physical units"));
    CHECK(has_note(notes, "fluvsim.geo (geofl) is not imported"));
    const auto info = f.p.info(r.outputs.front());
    REQUIRE(info);
    CHECK(info->name.find("(stratigraphic Z)") != std::string::npos);
    CHECK(info->name.find("normal scores") == std::string::npos);
}

TEST_CASE("E18 orchestrator: anneal imports the final image of each realization", "[gslib][E18][orchestrator]") {
    Fixture f("anneal");
    GridDef g;
    g.nx = 2;
    g.ny = 2;
    g.xmn = 100.5;
    g.ymn = 200.5;
    const fs::path dir = gwtest::work_dir("e18_anneal_stack");
    BindingContext ctx;
    ctx.realizations_input = Ref<GridStack>{add_stack(f.p, g, 3, dir / "init.gwgrid")};
    Grid training;
    training.def = g;
    training.band_names = {"code"};
    training.bands = {{0.0, 1.0, 1.0, 0.0}};
    ctx.grid_inputs["training"] = GridInputSource{gwtest::add(f.p, training, "training image"), "code", 0};
    auto op = gwtest::op("anneal");
    auto b = f.bind(op, ctx, json{{"reportInterval", 3}, {"maxIterations", 8}}, {"reportInterval", "maxIterations"});
    CHECK(b.values_json["nreal"] == 3);
    REQUIRE(b.grid);
    CHECK(*b.grid == g);
    // 2 + 3 + 3 snapshots (anneal_console); block k holds 10*k + cell.
    std::string text = "ANNEAL SIMULATIONS: training image\n1\nsimulation\n";
    for (int k = 0; k < 8; ++k)
        for (int i = 0; i < 4; ++i) text += std::to_string(10 * k + i) + "\n";
    auto r = f.complete(op, b, {{"outfile", text}}, anneal_console());
    const GridStack* st = stack_output(f.p, r);
    REQUIRE(st);
    CHECK(st->def() == g);
    REQUIRE(st->realizations() == 3);
    CHECK(*st->read(0) == std::vector<float>{10, 11, 12, 13});
    CHECK(*st->read(1) == std::vector<float>{40, 41, 42, 43});
    CHECK(*st->read(2) == std::vector<float>{70, 71, 72, 73});
    CHECK(has_note(f.record(r).notes, "anneal: the last snapshot of each realization (its final image) imported; 8 snapshot(s)"));
    const auto info = f.p.info(r.outputs.front());
    REQUIRE(info);
    CHECK(info->name.find("(final images)") != std::string::npos);

    // A console that does not tell the counts: the run succeeds, the file stays, a note says why.
    auto b2 = f.bind(op, ctx, json{{"reportInterval", 3}, {"maxIterations", 8}}, {"reportInterval", "maxIterations"});
    auto r2 = f.complete(op, b2, {{"outfile", text}}, {" ANNEAL - GSLIB2-OPT v 2026.1 Finished"});
    CHECK(r2.outputs.empty());
    CHECK(has_note(f.record(r2).notes, "is not imported, it stays in the run directory: the console does not tell"));

    // reportInterval >= maxIterations: one snapshot per realization, no console needed.
    auto b3 = f.bind(op, ctx, json{{"reportInterval", 8}, {"maxIterations", 8}}, {"reportInterval", "maxIterations"});
    std::string three = "ANNEAL SIMULATIONS: training image\n1\nsimulation\n";
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 4; ++i) three += std::to_string(k) + "\n";
    auto r3 = f.complete(op, b3, {{"outfile", three}});
    const GridStack* st3 = stack_output(f.p, r3);
    REQUIRE(st3);
    CHECK(*st3->read(2) == std::vector<float>{2, 2, 2, 2});
}
