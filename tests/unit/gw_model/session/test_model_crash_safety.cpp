// Crash safety (docs/gwproj-v1.md §6): a save interrupted at ANY file write
// leaves a project that opens, holding either the previous or the new state.
#include "test_support.hpp"

#include "file_io.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace gw;
using gwtest::add;
using gwtest::run;
namespace fs = std::filesystem;
namespace pd = gw::persistence::detail;

namespace {

struct FaultGuard {
    ~FaultGuard() { pd::set_write_fault(-1); }
};

void copy_dir(const fs::path& from, const fs::path& to) {
    fs::remove_all(to);
    fs::copy(from, to, fs::copy_options::recursive);
}

}  // namespace

TEST_CASE("a crash at any write during save leaves a loadable project", "[persist][crash]") {
    FaultGuard guard;
    gwtest::TempDir tmp("gwproj_crash");
    const auto base = tmp / "base.gwproj";

    // Version 1 on disk.
    Project p;
    const auto d = add(p, gwtest::sample_dataset(1), "data");
    const auto m = add(p, gwtest::sample_model(1), "model", {{d, 1}});
    const auto g = add(p, gwtest::sample_grid(1), "grid", {{d, 1}});
    const auto gone = add(p, gwtest::sample_experimental(1), "to be removed");
    auto stack = GridStack::create(gwtest::sample_grid(1).def, 2, tmp / "stack_v1.gwgrid");
    REQUIRE(stack);
    const auto s = add(p, *stack, "stack");
    REQUIRE(p.save_as(base));
    const auto image_v1 = gwtest::project_image(p);

    // Version 2 in memory: every kind of change, including sidecar rewrites
    // with a different shape (more columns and rows, other bands).
    run(p, replace_object(p, d, gwtest::sample_dataset(2, 40)));
    run(p, replace_object(p, m, gwtest::sample_model(2), std::vector<Dependency>{{d, p.revision_of(d)}}));
    Grid g2 = gwtest::sample_grid(2);
    g2.band_names = {"mean"};
    g2.bands.pop_back();
    run(p, replace_object(p, g, g2));
    run(p, remove_object(p, gone));
    run(p, rename_object(p, s, "stack renamed"));
    add(p, gwtest::sample_model(3), "new model");
    auto stack2 = GridStack::create(gwtest::sample_grid(3).def, 1, tmp / "stack_new.gwgrid");
    REQUIRE(stack2);
    add(p, *stack2, "new stack");
    const auto image_v2 = gwtest::project_image(p);

    // Opens a copy of v1 and brings it to v2 through the same commands.
    auto prepare = [&](const fs::path& dir) {
        copy_dir(base, dir);
        auto q = Project::open(dir);
        REQUIRE(q);
        run(*q, replace_object(*q, d, *p.find(d)));
        run(*q, replace_object(*q, m, *p.find(m), p.dependencies_of(m)));
        run(*q, replace_object(*q, g, *p.find(g)));
        run(*q, remove_object(*q, gone));
        run(*q, rename_object(*q, s, "stack renamed"));
        for (const auto& id : p.list_all())
            if (!q->contains(id)) run(*q, add_object(*q, id, *p.find(id), p.name_of(id), p.dependencies_of(id)));
        REQUIRE(gwtest::project_image(*q) == image_v2);
        return std::move(*q);
    };

    // How many writes does the save take?
    int total = 0;
    {
        Project q = prepare(tmp / "measure.gwproj");
        pd::set_write_fault(1 << 30);   // counting only
        REQUIRE(q.save());
        total = pd::atomic_write_count();
        pd::set_write_fault(-1);
    }
    REQUIRE(total >= 6);

    // Crash at write k for every k (and past the end: no crash).
    for (int k = 0; k <= total + 2; ++k) {
        CAPTURE(k);
        const auto dir = tmp / ("crash_" + std::to_string(k) + ".gwproj");
        Project qq = prepare(dir);
        Project* q = &qq;
        pd::set_write_fault(k);
        const auto saved = q->save();
        pd::set_write_fault(-1);
        CHECK(static_cast<bool>(saved) == (k >= total));

        auto r = Project::open(dir);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r);   // always loadable
        const auto image = gwtest::project_image(*r);
        if (k >= total) {
            CHECK(image == image_v2);
        } else {
            // The previous project.json is still in place: same object list as v1.
            REQUIRE(r->list_all() == Project::open(base)->list_all());
            // Every object is internally consistent (dataset metadata matches its columns).
            for (const auto& id : r->list(ObjectKind::Dataset)) {
                const auto* ds = r->get(Ref<Dataset>{id});
                for (const auto& [role, idx] : ds->roles)
                    for (auto i : idx) CHECK(i < ds->columns.size());
                for (const auto& w : ds->weights) CHECK(w.w.size() == ds->row_count());
            }
            for (const auto& id : r->list(ObjectKind::Grid)) CHECK(r->get(Ref<Grid>{id})->validate());
            // Unchanged objects are exactly as in v1; changed ones are v1 or v2.
            for (const auto& obj : image) {
                bool matches = false;
                for (const auto& o1 : image_v1)
                    matches = matches || (o1["id"] == obj["id"] && o1["payload"] == obj["payload"]);
                for (const auto& o2 : image_v2)
                    matches = matches || (o2["id"] == obj["id"] && o2["payload"] == obj["payload"]);
                CHECK(matches);
            }
        }
        // A later save completes the interrupted one.
        REQUIRE(q->save());
        auto r2 = Project::open(dir);
        REQUIRE(r2);
        CHECK(gwtest::project_image(*r2) == image_v2);
    }
}

