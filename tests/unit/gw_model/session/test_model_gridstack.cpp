// GridStack: memory-mapped float32 realization stack in a .gwgrid file.
#include "test_support.hpp"

#include "file_io.hpp"
#include "persistence_internal.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>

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

// V-F1 (wave 4): GridDef::to_gs2d nodes are bit-identical to xmn + c * xsiz.
TEST_CASE("to_gs2d nodes equal the GridDef's node coordinates", "[model][grid][v-f1]") {
    auto check = [](std::int64_t nx, double xmn, double xsiz, std::int64_t ny, double ymn, double ysiz) {
        GridDef d;
        d.nx = nx;
        d.ny = ny;
        d.xmn = xmn;
        d.ymn = ymn;
        d.xsiz = xsiz;
        d.ysiz = ysiz;
        auto g = d.to_gs2d();
        REQUIRE(g.has_value());
        std::int64_t bad = 0;
        for (std::int64_t c = 0; c < nx; ++c)
            if (g->x_at(static_cast<std::uint64_t>(c)) != xmn + static_cast<double>(c) * xsiz) ++bad;
        for (std::int64_t r = 0; r < ny; ++r)
            if (g->y_at(static_cast<std::uint64_t>(r)) != ymn + static_cast<double>(r) * ysiz) ++bad;
        return bad;
    };
    // The validation case (docs/validation/findings.md V-F1): 78 of 87 nodes moved before the fix.
    CHECK(check(87, 158.756, (8262.244 - 158.756) / 86.0, 2, 0.0, 1.0) == 0);
    // Pseudo-random grids with 3-decimal limits.
    std::uint64_t s = 12345;
    auto next = [&] {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(s >> 11) / 9007199254740992.0;
    };
    std::int64_t total_bad = 0;
    for (int k = 0; k < 2000; ++k) {
        const auto n = static_cast<std::int64_t>(2 + next() * 198);
        const double lo = std::round(next() * 1e6) / 1e3, hi = lo + std::round(1 + next() * 1e7) / 1e3;
        total_bad += check(n, lo, (hi - lo) / static_cast<double>(n - 1), 2, 0.0, 1.0);
    }
    CHECK(total_bad == 0);
}

// N-21: cell counts and stack sizes that would overflow are rejected.
TEST_CASE("oversized grids and stacks are rejected (N-21)", "[gridstack]") {
    GridDef huge;
    huge.nx = huge.ny = huge.nz = std::int64_t{1} << 22;   // 2^66 cells
    CHECK_FALSE(huge.validate());
    GridDef ok;
    ok.nx = ok.ny = 1000;
    CHECK(ok.validate());

    // A crafted stack with nreal = 2^62 on one cell: cells*nreal*4 wraps to 0,
    // so a file holding only the header used to pass the size check.
    gwtest::TempDir tmp("gridstack_n21");
    namespace pd = gw::persistence::detail;
    GridDef one;
    const auto path = tmp / "crafted.gwgrid";
    const std::string prefix =
        pd::make_sidecar_prefix(persistence::kGwgridMagic, pd::stack_header(one, std::int64_t{1} << 62), pd::kGwgridAlign);
    std::ofstream(path, std::ios::binary).write(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    auto s = GridStack::open(path);
    REQUIRE_FALSE(s);
    CHECK(s.error().detail == "gw.persist.corrupt");
    CHECK_FALSE(GridStack::create(huge, 1, tmp / "huge.gwgrid"));
}
