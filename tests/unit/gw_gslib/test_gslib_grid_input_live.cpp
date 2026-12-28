// Live (label gslib_live): M5 grid inputs and cokb3d MM1 with the real GSLIB
// executables (skipped without them).
//   cokb3d MM1: the oracle fixture read and written back reproduces the oracle
//     output; the same run from the project (cluster dataset + true.dat as a
//     project Grid bound to the 'secondary' slot) gives the same estimates
//   sgsim LVM (ktype 2): lvmfl from a project Grid band equals the run with the
//     hand-written file
//   pfsim: GridStack p-fields + ccdf grid -> imported GridStack, staleness, re-run
//   trans: point data (output stays) and a chosen GridStack (imported, ranks kept)
#include "gslib_test_support.hpp"

#include "gw/gslib/par_import.hpp"
#include "gw/gslib/rerun.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

fs::path data_file(const char* name) { return gwtest::repo_root() / "third_party/gslib/data" / name; }

// true.dat: 50 x 50 nodes of the cluster grid, columns primary and secondary.
Grid true_grid() {
    auto g = geoeas::read_grid(data_file("true.dat"), gwtest::cluster_grid());
    REQUIRE(g.has_value());
    REQUIRE(g->bands.size() == 2);
    return std::move(*g);
}

// The fixture's values, pinned except the project inputs and output names (as Load .par does).
std::set<std::string> par_pins(const Operation& op, const ParImport& r) {
    std::set<std::string> pins;
    const auto inputs = par_project_inputs(op);
    const auto outputs = par_output_fields(op);
    for (const auto& f : r.fields)
        if (!inputs.contains(f) && !outputs.contains(f)) pins.insert(f);
    return pins;
}

RunResult run(Project& p, const Operation& op, const BindingContext& ctx, const json& values,
              const std::set<std::string>& pins, const fs::path& stage_root = {}) {
    auto b = Binder{}.bind(op, ctx, p, values, pins);
    REQUIRE(b.has_value());
    INFO((b->refusals.empty() ? std::string() : b->refusals.front().error.message));
    REQUIRE(b->runnable());
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    env.stage_root = stage_root;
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

}  // namespace

