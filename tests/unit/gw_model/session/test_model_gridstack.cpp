// GridStack: memory-mapped float32 realization stack in a .gwgrid file.
#include "test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace gw;
namespace fs = std::filesystem;

TEST_CASE("create, write, read, reopen", "[gridstack]") {
    gwtest::TempDir tmp("stack");
    GridDef def;
    def.nx = 70;
    def.ny = 50;
    def.nz = 3;   // 10500 cells: realizations straddle mapping granularity
    auto s = GridStack::create(def, 5, tmp / "sub" / "s.gwgrid");
    REQUIRE(s);
    CHECK(s->realizations() == 5);
    CHECK(s->def() == def);
    auto fresh = s->read(2);
    REQUIRE(fresh);
    CHECK(std::isnan((*fresh)[0]));   // NaN until written
    const auto cells = static_cast<std::size_t>(def.cell_count());
    for (std::int64_t r = 0; r < 5; ++r) {
        std::vector<float> v(cells);
        for (std::size_t i = 0; i < cells; ++i) v[i] = static_cast<float>(r * 100000 + static_cast<std::int64_t>(i));
        REQUIRE(s->write(r, v));
    }
    auto o = GridStack::open(tmp / "sub" / "s.gwgrid");
    REQUIRE(o);
    CHECK(o->def() == def);
    for (std::int64_t r = 0; r < 5; ++r) {
        auto v = o->read(r);
        REQUIRE(v);
        CHECK((*v)[0] == static_cast<float>(r * 100000));
        CHECK((*v)[cells - 1] == static_cast<float>(r * 100000 + static_cast<std::int64_t>(cells) - 1));
    }
    // No handle stays open: the file can be renamed and removed right away.
    fs::rename(tmp / "sub" / "s.gwgrid", tmp / "moved.gwgrid");
    fs::remove(tmp / "moved.gwgrid");
}

TEST_CASE("errors and summary", "[gridstack]") {
    gwtest::TempDir tmp("stack2");
    GridDef def;
    def.nx = 2;
    def.ny = 2;
    auto s = GridStack::create(def, 3, tmp / "s.gwgrid");
    REQUIRE(s);
    CHECK(detail_code(s->read(3).error()) == "gw.grid.realization_out_of_range");
    CHECK(detail_code(s->read(-1).error()) == "gw.grid.realization_out_of_range");
    std::vector<float> wrong(3);
    CHECK_FALSE(s->write(0, wrong));
    CHECK_FALSE(GridStack::create(def, 0, tmp / "zero.gwgrid"));
    GridDef bad;
    bad.nx = 0;
    CHECK_FALSE(GridStack::create(bad, 1, tmp / "bad.gwgrid"));
    CHECK(detail_code(GridStack::open(tmp / "missing.gwgrid").error()) == persistence::kMissingFile);
    // A float64 grid file is not a stack.
    REQUIRE(persistence::write_gwgrid(tmp / "grid.gwgrid", gwtest::sample_grid(1)));
    CHECK(detail_code(GridStack::open(tmp / "grid.gwgrid").error()) == persistence::kCorruptFile);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(s->write(0, std::vector<float>{1, 2, 3, nan}));
    REQUIRE(s->write(1, std::vector<float>{3, 2, 5, nan}));
    REQUIRE(s->write(2, std::vector<float>{5, 2, 7, 4}));
    JobContext job;
    auto g = s->summary(job);
    REQUIRE(g);
    CHECK(g->band_names == std::vector<std::string>{"mean", "variance"});
    CHECK(g->bands[0][0] == 3.0);
    CHECK(std::abs(g->bands[1][0] - 8.0 / 3.0) < 1e-12);
    CHECK(g->bands[1][1] == 0.0);
    CHECK(g->bands[0][3] == 4.0);   // NaN realizations skipped
    job.request_cancel();
    CHECK(s->summary(job).error().code == ErrorCode::Cancelled);
}
