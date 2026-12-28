// Project: object store, generic commands, undo, batched events, staleness,
// seeds, run log (contract C2).
#include "test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <stdexcept>

using namespace gw;
using gwtest::add;
using gwtest::run;

namespace {

struct Recorder {
    std::vector<std::vector<ChangeEvent>> batches;
    int token = 0;
    explicit Recorder(Project& p) {
        token = p.subscribe([this](std::span<const ChangeEvent> ev) { batches.emplace_back(ev.begin(), ev.end()); });
    }
    [[nodiscard]] std::size_t count(ChangeKind k) const {
        std::size_t n = 0;
        for (const auto& b : batches)
            for (const auto& e : b)
                if (e.change == k) ++n;
        return n;
    }
};

}  // namespace

TEST_CASE("add, read back, typed access", "[project]") {
    Project p;
    const auto id = add(p, gwtest::sample_model(1), "m1");
    REQUIRE(p.contains(id));
    CHECK(p.revision_of(id) == 1);
    CHECK(p.name_of(id) == "m1");
    CHECK(p.get(Ref<VariogramModel>{id}) != nullptr);
    CHECK(p.get(Ref<Dataset>{id}) == nullptr);   // other kind
    CHECK(p.list(ObjectKind::VariogramModel) == std::vector<ObjectId>{id});
    CHECK(p.list(ObjectKind::Dataset).empty());
    CHECK(p.is_dirty());
    auto snap = p.snapshot(Ref<VariogramModel>{id});
    REQUIRE(snap);
    CHECK(*snap == gwtest::sample_model(1));
}

TEST_CASE("add refuses duplicate ids, null ids and run records", "[project]") {
    Project p;
    const auto id = add(p, GridDef{}, "g");
    auto r = p.execute(add_object(p, id, GridDef{}, "again"));
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.duplicate_id");
    r = p.execute(add_object(p, ObjectId{}, GridDef{}, "null"));
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.null_id");
    r = p.execute(add_object(p, ObjectId::generate(), RunRecord{}, "run"));
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.run_log_append_only");
    CHECK(p.list_all().size() == 1);
}

TEST_CASE("replace bumps revision, kind mismatch refused, undo/redo restores", "[project]") {
    Project p;
    const auto id = add(p, gwtest::sample_model(1), "m");
    run(p, replace_object(p, id, gwtest::sample_model(2)));
    CHECK(p.revision_of(id) == 2);
    CHECK(*p.get(Ref<VariogramModel>{id}) == gwtest::sample_model(2));

    auto bad = p.execute(replace_object(p, id, GridDef{}));
    REQUIRE_FALSE(bad);
    CHECK(detail_code(bad.error()) == "gw.project.kind_mismatch");
    auto unknown = p.execute(replace_object(p, ObjectId::generate(), GridDef{}));
    REQUIRE_FALSE(unknown);
    CHECK(detail_code(unknown.error()) == "gw.project.unknown_object");

    REQUIRE(p.undo());
    CHECK(p.revision_of(id) == 1);
    CHECK(*p.get(Ref<VariogramModel>{id}) == gwtest::sample_model(1));
    REQUIRE(p.redo());
    CHECK(p.revision_of(id) == 2);
    REQUIRE(p.undo());
    // A new edit after undo gets a fresh revision, never a reused one.
    run(p, replace_object(p, id, gwtest::sample_model(3)));
    CHECK(p.revision_of(id) == 3);
    CHECK_FALSE(p.can_redo());
}

TEST_CASE("consecutive replaces of one object merge into one undo entry", "[project]") {
    Project p;
    const auto a = add(p, gwtest::sample_model(1), "a");
    const auto b = add(p, gwtest::sample_model(1), "b");
    for (unsigned i = 2; i < 10; ++i) run(p, replace_object(p, a, gwtest::sample_model(i)));
    CHECK(*p.get(Ref<VariogramModel>{a}) == gwtest::sample_model(9));
    REQUIRE(p.undo());   // one step undoes the whole drag
    CHECK(*p.get(Ref<VariogramModel>{a}) == gwtest::sample_model(1));
    CHECK(p.revision_of(a) == 1);
    REQUIRE(p.redo());
    CHECK(*p.get(Ref<VariogramModel>{a}) == gwtest::sample_model(9));
    // An edit of another object breaks the merge chain.
    run(p, replace_object(p, b, gwtest::sample_model(5)));
    run(p, replace_object(p, a, gwtest::sample_model(20)));
    REQUIRE(p.undo());
    CHECK(*p.get(Ref<VariogramModel>{a}) == gwtest::sample_model(9));
    REQUIRE(p.undo());
    CHECK(*p.get(Ref<VariogramModel>{b}) == gwtest::sample_model(1));
}

