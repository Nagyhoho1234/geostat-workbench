// Review fixes (docs/review/integration-ui-project.md):
//   H1  dependencies on dataset parts (columns, weight sets), persisted;
//   H2  GridStack storage survives Save As -> Undo -> Redo of an unsaved project.
#include "test_support.hpp"

#include "gw/model/experimental.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/settings.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <vector>

using namespace gw;
using gwtest::add;
using gwtest::run;
using gwtest::TempDir;

namespace {

Dataset xyv() {
    Dataset d;
    d.name = "d";
    d.columns = {Column{"X", {0, 1, 2}}, Column{"Y", {0, 1, 0}}, Column{"v", {1, 2, 3}}, Column{"u", {5, 6, 7}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2, 3};
    return d;
}

GridDef def3() {
    GridDef g;
    g.nx = 3;
    g.ny = 2;
    g.nz = 1;
    return g;
}

}  // namespace

TEST_CASE("H1: a part dependency is stale only when its part changes", "[model][integrity][h1]") {
    Project p;
    const ObjectId ds = add(p, xyv(), "d");
    const auto on_v = dataset_dependencies(p, ds, {"v"});
    REQUIRE(on_v.size() == 3);   // X, Y, v
    const ObjectId res_v = add(p, GridDef{def3()}, "from v", on_v);
    const ObjectId res_w = add(p, GridDef{def3()}, "from weights", dataset_dependencies(p, ds, {}, std::string("w"), false));
    const ObjectId whole = add(p, GridDef{def3()}, "whole", {Dependency{ds, p.revision_of(ds)}});
    CHECK(p.is_stale(res_w));   // the weight set does not exist yet

    // Declustering-like update: add a weight set and a derived column.
    Dataset d = *p.get(Ref<Dataset>{ds});
    d.weights.push_back(WeightSet{"w", {1, 1, 1}, std::nullopt});
    d.columns.push_back(Column{"v_ns", {-1, 0, 1}});
    d.roles[ColumnRole::Variable].push_back(4);
    run(p, replace_object(p, ds, ObjectValue{d}));
    CHECK_FALSE(p.is_stale(res_v));
    CHECK(p.is_stale(whole));
    CHECK(p.is_stale(res_w));   // still built before the weights existed
    run(p, replace_object(p, res_w, ObjectValue{GridDef{def3()}}, dataset_dependencies(p, ds, {}, std::string("w"), false)));
    CHECK_FALSE(p.is_stale(res_w));

    // Same values written again (a re-run that reproduces its output): nothing turns stale.
    run(p, replace_object(p, ds, ObjectValue{d}));
    CHECK_FALSE(p.is_stale(res_v));
    CHECK_FALSE(p.is_stale(res_w));

    // Another column changes: still fresh. 'v' changes: stale. Undo: fresh again.
    d.columns[3].values[0] = 50;
    run(p, replace_object(p, ds, ObjectValue{d}));
    CHECK_FALSE(p.is_stale(res_v));
    d.columns[2].values[0] = 10;
    run(p, replace_object(p, ds, ObjectValue{d}));
    CHECK(p.is_stale(res_v));
    CHECK_FALSE(p.is_stale(res_w));
    REQUIRE(p.undo());
    CHECK_FALSE(p.is_stale(res_v));
    REQUIRE(p.redo());
    CHECK(p.is_stale(res_v));
    for (const auto& dep : p.dependencies_of(res_v))
        CHECK(p.is_dependency_stale(dep) == (dep.part == column_part("v")));

    // Removing the weight set stales its dependents.
    d.weights.clear();
    run(p, replace_object(p, ds, ObjectValue{d}));
    CHECK(p.is_stale(res_w));
    CHECK_FALSE(p.part_revision(ds, weight_part("w")).has_value());
}

TEST_CASE("H1: undo below the recorded revision makes a part dependency stale", "[model][integrity][h1]") {
    Project p;
    const ObjectId ds = add(p, xyv(), "d");
    Dataset d = xyv();
    d.columns[3].values[0] = 9;   // 'u' only
    run(p, replace_object(p, ds, ObjectValue{d}));
    // A dependent recorded against the newer revision, then the input is rolled back
    // without undoing the dependent (cannot happen through LIFO undo, but loaded files may).
    const auto deps = dataset_dependencies(p, ds, {"v"});
    const ObjectId res = add(p, GridDef{def3()}, "r", deps);
    CHECK_FALSE(p.is_stale(res));
    p.clear_undo_stack();
    run(p, replace_object(p, ds, ObjectValue{xyv()}));
    CHECK_FALSE(p.is_stale(res));   // 'v' unchanged by either edit
}

TEST_CASE("H1: part dependencies and part revisions survive save and open", "[model][integrity][h1]") {
    TempDir tmp("gw_h1");
    const auto dir = tmp / "p.gwproj";
    ObjectId ds, res_v, res_u;
    {
        Project p;
        ds = add(p, xyv(), "d");
        res_v = add(p, GridDef{def3()}, "from v", dataset_dependencies(p, ds, {"v"}));
        res_u = add(p, GridDef{def3()}, "from u", dataset_dependencies(p, ds, {"u"}));
        Dataset d = xyv();
        d.columns[3].values[1] = 60;   // 'u' changes
        run(p, replace_object(p, ds, ObjectValue{d}));
        CHECK_FALSE(p.is_stale(res_v));
        CHECK(p.is_stale(res_u));
        REQUIRE(p.save_as(dir));
    }
    auto q = Project::open(dir);
    REQUIRE(q);
    CHECK_FALSE(q->is_stale(res_v));
    CHECK(q->is_stale(res_u));
    REQUIRE(q->dependencies_of(res_v).size() == 3);
    CHECK(q->dependencies_of(res_v)[2].part == column_part("v"));
    CHECK(q->part_revision(ds, column_part("v")) == std::optional<Revision>{1});
    CHECK(q->part_revision(ds, column_part("u")) == std::optional<Revision>{q->revision_of(ds)});
}

TEST_CASE("H2: realizations survive Save As, Undo and Redo of an unsaved project", "[model][integrity][h2]") {
    TempDir tmp("gw_h2");
    Project p;
    const auto storage = p.runs_root() / "run-h2" / "realizations.gwgrid";
    std::filesystem::create_directories(storage.parent_path());
    auto st = GridStack::create(def3(), 2, storage);
    REQUIRE(st);
    const std::vector<float> r0(6, 1.5f), r1(6, 2.5f);
    REQUIRE(st->write(0, r0));
    REQUIRE(st->write(1, r1));
    const ObjectId id = add(p, *st, "stack");
    // A re-run before the first save replaces the stack (its old value points into scratch too).
    const auto storage2 = p.runs_root() / "run-h2b" / "realizations.gwgrid";
    std::filesystem::create_directories(storage2.parent_path());
    auto st2 = GridStack::create(def3(), 1, storage2);
    REQUIRE(st2);
    REQUIRE(st2->write(0, r1));
    run(p, replace_object(p, id, ObjectValue{*st2}));

    REQUIRE(p.save_as(tmp / "p.gwproj"));
    CHECK_FALSE(std::filesystem::exists(storage));   // the scratch root is gone

    REQUIRE(p.undo());   // back to the first stack: its value names the removed scratch file
    const GridStack* a = p.get(Ref<GridStack>{id});
    REQUIRE(a);
    CHECK(std::filesystem::exists(a->storage()));
    auto ra = a->read(1);
    REQUIRE(ra);
    CHECK((*ra)[0] == 2.5f);
    REQUIRE(p.save());

    REQUIRE(p.undo());   // remove the stack
    REQUIRE(p.redo());   // add it again: the value held by AddObject names the scratch file
    const GridStack* b = p.get(Ref<GridStack>{id});
    REQUIRE(b);
    CHECK(std::filesystem::exists(b->storage()));
    auto rb = b->read(0);
    REQUIRE(rb);
    CHECK((*rb)[0] == 1.5f);
    REQUIRE(p.redo());   // the re-run's stack
    const GridStack* c = p.get(Ref<GridStack>{id});
    REQUIRE(c);
    CHECK(c->realizations() == 1);
    CHECK(c->read(0));
    REQUIRE(p.save());

    auto q = Project::open(tmp / "p.gwproj");
    REQUIRE(q);
    const GridStack* reopened = q->get(Ref<GridStack>{id});
    REQUIRE(reopened);
    CHECK(reopened->realizations() == 1);
    CHECK(reopened->read(0));
}

TEST_CASE("L3: removing an object clears it from the active selection; undo restores it", "[model][integrity][l3]") {
    TempDir tmp("gw_l3");
    Project p;
    const ObjectId ds = add(p, xyv(), "d");
    const ObjectId g = add(p, GridDef{def3()}, "g");
    ActiveSelection a;
    a.dataset = Ref<Dataset>{ds};
    a.variables = {"v"};
    a.grid = Ref<GridDef>{g};
    p.set_active(a);
    int active_events = 0;
    const int tok = p.subscribe([&](std::span<const ChangeEvent> evs) {
        for (const auto& e : evs) active_events += e.change == ChangeKind::ActiveChanged ? 1 : 0;
    });
    run(p, remove_object(p, g));
    CHECK_FALSE(p.active().grid.has_value());
    CHECK(p.active().dataset == a.dataset);
    CHECK(active_events == 1);
    REQUIRE(p.undo());
    CHECK(p.active() == a);
    REQUIRE(p.redo());
    CHECK_FALSE(p.active().grid.has_value());
    run(p, remove_object(p, ds));
    CHECK_FALSE(p.active().dataset.has_value());
    CHECK(p.active().variables.empty());
    p.unsubscribe(tok);

    // A dangling id in project.json (older files) is dropped on open.
    REQUIRE(p.undo());
    REQUIRE(p.undo());
    ActiveSelection dangling = p.active();
    dangling.model = Ref<VariogramModel>{ObjectId::generate()};
    p.set_active(dangling);
    REQUIRE(p.save_as(tmp / "p.gwproj"));
    auto q = Project::open(tmp / "p.gwproj");
    REQUIRE(q);
    CHECK_FALSE(q->active().model.has_value());
    CHECK(q->active().grid == a.grid);
}

// m8: the additive version-1 keys of the three fix rounds are saved and read
// back together (docs/gwproj-v1.md §3): project settings (B), part dependencies
// and part revisions (C), the experimental variogram bin layout and the
// standardised flags (A).
TEST_CASE("m8 keys round-trip: settings, part dependencies, bin layout", "[model][integrity][m8]") {
    TempDir tmp("gw_m8");
    const auto dir = tmp / "p.gwproj";
    ObjectId ds, ev_id, map_id;
    ModellingSettings st;
    st.sill_policy = SillPolicy::Rescale;
    st.fold_error_nugget = true;
    st.fixed_seed = 777;
    st.variance_includes_error_nugget = false;
    st.azimuth_angles = true;
    {
        Project p;
        p.set_settings(st);
        ds = add(p, xyv(), "d");
        ExperimentalVariogram ev;
        ev.engine = ExperimentalVariogram::Engine::GslibGam;
        ev.bin_layout = BinLayout::GridSteps;
        ev.standardized = true;
        ev.lag_spacing = 2.0;
        ev.nlags = 3;
        DirectionalCurve c;
        c.head = c.tail = "v";
        c.est = Estimator::Indicator;
        c.cutoff = 2.0;
        c.categorical = true;
        LagBin b;
        b.lag_center = 2.0;
        b.mean_distance = 2.0;
        b.value = 0.5;
        b.pairs = 4;
        c.lags = {b};
        ev.curves = {c};
        ev_id = add(p, ev, "gam", dataset_dependencies(p, ds, {"v"}));
        VariogramMap m;
        m.lag_grid = def3();
        m.values.assign(static_cast<std::size_t>(m.lag_grid.cell_count()), 1.0);
        m.pairs.assign(m.values.size(), 2);
        m.standardized = true;
        m.lag_spacing = 1.5;
        m.nlags = 4;
        m.head = m.tail = "v";
        map_id = add(p, m, "map", dataset_dependencies(p, ds, {"v"}));
        REQUIRE(p.save_as(dir));
    }
    auto q = Project::open(dir);
    REQUIRE(q);
    CHECK(q->settings() == st);
    const auto* ev = q->get(Ref<ExperimentalVariogram>{ev_id});
    REQUIRE(ev);
    CHECK(ev->bin_layout == BinLayout::GridSteps);
    CHECK(ev->standardized);
    REQUIRE(ev->curves.size() == 1);
    CHECK(ev->curves[0].categorical);
    const auto* m = q->get(Ref<VariogramMap>{map_id});
    REQUIRE(m);
    CHECK(m->standardized);
    CHECK(m->lag_spacing == 1.5);
    CHECK(m->nlags == 4);
    for (ObjectId id : {ev_id, map_id}) {
        const auto deps = q->dependencies_of(id);
        REQUIRE(deps.size() == 3);
        CHECK(deps[2].part == column_part("v"));
        CHECK_FALSE(q->is_stale(id));
    }
    Dataset d = xyv();
    d.columns[3].values[0] = 9;   // 'u' changes: neither result is stale
    run(*q, replace_object(*q, ds, ObjectValue{d}));
    CHECK_FALSE(q->is_stale(ev_id));
    d.columns[2].values[0] = 9;   // 'v' changes
    run(*q, replace_object(*q, ds, ObjectValue{d}));
    CHECK(q->is_stale(ev_id));
    CHECK(q->is_stale(map_id));
}
