// Stress tests of the project session (label "stress", E-D-7): repeated
// save/load cycles with edits in between, and a large grid, data set and
// realization stack through one save/open. Sizes are chosen to finish in
// seconds on a release build; GW_STRESS_SCALE (integer >= 1) multiplies them.
#include "test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

using namespace gw;
using gwtest::add;
using gwtest::run;
namespace fs = std::filesystem;

namespace {

int stress_scale() {
    const char* s = std::getenv("GW_STRESS_SCALE");   // NOLINT(concurrency-mt-unsafe): read once per test
    if (!s) return 1;
    const int v = std::atoi(s);
    return v >= 1 ? v : 1;
}

bool same_value(double a, double b) { return (std::isnan(a) && std::isnan(b)) || a == b; }
bool same_value(float a, float b) { return (std::isnan(a) && std::isnan(b)) || a == b; }

template <class T>
std::size_t count_mismatches(const std::vector<T>& a, const std::vector<T>& b) {
    if (a.size() != b.size()) return std::max(a.size(), b.size());
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!same_value(a[i], b[i])) ++n;
    return n;
}

}  // namespace

TEST_CASE("repeated save/open cycles with edits keep the project exact", "[stress][persist]") {
    gwtest::TempDir tmp("gwproj_stress_cycles");
    const int cycles = 40 * stress_scale();
    const auto dir = tmp / "Cycles.gwproj";

    std::vector<ObjectId> models;
    std::vector<ObjectId> datasets;
    {
        Project p;
        p.set_name("Stress cycles");
        for (unsigned i = 0; i < 20; ++i) {
            datasets.push_back(add(p, gwtest::sample_dataset(i, 200), "data" + std::to_string(i)));
            models.push_back(add(p, gwtest::sample_model(i), "model" + std::to_string(i), {{datasets.back(), 1}}));
        }
        add(p, gwtest::sample_grid(1), "grid");
        REQUIRE(p.save_as(dir));
    }

    for (int c = 0; c < cycles; ++c) {
        INFO("cycle " << c);
        auto q = Project::open(dir);
        REQUIRE(q);
        const auto k = static_cast<std::size_t>(c) % models.size();
        // Edit, add and remove objects, then save incrementally.
        run(*q, replace_object(*q, models[k], gwtest::sample_model(1000u + static_cast<unsigned>(c))));
        run(*q, replace_object(*q, datasets[k], gwtest::sample_dataset(2000u + static_cast<unsigned>(c), 200)));
        const auto extra = add(*q, gwtest::sample_experimental(static_cast<unsigned>(c)), "ev" + std::to_string(c));
        if (c % 3 == 2) run(*q, remove_object(*q, extra));
        REQUIRE(q->save());
        const auto image = gwtest::project_image(*q);

        auto r = Project::open(dir);
        REQUIRE(r);
        REQUIRE(gwtest::project_image(*r) == image);
        CHECK_FALSE(r->is_dirty());
    }

    auto final_project = Project::open(dir);
    REQUIRE(final_project);
    // 41 initial objects plus the experimental variograms that were kept.
    CHECK(final_project->list_all().size() == 41u + static_cast<std::size_t>(cycles - cycles / 3));
}

TEST_CASE("large grid, data set and realization stack round trip", "[stress][persist][large]") {
    gwtest::TempDir tmp("gwproj_stress_large");
    const int scale = stress_scale();
    const auto dir = tmp / "Large.gwproj";

    // 1.2 M cells x 2 bands of float64, 200 k rows x 5 columns, 50 realizations
    // of 120 k cells.
    Grid g;
    g.def.nx = 200;
    g.def.ny = 150;
    g.def.nz = 40L * scale;
    g.def.xmn = 0.5;
    g.def.ymn = 0.5;
    g.def.zmn = 0.5;
    g.band_names = {"estimate", "variance"};
    const auto cells = static_cast<std::size_t>(g.def.cell_count());
    for (int b = 0; b < 2; ++b) {
        std::vector<double> v(cells);
        for (std::size_t i = 0; i < cells; ++i)
            v[i] = (i % 997 == 0) ? gwtest::kNaN : std::sin(static_cast<double>(i) * 1e-3) * (b + 1) + 1e-9 * static_cast<double>(i);
        g.bands.push_back(std::move(v));
    }
    const Grid grid_copy = g;
    const Dataset ds = gwtest::sample_dataset(7, 200000 * static_cast<std::size_t>(scale));

    GridDef sdef;
    sdef.nx = 100;
    sdef.ny = 120;
    sdef.nz = 10;
    const std::int64_t nreal = 50L * scale;
    auto stack = GridStack::create(sdef, nreal, tmp / "outside.gwgrid");
    REQUIRE(stack);
    const auto scells = static_cast<std::size_t>(sdef.cell_count());
    auto real_values = [&](std::int64_t r) {
        std::vector<float> v(scells);
        for (std::size_t i = 0; i < scells; ++i)
            v[i] = (i % 1009 == 0) ? std::nanf("") : static_cast<float>(r) + 1e-4f * static_cast<float>(i % 10007);
        return v;
    };
    for (std::int64_t r = 0; r < nreal; ++r) {
        const auto v = real_values(r);
        REQUIRE(stack->write(r, v));
    }

    ObjectId gid, did, sid;
    {
        Project p;
        gid = add(p, std::move(g), "big grid");
        did = add(p, ds, "big data", {});
        sid = add(p, std::move(*stack), "realizations");
        REQUIRE(p.save_as(dir));
    }

    auto q = Project::open(dir);
    REQUIRE(q);
    const auto* g2 = q->get(Ref<Grid>{gid});
    REQUIRE(g2);
    CHECK(g2->def == grid_copy.def);
    REQUIRE(g2->bands.size() == 2);
    CHECK(count_mismatches(g2->bands[0], grid_copy.bands[0]) == 0);
    CHECK(count_mismatches(g2->bands[1], grid_copy.bands[1]) == 0);

    const auto* d2 = q->get(Ref<Dataset>{did});
    REQUIRE(d2);
    REQUIRE(d2->columns.size() == ds.columns.size());
    for (std::size_t c = 0; c < ds.columns.size(); ++c)
        CHECK(count_mismatches(d2->columns[c].values, ds.columns[c].values) == 0);

    const auto* s2 = q->get(Ref<GridStack>{sid});
    REQUIRE(s2);
    REQUIRE(s2->realizations() == nreal);
    for (std::int64_t r = 0; r < nreal; r += 7) {
        auto v = s2->read(r);
        REQUIRE(v);
        CHECK(count_mismatches(*v, real_values(r)) == 0);
    }
}
