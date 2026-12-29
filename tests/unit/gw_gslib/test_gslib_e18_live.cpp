// Live (label gslib_live), E18 / D38 leftovers with the real GSLIB executables
// (skipped without them):
//   dual3d   koption 0: the headerless estimate file is imported as a Grid on the
//            bound grid, in file order; koption 1: the jackknife file stays, noted
//   fluvsim  facies realizations as a GridStack with the stratigraphic Z
//   anneal   3 realizations converging after different iteration counts: the
//            final image of each is imported (snapshots counted from the console)
#include "gslib_test_support.hpp"

#include "gw/gslib/importers.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <random>
#include <set>
#include <sstream>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

RunResult run(Project& p, const Operation& op, const BindingContext& ctx, const json& values,
              const std::set<std::string>& pins) {
    auto b = Binder{}.bind(op, ctx, p, values, pins);
    REQUIRE(b.has_value());
    INFO((b->refusals.empty() ? std::string() : b->refusals.front().error.message));
    REQUIRE(b->runnable());
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    JobContext job;
    auto r = orch.run(p, op, *b, job);
    REQUIRE(r.has_value());
    std::string tail;
    for (const auto& l : r->console) tail += l + "\n";
    INFO(op.program() << " " << r->message << "\n" << tail);
    REQUIRE(r->state == RunRecord::State::Succeeded);
    return std::move(*r);
}

const RunRecord& record(const Project& p, const RunResult& r) {
    const RunRecord* rec = p.get(Ref<RunRecord>{r.run});
    REQUIRE(rec);
    return *rec;
}

bool has_note(const std::vector<std::string>& notes, std::string_view part) {
    return std::any_of(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(part) != std::string::npos; });
}

// Every whitespace-separated number of a file after 'skip' header lines.
std::vector<double> numbers_of(const fs::path& f, int skip) {
    std::ifstream in(f);
    std::string line;
    for (int i = 0; i < skip; ++i) std::getline(in, line);
    std::vector<double> out;
    double v = 0.0;
    while (in >> v) out.push_back(v);
    return out;
}

fs::path output_file(const Project& p, const RunResult& r, const char* field) {
    return r.workdir / record(p, r).parameters.at(field).get<std::string>();
}

const GridStack* stack_output(const Project& p, const RunResult& r) {
    for (const ObjectId& id : r.outputs)
        if (const GridStack* s = p.get(Ref<GridStack>{id})) return s;
    return nullptr;
}

}  // namespace

