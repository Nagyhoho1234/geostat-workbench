// fix/leftovers item 4: a simulation is recorded only when it succeeds. The
// realizations go to a staging directory inside the project's runs root; the
// commit renames it to runs/<id>/ and begins + finishes the RunRecord with the
// GridStack command in one go. Failed or cancelled runs leave no record and no
// directory; stale staging directories are removed on open and save. Covers
// gwb simulate / re-run (app::run_simulation) and the three steps the GUI
// runner calls (snapshot / compute / commit).
#include "gw/app/native_ops.hpp"
#include "gw/app/rerun.hpp"
#include "gw/app/services.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace gw;
namespace fs = std::filesystem;

namespace {

const bool kGslibEnv = [] {
#if defined(GW_GSLIB_BIN_TEST)
    if (const char* e = std::getenv("GW_GSLIB_BIN_DIR"); (!e || !*e) && std::string(GW_GSLIB_BIN_TEST).size() > 0)
#if defined(_WIN32)
        _putenv_s("GW_GSLIB_BIN_DIR", GW_GSLIB_BIN_TEST);
#else
        setenv("GW_GSLIB_BIN_DIR", GW_GSLIB_BIN_TEST, 1);
#endif
#endif
    return true;
}();

double hash01(std::uint64_t x) {
    x = x * 0x9E3779B97F4A7C15ull + 11;
    x ^= x >> 31;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 29;
    return static_cast<double>(x % 1000003) / 1000003.0;
}

Dataset points(int n) {
    Dataset ds;
    ds.name = "pts";
    Column x{"X", {}}, y{"Y", {}}, v{"v", {}};
    for (int i = 0; i < n; ++i) {
        x.values.push_back(hash01(static_cast<std::uint64_t>(i)) * 40.0);
        y.values.push_back(hash01(static_cast<std::uint64_t>(i + 5000)) * 40.0);
        v.values.push_back(1.0 + 2.0 * hash01(static_cast<std::uint64_t>(i + 77)));
    }
    ds.columns = {x, y, v};
    ds.roles[ColumnRole::X] = {0};
    ds.roles[ColumnRole::Y] = {1};
    ds.roles[ColumnRole::Variable] = {2};
    return ds;
}

VariogramModel sph(double sill, double range) {
    VariogramModel m;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures = {s};
    return m;
}

GridDef grid(int n, double size) {
    GridDef g;
    g.nx = g.ny = n;
    g.xmn = g.ymn = size / 2;
    g.xsiz = g.ysiz = size;
    return g;
}

// A simulator that writes its stack into the given storage and then fails
// (or succeeds), so the test sees what happens to a half-written run.
class FakeSimulator : public engines::ISimulator {
public:
    FakeSimulator(std::string id, bool fail) : id_(std::move(id)), fail_(fail) {}
    std::string_view id() const override { return id_; }
    Result<GridStack> run(const engines::SimInputs&, const engines::SimParams& p, const GridDef& g,
                          const fs::path& storage, JobContext&) override {
        auto st = GridStack::create(g, p.realizations, storage);
        if (!st) return st.error();
        if (fail_) return make_gw_error(ErrorCode::ConvergenceFailed, "test.fake", "fake engine error");
        return st;
    }
    std::vector<std::string> run_notes() const override { return {"fake note"}; }

private:
    std::string id_;
    bool fail_;
};

constexpr const char* kFailSim = "test.fail_sim";
constexpr const char* kOkSim = "test.ok_sim";

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("gw_sim_record_" + ObjectId::generate().to_string());
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::vector<fs::path> entries(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (fs::is_directory(dir, ec))
        for (const auto& d : fs::directory_iterator(dir, ec)) out.push_back(d.path());
    return out;
}
// Run directories (runs/<id>) and staging directories (runs/.staging/<uuid>).
std::size_t run_dirs(const Project& p) {
    std::size_t n = 0;
    for (const auto& d : entries(p.runs_root()))
        if (d.filename() != ".staging") ++n;
    return n;
}
std::size_t staging_dirs(const Project& p) { return entries(p.runs_root() / ".staging").size(); }

struct Fixture {
    Project p;
    engines::ServiceRegistry reg;
    ObjectId ds = ObjectId::generate(), model = ObjectId::generate(), grid_id = ObjectId::generate();
    app::Executor exec;
    explicit Fixture(const app::ServiceOptions& opts = {}) {
        app::register_all_services(reg, opts);
        REQUIRE(reg.add({kFailSim, engines::ServiceKind::Simulator, "fail", false},
                        [] { return std::make_unique<FakeSimulator>(kFailSim, true); })
                    .has_value());
        REQUIRE(reg.add({kOkSim, engines::ServiceKind::Simulator, "ok", false},
                        [] { return std::make_unique<FakeSimulator>(kOkSim, false); })
                    .has_value());
        REQUIRE(p.execute(add_object(p, ds, ObjectValue{points(50)}, "pts")).has_value());
        REQUIRE(p.execute(add_object(p, model, ObjectValue{sph(1.0, 15.0)}, "m")).has_value());
        REQUIRE(p.execute(add_object(p, grid_id, ObjectValue{grid(8, 5.0)}, "g")).has_value());
        exec = [this](std::unique_ptr<gs::core::ICommand> c) { return p.execute(std::move(c)); };
    }
    app::SimJob job(std::string service = std::string(engines::ids::kSgsim), std::int64_t nreal = 2) const {
        app::SimJob j;
        j.dataset = ds;
        j.grid = grid_id;
        j.model = model;
        j.variable = "v";
        j.service = std::move(service);
        j.params.realizations = nreal;
        j.params.seed = 69069;
        j.params.kriging.search.max_data = 12;
        app::apply_project_settings(p, j.params);
        return j;
    }
    [[nodiscard]] std::size_t stacks() const { return p.list(ObjectKind::GridStack).size(); }
};

void check_succeeded(const Project& p, const app::NativeRun& r) {
    INFO(r.message);
    REQUIRE(r.ok);
    REQUIRE(r.run);
    const RunRecord* rec = p.get(Ref<RunRecord>{*r.run});
    REQUIRE(rec);
    CHECK(rec->state == RunRecord::State::Succeeded);
    CHECK(rec->outputs == r.outputs);
    CHECK(rec->workdir == fs::path("runs") / r.run->to_string());
    const GridStack* st = p.get(Ref<GridStack>{r.outputs.front()});
    REQUIRE(st);
    CHECK(st->storage().lexically_normal() ==
          (p.runs_root() / r.run->to_string() / "realizations.gwgrid").lexically_normal());
    CHECK(fs::exists(st->storage()));
    CHECK(st->read(0).has_value());
}

}  // namespace