TEST_CASE("rename keeps the revision and does not make dependents stale", "[project]") {
    Project p;
    const auto d = add(p, gwtest::sample_dataset(1), "data");
    const auto e = add(p, gwtest::sample_experimental(1), "exp", {{d, 1}});
    Recorder rec(p);
    run(p, rename_object(p, d, "renamed"));
    CHECK(p.name_of(d) == "renamed");
    CHECK(p.revision_of(d) == 1);
    CHECK_FALSE(p.is_stale(e));
    REQUIRE(rec.batches.size() == 1);
    CHECK(rec.batches[0].size() == 1);
    CHECK(rec.batches[0][0].change == ChangeKind::Modified);
    REQUIRE(p.undo());
    CHECK(p.name_of(d) == "data");
    CHECK(p.undo_label() == "Add exp");
}

TEST_CASE("staleness follows revisions, removal, undo", "[project][stale]") {
    Project p;
    const auto d = add(p, gwtest::sample_dataset(1), "data");
    const auto e = add(p, gwtest::sample_experimental(1), "exp", {{d, 1}});
    const auto m = add(p, gwtest::sample_model(1), "model", {{e, 1}});
    CHECK_FALSE(p.is_stale(e));
    CHECK(p.dependents_of(d) == std::vector<ObjectId>{e});
    CHECK(p.dependencies_of(m) == std::vector<Dependency>{{e, 1}});

    Recorder rec(p);
    run(p, replace_object(p, d, gwtest::sample_dataset(2)));
    CHECK(p.is_stale(e));
    CHECK(p.info(e)->stale);
    CHECK_FALSE(p.is_stale(m));   // only direct dependents: e itself did not change
    REQUIRE(rec.batches.size() == 1);
    REQUIRE(rec.batches[0].size() == 2);
    CHECK(rec.batches[0][0].change == ChangeKind::Modified);
    CHECK(rec.batches[0][1].change == ChangeKind::StalenessChanged);
    CHECK(rec.batches[0][1].id == e);

    REQUIRE(p.undo());   // dataset back at rev 1: fresh again, reported as a staleness flip
    CHECK_FALSE(p.is_stale(e));
    CHECK(rec.count(ChangeKind::StalenessChanged) == 2);

    // Re-deriving: replace e with new deps → fresh.
    REQUIRE(p.redo());
    run(p, replace_object(p, e, gwtest::sample_experimental(2), std::vector<Dependency>{{d, p.revision_of(d)}}));
    CHECK_FALSE(p.is_stale(e));
    CHECK(p.is_stale(m));

    // Removal makes dependents stale; their dependency lists are kept.
    run(p, remove_object(p, d));
    CHECK(p.is_stale(e));
    CHECK(p.dependencies_of(e).size() == 1);
    REQUIRE(p.undo());
    CHECK_FALSE(p.is_stale(e));
}

TEST_CASE("events are batched per command, never re-entrant", "[project][events]") {
    Project p;
    int reentrant_failures = 0;
    std::vector<std::size_t> sizes;
    const int tok = p.subscribe([&](std::span<const ChangeEvent> ev) {
        sizes.push_back(ev.size());
        auto r = p.execute(add_object(p, ObjectId::generate(), GridDef{}, "nested"));
        if (!r && detail_code(r.error()) == "gw.project.reentrant") ++reentrant_failures;
        auto u = p.undo();
        if (!u && detail_code(u.error()) == "gw.project.reentrant") ++reentrant_failures;
    });
    std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
    for (int i = 0; i < 5; ++i) cmds.push_back(add_object(p, ObjectId::generate(), GridDef{}, "g"));
    run(p, make_macro_command("five", std::move(cmds)));
    REQUIRE(sizes == std::vector<std::size_t>{5});
    CHECK(reentrant_failures == 2);
    CHECK(p.list_all().size() == 5);
    REQUIRE(p.undo());
    CHECK(sizes.size() == 2);
    CHECK(sizes[1] == 5);
    CHECK(p.list_all().empty());
    p.unsubscribe(tok);
    REQUIRE(p.redo());
    CHECK(sizes.size() == 2);
}