TEST_CASE("live E18: dual3d estimates are imported as a Grid on the bound grid", "[gslib][live][E18]") {
    if (!gwtest::gslib_available("dual3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    GridDef g = gwtest::cluster_grid();
    g.nx = 20;
    g.ny = 15;
    g.xmn = 2.5;
    g.ymn = 2.5;
    g.xsiz = g.ysiz = 2.5;
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gwtest::add(p, g, "grid")};
    ctx.data = Ref<Dataset>{gwtest::add(p, gwtest::cluster_dataset(), "cluster")};
    ctx.model = Ref<VariogramModel>{gwtest::add(p, gwtest::aniso_model(), "model")};
    auto op = gwtest::op("dual3d");
    auto r = run(p, op, ctx, json{{"koption", 0}, {"ktype", 1}}, {"koption", "ktype"});
    REQUIRE(r.outputs.size() == 1);
    const Grid* out = p.get(Ref<Grid>{r.outputs[0]});
    REQUIRE(out);
    CHECK(out->def == g);
    CHECK(out->band_names == std::vector<std::string>{"estimate"});
    const auto file = numbers_of(output_file(p, r, "outfl"), 0);   // no header
    REQUIRE(file.size() == static_cast<std::size_t>(g.cell_count()));
    const auto& est = out->bands[0];
    for (std::size_t i = 0; i < file.size(); ++i) CHECK(est[i] == file[i]);
    CHECK(std::all_of(est.begin(), est.end(), [](double v) { return std::isfinite(v); }));
    CHECK(has_note(record(p, r).notes, "has no GeoEAS header; read as 300 values"));

    // Jackknife on the GSLIB cluster file: the output stays in the run directory.
    const fs::path jack = gwtest::repo_root() / "third_party/gslib/data/cluster.dat";
    auto jr = run(p, op, ctx,
                  json{{"koption", 1}, {"jackfl", jack.generic_string()}, {"ixlj", 1}, {"iylj", 2}, {"izlj", 0}, {"ivrlj", 3}},
                  {"koption", "jackfl", "ixlj", "iylj", "izlj", "ivrlj"});
    CHECK(jr.outputs.empty());
    CHECK(has_note(record(p, jr).notes, "is not imported, it stays in the run directory: the jackknife output"));
    CHECK(fs::is_regular_file(output_file(p, jr, "outfl")));
}

TEST_CASE("live E18: fluvsim facies realizations get the stratigraphic Z", "[gslib][live][E18]") {
    if (!gwtest::gslib_available("fluvsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    Project p;
    GridDef g;   // the smoke test's 50 x 50 grid of 1 x 1 cells starting at 0.0
    g.nx = 50;
    g.ny = 50;
    g.xmn = 0.0;
    g.ymn = 0.0;
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gwtest::add(p, g, "grid")};
    auto op = gwtest::op("fluvsim");
    auto r = run(p, op, ctx, json{{"nz", 20}, {"nsim", 2}, {"seed", 69069}}, {"nz", "nsim", "seed"});
    const GridStack* st = stack_output(p, r);
    REQUIRE(st);
    REQUIRE(st->realizations() == 2);
    const GridDef& d = st->def();
    CHECK(d.nx == 50);
    CHECK(d.ny == 50);
    CHECK(d.xmn == 0.0);
    CHECK(d.nz == 20);
    CHECK(d.zsiz == Approx(0.05));
    CHECK(d.zmn == Approx(0.025));
    std::set<float> codes;
    for (std::int64_t k = 0; k < 2; ++k) {
        auto v = st->read(k);
        REQUIRE(v.has_value());
        codes.insert(v->begin(), v->end());
    }
    for (float c : codes) CHECK((c == 0.0f || c == 1.0f || c == 2.0f || c == 3.0f || c == 4.0f));
    CHECK(codes.contains(1.0f));   // some channel sand
    CHECK(has_note(record(p, r).notes, "fluvsim: Z is the relative stratigraphic position"));
    CHECK(has_note(record(p, r).notes, "avgthick = 20 physical units"));
}

TEST_CASE("live E18: anneal imports the final image of each realization", "[gslib][live][E18]") {
    if (!gwtest::gslib_available("anneal")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("e18_anneal_live");
    Project p;
    GridDef g;
    g.nx = 10;
    g.ny = 10;
    g.xmn = g.ymn = 0.5;
    // Training image: the smoke test's binary 10 x 10 grid; initial images: random 0/1.
    auto ti = geoeas::read_grid(gwtest::repo_root() / "third_party/gslib/smoke_test/binary_grid.dat", g);
    REQUIRE(ti.has_value());
    auto stack = GridStack::create(g, 3, dir / "init.gwgrid");
    REQUIRE(stack.has_value());
    std::mt19937 rng(3);
    for (std::int64_t r = 0; r < 3; ++r) {
        std::vector<float> v;
        for (std::int64_t i = 0; i < g.cell_count(); ++i) v.push_back(static_cast<float>(rng() % 2));
        REQUIRE(stack->write(r, v).has_value());
    }
    BindingContext ctx;
    ctx.realizations_input = Ref<GridStack>{gwtest::add(p, std::move(*stack), "initial images")};
    ctx.grid_inputs["training"] = GridInputSource{gwtest::add(p, std::move(*ti), "training image"), "", 0};
    auto op = gwtest::op("anneal");
    auto r = run(p, op, ctx, json{{"reportInterval", 3}, {"maxIterations", 8}, {"tolerance", 0.03}, {"seed", 69069}},
                 {"reportInterval", "maxIterations", "tolerance", "seed"});
    const GridStack* st = stack_output(p, r);
    REQUIRE(st);
    CHECK(st->def() == g);
    REQUIRE(st->realizations() == 3);

    // Independent count: the snapshots in the file are the sum of (K - 1) / 3 + 1.
    auto counts = importers::snapshot_counts(r.console, 3, 3, 8);
    REQUIRE(counts.has_value());
    const auto file = numbers_of(output_file(p, r, "outfile"), 3);
    std::size_t total = 0;
    for (auto c : *counts) total += static_cast<std::size_t>(c);
    REQUIRE(file.size() == total * 100);
    // Realization k is block (sum of counts up to k) - 1 of the file.
    std::size_t end = 0;
    for (std::int64_t k = 0; k < 3; ++k) {
        end += static_cast<std::size_t>((*counts)[static_cast<std::size_t>(k)]);
        auto v = st->read(k);
        REQUIRE(v.has_value());
        for (std::size_t i = 0; i < 100; ++i) CHECK((*v)[i] == static_cast<float>(file[(end - 1) * 100 + i]));
    }
    CHECK(has_note(record(p, r).notes, "anneal: the last snapshot of each realization (its final image) imported; " +
                                           std::to_string(total) + " snapshot(s)"));
}