TEST_CASE("a successful simulation is recorded with its run directory", "[leftovers][sim_record]") {
    Fixture f;
    JobContext ctx;
    auto r = app::run_simulation(f.p, f.reg, f.job(), f.exec, ctx);
    check_succeeded(f.p, r);
    CHECK(f.p.runs().size() == 1);
    CHECK(run_dirs(f.p) == 1);
    CHECK(staging_dirs(f.p) == 0);
    const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
    CHECK(rec->seeds == std::vector<std::int64_t>{69069});
    CHECK(rec->parameters.at("service") == "native.sgsim");
}

TEST_CASE("a cancelled simulation leaves no record and no directory", "[leftovers][sim_record]") {
    Fixture f;
    SECTION("cancelled mid-run") {
        // One worker: with one per core, the other workers can take all 20
        // realizations before worker 0 (the only progress reporter) starts.
        JobContext ctx(1);
        int reports = 0;
        ctx.set_progress_callback([&](double, std::string_view) {
            if (++reports == 2) ctx.request_cancel();
        });
        auto r = app::run_simulation(f.p, f.reg, f.job(std::string(engines::ids::kSgsim), 20), f.exec, ctx);
        REQUIRE(reports >= 2);   // the run was under way
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.run);
        CHECK_FALSE(r.message.empty());
    }
    SECTION("cancelled before the start (re-run with a cancelled context)") {
        JobContext ok;
        auto first = app::run_simulation(f.p, f.reg, f.job(), f.exec, ok);
        REQUIRE(first.ok);
        JobContext ctx;
        ctx.request_cancel();
        auto r = app::rerun(f.p, f.reg, *first.run, f.exec, ctx);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.run);
        CHECK(f.p.runs().size() == 1);   // only the first run
        CHECK(run_dirs(f.p) == 1);
        CHECK(staging_dirs(f.p) == 0);
        return;
    }
    CHECK(f.p.runs().empty());
    CHECK(f.stacks() == 0);
    CHECK(run_dirs(f.p) == 0);
    CHECK(staging_dirs(f.p) == 0);
}