TEST_CASE("live: cokb3d MM1 fixture round trip and project grid input match the oracle", "[gslib][live][M5]") {
    if (!gwtest::gslib_available("cokb3d")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    auto op = gwtest::op("cokb3d");
    const fs::path case_dir = gwtest::oracle_dir() / "cokb3d_coloc_mm1";
    auto par = read_par_file(op, case_dir / "cokb3d.par");
    INFO((par ? std::string() : par.error().message));
    REQUIRE(par.has_value());
    auto oracle = geoeas::read_grid(case_dir / "cokb3d.out", gwtest::cluster_grid(), geoeas::ReadOptions{{-999.0}});
    REQUIRE(oracle.has_value());

    // 1. The values read from the fixture, written back as a .par and run.
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    env.stage_root = gwtest::work_dir("m5_cokb3d_mm1_stage");
    auto copy = [](const char* name) {
        return StagedFile{name, [name](const fs::path& to) -> Result<void> {
                              std::error_code ec;
                              fs::copy_file(data_file(name), to, fs::copy_options::overwrite_existing, ec);
                              if (ec) return make_gw_error(ErrorCode::InvalidArgument, "test.copy", ec.message());
                              return {};
                          }};
    };
    JobContext job;
    auto sr = run_standalone(op, par->values, {copy("cluster.dat"), copy("true.dat")}, env, job);
    REQUIRE(sr.has_value());
    auto out = geoeas::read_grid(sr->dir / sr->values["outfile"].get<std::string>(), gwtest::cluster_grid(),
                                 geoeas::ReadOptions{{-999.0}});
    REQUIRE(out.has_value());
    REQUIRE(out->bands.size() == oracle->bands.size());
    // 1e-4 = the last printed digit with ifx; cross-compiler tolerance otherwise.
    std::vector<double> margin(oracle->bands.size(), 1e-4);
    for (std::size_t k = 0; k < oracle->bands.size(); ++k) {
        double big = 0.0;
        for (double o : oracle->bands[k])
            if (std::isfinite(o)) big = std::max(big, std::abs(o));
        margin[k] = gwtest::oracle_margin(1e-4, big);
    }
    for (std::size_t k = 0; k < out->bands.size(); ++k)
        for (std::size_t i = 0; i < out->bands[k].size(); ++i) {
            const double a = out->bands[k][i], o = oracle->bands[k][i];
            if (std::isnan(o)) CHECK(std::isnan(a));
            else CHECK(a == Approx(o).margin(margin[k]));
        }

    // 2. The same run from the project: secfl is a project Grid band, staged by the binder.
    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const ObjectId tg = gwtest::add(p, true_grid(), "true");
    const Grid* t = p.get(Ref<Grid>{tg});
    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.grid_inputs["secondary"] = GridInputSource{tg, t->band_names[1], 0};
    auto r = run(p, op, ctx, par->values, par_pins(op, *par));
    REQUIRE(r.outputs.size() == 1);
    const Grid* est = p.get(Ref<Grid>{r.outputs[0]});
    REQUIRE(est);
    const RunRecord* rec = p.get(Ref<RunRecord>{r.run});
    CHECK(rec->bindings["secfl"]["source"] == tg.to_string());
    CHECK(rec->parameters["icoll"] == 1);
    REQUIRE(est->bands.size() == 2);
    for (std::size_t k = 0; k < 2; ++k)
        for (std::size_t i = 0; i < est->bands[k].size(); ++i) {
            const double a = est->bands[k][i], o = oracle->bands[k][i];
            if (std::isnan(o)) CHECK(std::isnan(a));
            else CHECK(a == Approx(o).margin(margin[k]));
        }
}

TEST_CASE("live: sgsim LVM from a project Grid equals the run with the hand-written file", "[gslib][live][M5]") {
    if (!gwtest::gslib_available("sgsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    auto op = gwtest::op("sgsim");
    auto par = read_par_file(op, gwtest::oracle_dir() / "sgsim_2d_1real/sgsim.par");
    REQUIRE(par.has_value());
    json values = par->values;
    values["ktype"] = 2;
    std::set<std::string> pins = par_pins(op, *par);
    pins.insert("ktype");

    Project p;
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const ObjectId tg = gwtest::add(p, true_grid(), "true");
    BindingContext ctx;
    ctx.data = Ref<Dataset>{ds};
    ctx.grid_inputs["secondary"] = GridInputSource{tg, p.get(Ref<Grid>{tg})->band_names[0], 0};
    auto bound = run(p, op, ctx, values, pins);

    BindingContext file_ctx = ctx;
    file_ctx.grid_inputs.clear();
    json file_values = values;
    file_values["lvmfl"] = data_file("true.dat").generic_string();
    file_values["icollvm"] = 1;
    std::set<std::string> file_pins = pins;
    file_pins.insert("lvmfl");
    file_pins.insert("icollvm");
    auto typed = run(p, op, file_ctx, file_values, file_pins);

    auto stack_of = [&](const RunResult& r) -> const GridStack* {
        for (const ObjectId& id : r.outputs)
            if (const GridStack* s = p.get(Ref<GridStack>{id})) return s;
        return nullptr;
    };
    const GridStack* a = stack_of(bound);
    const GridStack* b = stack_of(typed);
    REQUIRE((a && b));
    auto va = a->read(0);
    auto vb = b->read(0);
    REQUIRE((va.has_value() && vb.has_value()));
    REQUIRE(va->size() == vb->size());
    std::size_t same = 0;
    for (std::size_t i = 0; i < va->size(); ++i) same += (*va)[i] == (*vb)[i] ? 1u : 0u;
    CHECK(same == va->size());
    CHECK(p.get(Ref<RunRecord>{bound.run})->bindings["lvmfl"]["role"] == "grid_inputs.file");
}

namespace {

GridDef small_grid() {
    GridDef g;
    g.nx = 4;
    g.ny = 3;
    g.nz = 1;
    g.xmn = 5.0;
    g.ymn = 5.0;
    g.xsiz = g.ysiz = 10.0;
    return g;
}

// A GridStack of nreal realizations: value(i, r) = f(i, r).
template <class F>
ObjectId add_stack(Project& p, const GridDef& g, std::int64_t nreal, const fs::path& file, const char* name, F f) {
    auto st = GridStack::create(g, nreal, file);
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < nreal; ++r) {
        std::vector<float> v;
        for (std::int64_t i = 0; i < g.cell_count(); ++i) v.push_back(static_cast<float>(f(i, r)));
        REQUIRE(st->write(r, v).has_value());
    }
    return gwtest::add(p, std::move(*st), name);
}

const GridStack* stack_output(const Project& p, const RunResult& r) {
    for (const ObjectId& id : r.outputs)
        if (const GridStack* s = p.get(Ref<GridStack>{id})) return s;
    return nullptr;
}

}  // namespace

TEST_CASE("live: pfsim on a project GridStack and ccdf grid imports its realizations", "[gslib][live][M5][rerun]") {
    if (!gwtest::gslib_available("pfsim")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_pfsim_live");
    Project p;
    const GridDef g = small_grid();
    const ObjectId sid = add_stack(p, g, 2, dir / "p.gwgrid", "p-fields",
                                   [](std::int64_t i, std::int64_t r) { return (static_cast<double>(i) - 5.5) / 4.0 + 0.25 * static_cast<double>(r); });
    Grid ms;
    ms.def = g;
    ms.band_names = {"estimate", "variance"};
    ms.bands = {{}, std::vector<double>(static_cast<std::size_t>(g.cell_count()), 4.0)};
    for (std::int64_t i = 0; i < g.cell_count(); ++i) ms.bands[0].push_back(10.0 + static_cast<double>(i));
    const ObjectId ccdf = gwtest::add(p, ms, "kt3d estimate");
    auto op = gwtest::op("pfsim");
    BindingContext ctx;
    ctx.realizations_input = Ref<GridStack>{sid};
    ctx.grid_inputs["ccdf"] = GridInputSource{ccdf, "", 0};
    // Gaussian p-fields (igaus 0), mean and variance in columns 1 and 2. pfsim.f turns
    // the p-value into a probability, G(p), and writes G(p) * sqrt(var) + mean.
    auto gcum = [](double x) { return 0.5 * std::erfc(-x / std::sqrt(2.0)); };
    auto r = run(p, op, ctx, json{{"indic", 0}, {"igaus", 0}, {"icol1", 1}, {"icol2", 2}}, {"indic", "igaus"});
    const GridStack* out = stack_output(p, r);
    REQUIRE(out);
    CHECK(out->def() == g);
    REQUIRE(out->realizations() == 2);
    const GridStack* in = p.get(Ref<GridStack>{sid});
    for (std::int64_t k = 0; k < 2; ++k) {
        auto pv = in->read(k);
        auto sv = out->read(k);
        REQUIRE((pv.has_value() && sv.has_value()));
        for (std::size_t i = 0; i < sv->size(); ++i)
            CHECK((*sv)[i] == Approx(gcum((*pv)[i]) * 2.0 + 10.0 + static_cast<double>(i)).margin(2e-4));
    }
    const RunRecord* rec = p.get(Ref<RunRecord>{r.run});
    CHECK(rec->bindings["pFieldFile"]["source"] == sid.to_string());
    CHECK(rec->bindings["condDistFile"]["source"] == ccdf.to_string());
    CHECK(rec->parameters["ipcol"] == 1);
    CHECK(rec->parameters["nsim"] == 2);

    // Staleness: the ccdf grid changes; the re-run stages both inputs again.
    const ObjectId oid = r.outputs.front();
    CHECK_FALSE(p.is_stale(oid));
    Grid changed = ms;
    for (auto& v : changed.bands[0]) v += 100.0;
    REQUIRE(p.execute(replace_object(p, ccdf, ObjectValue{changed})).has_value());
    CHECK(p.is_stale(oid));
    GslibEnvironment env;
    env.bin_dir = gwtest::gslib_bin();
    RunOrchestrator orch(env);
    auto rb = rerun_binding(p, *rec, op);
    CHECK(rb.context.realizations_input);
    CHECK(rb.context.grid_inputs.contains("ccdf"));
    auto prep = prepare_rerun(p, r.run, op, orch);
    REQUIRE(prep.has_value());
    JobContext job;
    auto outcome = orch.execute(*prep, job);
    auto r2 = orch.complete(p, std::move(*prep), std::move(outcome));
    REQUIRE(r2.has_value());
    REQUIRE(r2->state == RunRecord::State::Succeeded);
    const GridStack* again = stack_output(p, *r2);
    REQUIRE(again);
    auto pv = in->read(0);
    auto sv = again->read(0);
    REQUIRE((pv.has_value() && sv.has_value()));
    CHECK((*sv)[3] == Approx(gcum((*pv)[3]) * 2.0 + 113.0).margin(2e-4));
}

TEST_CASE("live: trans of a chosen GridStack imports the transformed realizations", "[gslib][live][M5]") {
    if (!gwtest::gslib_available("trans")) SKIP("GSLIB executables not available");
    ensure_qt_application();
    const fs::path dir = gwtest::work_dir("m5_trans_live");
    Project p;
    const GridDef g = small_grid();
    const ObjectId ds = gwtest::add(p, gwtest::cluster_dataset(), "cluster");
    const ObjectId sid = add_stack(p, g, 2, dir / "r.gwgrid", "realizations",
                                   [](std::int64_t i, std::int64_t r) { return static_cast<double>((i * 7 + r * 3) % 12) + 0.5; });
    auto op = gwtest::op("trans");
    const json values{{"ivtype", 1}, {"distin", data_file("true.dat").generic_string()}, {"ivr", 1}, {"iwt", 0}};
    const std::set<std::string> pins{"ivtype", "distin", "ivr", "iwt"};

    // Point data (the newest GridStack is not taken by default): the output stays in the run directory.
    BindingContext pts = BindingContext::from_active(p);
    pts.data = Ref<Dataset>{ds};
    auto r0 = run(p, op, pts, values, pins, dir);
    CHECK_FALSE(stack_output(p, r0));
    const RunRecord* rec0 = p.get(Ref<RunRecord>{r0.run});
    CHECK(std::any_of(rec0->notes.begin(), rec0->notes.end(),
                      [](const std::string& n) { return n.find("stays in the run directory") != std::string::npos; }));

    // The stack chosen: transformed realizations on its geometry, ranks kept.
    BindingContext ctx = pts;
    ctx.realizations_input = Ref<GridStack>{sid};
    ctx.realizations_input_is_default = false;
    auto r = run(p, op, ctx, values, pins, dir);
    const GridStack* out = stack_output(p, r);
    REQUIRE(out);
    CHECK(out->def() == g);
    REQUIRE(out->realizations() == 2);
    const GridStack* in = p.get(Ref<GridStack>{sid});
    const Grid tg = true_grid();
    const auto [lo, hi] = std::minmax_element(tg.bands[0].begin(), tg.bands[0].end());
    for (std::int64_t k = 0; k < 2; ++k) {
        auto a = in->read(k);
        auto b = out->read(k);
        REQUIRE((a.has_value() && b.has_value()));
        for (std::size_t i = 0; i < b->size(); ++i) {
            CHECK((*b)[i] >= *lo - 1e-3);
            CHECK((*b)[i] <= *hi + 1e-3);
            for (std::size_t j = 0; j < b->size(); ++j)
                if ((*a)[i] < (*a)[j]) CHECK((*b)[i] <= (*b)[j]);
        }
    }
    const RunRecord* rec = p.get(Ref<RunRecord>{r.run});
    CHECK(rec->bindings["datafl"]["role"] == "realizations.file");
    CHECK(rec->parameters["nxyz"] == 12);
    CHECK(rec->parameters["ivrd"] == 1);
    const auto info = p.info(r.outputs.front());
    REQUIRE(info);
    CHECK(std::any_of(info->dependencies.begin(), info->dependencies.end(), [&](const Dependency& d) { return d.id == sid; }));
}