// N-16: a sidecar that wins on load (crash after the .gwcol rename, before the
// object file's) brings its own part revisions, so stale_dependency sees the
// changed column.
TEST_CASE("a winning sidecar restores its part revisions (N-16)", "[persist][crash]") {
    FaultGuard guard;
    gwtest::TempDir tmp("gwproj_n16");
    const auto dir = tmp / "p.gwproj";
    Project p;
    Dataset v1 = gwtest::sample_dataset(1);
    const auto d = add(p, v1, "data");
    REQUIRE(p.save_as(dir));

    Dataset v2 = v1;
    auto& last = v2.columns.back();
    for (auto& x : last.values) x += 1.0;
    run(p, replace_object(p, d, v2));
    const auto expected = p.info(d)->part_revisions;
    REQUIRE(expected.at("column:" + last.name) == p.revision_of(d));

    pd::set_write_fault(1);   // .gwcol written, objects/<id>.json not
    REQUIRE_FALSE(p.save());
    pd::set_write_fault(-1);

    auto r = Project::open(dir);
    REQUIRE(r);
    CHECK(r->revision_of(d) == p.revision_of(d));
    CHECK(r->info(d)->part_revisions == expected);
}

// N-17: after an undo the revision goes down; a sidecar written with the lower
// revision must still win over the newer-numbered object file.
TEST_CASE("a winning sidecar with a lower revision after undo (N-17)", "[persist][crash]") {
    FaultGuard guard;
    gwtest::TempDir tmp("gwproj_n17");
    const auto dir = tmp / "p.gwproj";
    Project p;
    const auto d = add(p, gwtest::sample_dataset(1), "data");
    const auto image_v1 = gwtest::project_image(p);
    run(p, replace_object(p, d, gwtest::sample_dataset(2, 40)));
    REQUIRE(p.save_as(dir));
    const Revision r2 = p.revision_of(d);

    REQUIRE(p.undo());
    REQUIRE(p.revision_of(d) < r2);
    pd::set_write_fault(1);
    REQUIRE_FALSE(p.save());
    pd::set_write_fault(-1);

    auto r = Project::open(dir);
    REQUIRE(r);
    CHECK(r->revision_of(d) == p.revision_of(d));
    const auto* ds = r->get(Ref<Dataset>{d});
    REQUIRE(ds);
    for (const auto& [role, idx] : ds->roles)
        for (auto i : idx) CHECK(i < ds->columns.size());
    for (const auto& w : ds->weights) CHECK(w.w.size() == ds->row_count());
    CHECK(gwtest::project_image(*r)[0]["payload"] == image_v1[0]["payload"]);
}