TEST_CASE("a failed simulation leaves no record and no directory", "[leftovers][sim_record]") {
    Fixture f;
    JobContext ctx;
    SECTION("engine error after writing the stack") {
        auto r = app::run_simulation(f.p, f.reg, f.job(kFailSim), f.exec, ctx);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.run);
        CHECK(r.message.find("fake engine error") != std::string::npos);
    }
    SECTION("native refusal (sill policy)") {
        auto st = f.p.settings();
        st.sill_policy = SillPolicy::Require;
        f.p.set_settings(st);
        const ObjectId bad = ObjectId::generate();
        REQUIRE(f.p.execute(add_object(f.p, bad, ObjectValue{sph(1.5, 15.0)}, "bad")).has_value());
        auto job = f.job();
        job.model = bad;
        auto r = app::run_simulation(f.p, f.reg, job, f.exec, ctx);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.run);
        CHECK(r.message.find("sill") != std::string::npos);
    }
    SECTION("missing inputs: nothing is staged") {
        auto job = f.job();
        job.variable = "nope";
        auto r = app::run_simulation(f.p, f.reg, job, f.exec, ctx);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.run);
    }
    CHECK(f.p.runs().empty());
    CHECK(f.stacks() == 0);
    CHECK(run_dirs(f.p) == 0);
    CHECK(staging_dirs(f.p) == 0);
}

#if defined(GW_FAKE_GSLIB_EXE) && defined(GW_SCHEMAS_DIR_TEST)
TEST_CASE("a failed GSLIB simulation (fake sgsim program) leaves no record", "[leftovers][sim_record][gslib]") {
    TempDir bin;
    std::error_code ec;
    fs::copy_file(fs::path(GW_FAKE_GSLIB_EXE), bin.path / "sgsim.exe", ec);
    REQUIRE_FALSE(ec);
    app::ServiceOptions opts;
    opts.gslib_bin_dir = bin.path;
    opts.schemas_dir = fs::path(GW_SCHEMAS_DIR_TEST);
    Fixture f(opts);
    if (!app::service_runnable(f.reg, engines::ids::kGslibSgsim)) SKIP("gslib.sgsim is not registered in this build");
    JobContext ctx;
    auto r = app::run_simulation(f.p, f.reg, f.job(std::string(engines::ids::kGslibSgsim)), f.exec, ctx);
    INFO(r.message);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.run);
    CHECK_FALSE(r.message.empty());
    CHECK(f.p.runs().empty());
    CHECK(f.stacks() == 0);
    CHECK(run_dirs(f.p) == 0);
    CHECK(staging_dirs(f.p) == 0);
}
#endif

TEST_CASE("the GUI steps: nothing exists before the commit; a discarded job leaves nothing",
          "[leftovers][sim_record]") {
    Fixture f;
    auto snap = app::snapshot_simulation(f.p, f.reg, f.job(kOkSim));
    REQUIRE(snap.has_value());
    CHECK(f.p.runs().empty());
    CHECK(fs::is_directory(snap->staging));
    CHECK(snap->staging.parent_path().lexically_normal() == (f.p.runs_root() / ".staging").lexically_normal());
    JobContext ctx;
    auto out = app::compute_simulation(*snap, ctx);
    REQUIRE(out.value.has_value());
    CHECK(f.p.runs().empty());
    CHECK(fs::exists(snap->storage()));
    SECTION("commit") {
        auto r = app::commit_simulation(f.p, *snap, std::move(out), f.exec);
        check_succeeded(f.p, r);
        const RunRecord* rec = f.p.get(Ref<RunRecord>{*r.run});
        CHECK(std::find(rec->notes.begin(), rec->notes.end(), "fake note") != rec->notes.end());
        CHECK_FALSE(fs::exists(snap->staging));
    }
    SECTION("discard (project replaced)") {
        app::discard_simulation(f.p, *snap);
        CHECK(f.p.runs().empty());
        CHECK(run_dirs(f.p) == 0);
        CHECK(staging_dirs(f.p) == 0);
    }
}

TEST_CASE("undo / redo of a committed simulation; save after undo keeps the file", "[leftovers][sim_record]") {
    TempDir tmp;
    Fixture f;
    REQUIRE(f.p.save_as(tmp.path / "p.gwproj").has_value());
    JobContext ctx;
    auto r = app::run_simulation(f.p, f.reg, f.job(), f.exec, ctx);
    check_succeeded(f.p, r);
    const ObjectId stack = r.outputs.front();
    const fs::path file = f.p.get(Ref<GridStack>{stack})->storage();

    REQUIRE(f.p.undo().has_value());
    CHECK_FALSE(f.p.contains(stack));
    // The run log is append-only (plan §2.3): the record stays, Succeeded.
    REQUIRE(f.p.get(Ref<RunRecord>{*r.run}));
    CHECK(f.p.get(Ref<RunRecord>{*r.run})->state == RunRecord::State::Succeeded);
    REQUIRE(f.p.save().has_value());   // E30: the file of the removed stack is kept for redo
    CHECK(fs::exists(file));

    REQUIRE(f.p.redo().has_value());
    const GridStack* st = f.p.get(Ref<GridStack>{stack});
    REQUIRE(st);
    CHECK(st->read(1).has_value());
    REQUIRE(f.p.save().has_value());

    auto back = Project::open(tmp.path / "p.gwproj");
    REQUIRE(back.has_value());
    const GridStack* reopened = back->get(Ref<GridStack>{stack});
    REQUIRE(reopened);
    CHECK(reopened->read(1).has_value());
}