TEST_CASE("a failing macro rolls back with no events", "[project][events]") {
    Project p;
    const auto existing = add(p, GridDef{}, "g");
    Recorder rec(p);
    std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
    cmds.push_back(add_object(p, ObjectId::generate(), GridDef{}, "a"));
    cmds.push_back(rename_object(p, existing, "renamed"));
    cmds.push_back(remove_object(p, ObjectId::generate()));   // fails
    auto r = p.execute(make_macro_command("bad", std::move(cmds)));
    REQUIRE_FALSE(r);
    CHECK(rec.batches.empty());
    CHECK(p.list_all() == std::vector<ObjectId>{existing});
    CHECK(p.name_of(existing) == "g");
    CHECK(p.undo_label() == "Add g");
}

TEST_CASE("remove restores position on undo; run records cannot be removed", "[project]") {
    Project p;
    const auto a = add(p, GridDef{}, "a");
    const auto b = add(p, GridDef{}, "b");
    const auto c = add(p, GridDef{}, "c");
    run(p, remove_object(p, b));
    CHECK(p.list_all() == std::vector<ObjectId>{a, c});
    REQUIRE(p.undo());
    CHECK(p.list_all() == std::vector<ObjectId>{a, b, c});

    const auto runid = p.begin_run(RunRecord{});
    auto r = p.execute(remove_object(p, runid));
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.run_log_append_only");
    r = p.execute(replace_object(p, runid, RunRecord{}));
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.run_log_append_only");
}

TEST_CASE("binding overrides pin and relink", "[project]") {
    Project p;
    ParameterSet ps;
    ps.operation = "gslib.kt3d";
    ps.values = {{"nx", 10}};
    const auto id = add(p, ps, "kt3d");
    run(p, set_binding_override(p, id, "nx", nlohmann::json(25)));
    CHECK(p.get(Ref<ParameterSet>{id})->overrides.at("nx") == 25);
    CHECK(p.revision_of(id) == 2);
    run(p, set_binding_override(p, id, "nx", std::nullopt));
    CHECK(p.get(Ref<ParameterSet>{id})->overrides.empty());
    REQUIRE(p.undo());
    CHECK(p.get(Ref<ParameterSet>{id})->overrides.at("nx") == 25);
    REQUIRE(p.undo());
    CHECK(p.get(Ref<ParameterSet>{id})->overrides.empty());
    auto bad = p.execute(set_binding_override(p, add(p, GridDef{}, "g"), "x", nlohmann::json(1)));
    REQUIRE_FALSE(bad);
    CHECK(detail_code(bad.error()) == "gw.project.kind_mismatch");
}

TEST_CASE("snapshots survive replacement and removal", "[project]") {
    Project p;
    const auto id = add(p, gwtest::sample_model(1), "m");
    auto snap = p.snapshot(Ref<VariogramModel>{id});
    run(p, replace_object(p, id, gwtest::sample_model(2)));
    run(p, remove_object(p, id));
    REQUIRE(snap);
    CHECK(*snap == gwtest::sample_model(1));
    CHECK_FALSE(p.snapshot(id));
}

TEST_CASE("seeds are odd and distinct", "[project]") {
    Project p;
    std::set<std::int64_t> seen;
    for (int i = 0; i < 1000; ++i) {
        const auto s = p.next_seed();
        CHECK(s % 2 != 0);
        CHECK(seen.insert(s).second);
    }
}

TEST_CASE("active selection emits ActiveChanged", "[project]") {
    Project p;
    Recorder rec(p);
    const auto d = add(p, gwtest::sample_dataset(1), "d");
    ActiveSelection a;
    a.dataset = Ref<Dataset>{d};
    a.variables = {"Cu"};
    p.set_active(a);
    p.set_active(a);   // unchanged: no event
    CHECK(p.active() == a);
    CHECK(rec.count(ChangeKind::ActiveChanged) == 1);
}

TEST_CASE("run log: begin/finish, outside undo", "[project][runs]") {
    Project p;
    Recorder rec(p);
    RunRecord r;
    r.operation = "gslib.sgsim";
    r.backend = RunRecord::Backend::Gslib;
    const auto id = p.begin_run(r);
    const auto* stored = p.get(Ref<RunRecord>{id});
    REQUIRE(stored);
    CHECK(stored->state == RunRecord::State::Running);
    CHECK(stored->started.time_since_epoch().count() != 0);
    CHECK(stored->workdir == std::filesystem::path("runs") / id.to_string());
    CHECK_FALSE(p.can_undo());

    const auto out = add(p, GridDef{}, "result", {{id, p.revision_of(id)}});
    auto bad = p.finish_run(id, RunRecord::State::Running, {});
    REQUIRE_FALSE(bad);
    REQUIRE(p.finish_run(id, RunRecord::State::Succeeded, {out}, "done"));
    stored = p.get(Ref<RunRecord>{id});
    CHECK(stored->state == RunRecord::State::Succeeded);
    CHECK(stored->outputs == std::vector<ObjectId>{out});
    CHECK(stored->log_tail == "done");
    CHECK(rec.count(ChangeKind::RunStateChanged) == 1);
    CHECK_FALSE(p.finish_run(id, RunRecord::State::Failed, {}));
    CHECK(p.runs() == std::vector<ObjectId>{id});
    // Undo removes the result object but never the record.
    REQUIRE(p.undo());
    CHECK_FALSE(p.contains(out));
    CHECK(p.contains(id));
}

TEST_CASE("undo/redo labels and clearing", "[project]") {
    Project p;
    CHECK_FALSE(p.can_undo());
    CHECK(p.undo_label().empty());
    auto r = p.undo();
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == "gw.project.nothing_to_undo");
    add(p, GridDef{}, "grid one");
    CHECK(p.undo_label() == "Add grid one");
    REQUIRE(p.undo());
    CHECK(p.redo_label() == "Add grid one");
    p.clear_undo_stack();
    CHECK_FALSE(p.can_redo());
}

// N-70: undoing a removal gives back only the roles the removal cleared.
TEST_CASE("undo of remove restores only the removed object's roles (N-70)", "[project]") {
    Project p;
    const auto d = add(p, gwtest::sample_dataset(1), "d");
    const auto m = add(p, gwtest::sample_model(1), "m");
    ActiveSelection a;
    a.dataset = Ref<Dataset>{d};
    a.variables = {"Cu"};
    a.model = Ref<VariogramModel>{m};
    p.set_active(a);
    run(p, remove_object(p, m));
    CHECK_FALSE(p.active().model);
    ActiveSelection cleared = p.active();   // the user clears the dataset afterwards
    cleared.dataset.reset();
    cleared.variables.clear();
    p.set_active(cleared);
    Recorder rec(p);
    REQUIRE(p.undo());
    CHECK(p.active().model == Ref<VariogramModel>{m});
    CHECK_FALSE(p.active().dataset);
    CHECK(p.active().variables.empty());
    CHECK(rec.count(ChangeKind::ActiveChanged) == 1);

    // Nothing to give back: no ActiveChanged.
    run(p, remove_object(p, d));
    Recorder rec2(p);
    REQUIRE(p.undo());
    CHECK(rec2.count(ChangeKind::ActiveChanged) == 0);
}

// N-71: a listener that throws does not leave the project locked.
TEST_CASE("a throwing listener does not lock the project (N-71)", "[project]") {
    Project p;
    bool armed = true;
    const int tok = p.subscribe([&](std::span<const ChangeEvent>) {
        if (armed) throw std::runtime_error("listener failed");
    });
    CHECK_THROWS(p.execute(add_object(p, ObjectId::generate(), GridDef{}, "g", {})));
    armed = false;
    CHECK(p.execute(add_object(p, ObjectId::generate(), GridDef{}, "g2", {})));
    p.unsubscribe(tok);
}