TEST_CASE("save / reload round trip of a staged simulation", "[leftovers][sim_record]") {
    TempDir tmp;
    const fs::path dir = tmp.path / "p.gwproj";
    ObjectId run, stack;
    std::vector<float> first;
    {
        Fixture f;
        REQUIRE(f.p.save_as(dir).has_value());
        JobContext ctx;
        auto r = app::run_simulation(f.p, f.reg, f.job(), f.exec, ctx);
        check_succeeded(f.p, r);
        run = *r.run;
        stack = r.outputs.front();
        first = *f.p.get(Ref<GridStack>{stack})->read(0);
        CHECK(fs::exists(dir / "runs" / run.to_string() / "realizations.gwgrid"));
        CHECK(fs::exists(dir / "runs" / run.to_string() / "run.json"));
        REQUIRE(f.p.save().has_value());
    }
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    const RunRecord* rec = p->get(Ref<RunRecord>{run});
    REQUIRE(rec);
    CHECK(rec->state == RunRecord::State::Succeeded);
    CHECK(rec->outputs == std::vector<ObjectId>{stack});
    const GridStack* st = p->get(Ref<GridStack>{stack});
    REQUIRE(st);
    CHECK(*st->read(0) == first);
}

TEST_CASE("unsaved project: runs under the scratch root move at the first save_as", "[leftovers][sim_record]") {
    TempDir tmp;
    Fixture f;
    const fs::path scratch = f.p.runs_root();
    CHECK(f.p.location().empty());
    JobContext ctx;
    SECTION("committed before the save") {
        auto r = app::run_simulation(f.p, f.reg, f.job(), f.exec, ctx);
        check_succeeded(f.p, r);
        CHECK(f.p.get(Ref<GridStack>{r.outputs.front()})->storage().string().find(scratch.string()) == 0);
        REQUIRE(f.p.save_as(tmp.path / "p.gwproj").has_value());
        CHECK(fs::exists(tmp.path / "p.gwproj" / "runs" / r.run->to_string() / "realizations.gwgrid"));
        CHECK_FALSE(fs::exists(scratch));
        const GridStack* st = f.p.get(Ref<GridStack>{r.outputs.front()});
        REQUIRE(st);
        CHECK(st->read(0).has_value());
    }
    SECTION("saved while the job computes (staging in the scratch root)") {
        auto snap = app::snapshot_simulation(f.p, f.reg, f.job());
        REQUIRE(snap.has_value());
        REQUIRE(f.p.save_as(tmp.path / "p.gwproj").has_value());
        CHECK(fs::is_directory(snap->staging));   // kept for the running job
        CHECK_FALSE(fs::exists(tmp.path / "p.gwproj" / "runs" / ".staging" / snap->staging.filename()));
        auto out = app::compute_simulation(*snap, ctx);
        auto r = app::commit_simulation(f.p, *snap, std::move(out), f.exec);
        check_succeeded(f.p, r);
        CHECK(fs::exists(tmp.path / "p.gwproj" / "runs" / r.run->to_string() / "realizations.gwgrid"));
        CHECK_FALSE(fs::exists(scratch.parent_path()));   // the scratch root went with the last staging dir
        REQUIRE(f.p.save().has_value());
        auto back = Project::open(tmp.path / "p.gwproj");
        REQUIRE(back.has_value());
        REQUIRE(back->get(Ref<GridStack>{r.outputs.front()}));
        CHECK(back->get(Ref<GridStack>{r.outputs.front()})->read(0).has_value());
    }
}

TEST_CASE("stale staging directories are removed on open and save", "[leftovers][sim_record]") {
    TempDir tmp;
    const fs::path dir = tmp.path / "p.gwproj";
    Fixture f;
    REQUIRE(f.p.save_as(dir).has_value());
    const fs::path stale = dir / "runs" / ".staging" / "crashed";
    fs::create_directories(stale);
    { std::ofstream(stale / "realizations.gwgrid") << "x"; }
    // A live job's staging directory survives the save.
    auto live = app::snapshot_simulation(f.p, f.reg, f.job());
    REQUIRE(live.has_value());
    REQUIRE(f.p.save().has_value());
    CHECK_FALSE(fs::exists(stale));
    CHECK(fs::is_directory(live->staging));
    app::discard_simulation(f.p, *live);
    CHECK_FALSE(fs::exists(live->staging));

    fs::create_directories(stale);
    auto p = Project::open(dir);
    REQUIRE(p.has_value());
    CHECK_FALSE(fs::exists(stale));
}
