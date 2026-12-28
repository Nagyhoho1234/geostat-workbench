// GeoEAS codec: points and grids, UNEST mapping, trimming, origin shift.
#include "test_support.hpp"

#include "gw/model/geoeas.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>

using namespace gw;
namespace fs = std::filesystem;

TEST_CASE("parse: header, extra tokens, records spanning lines, D exponents", "[geoeas]") {
    const char* text =
        "Test data\n"
        "3   10 1 1\n"
        "X coord\n"
        "Y coord\n"
        "Cu\n"
        "1.0 2.0 3.5\n"
        "4.0 5.0\n"
        "  -999\n"
        "7.0 8.0 1.5D+02\n";
    geoeas::ReadOptions o;
    o.unest = {-999.0};
    auto t = geoeas::parse(text, o);
    REQUIRE(t);
    CHECK(t->title == "Test data");
    CHECK(t->header_extra == std::vector<std::string>{"10", "1", "1"});
    CHECK(t->names == std::vector<std::string>{"X coord", "Y coord", "Cu"});
    REQUIRE(t->rows() == 3);
    CHECK(t->columns[2][0] == 3.5);
    CHECK(std::isnan(t->columns[2][1]));
    CHECK(t->columns[2][2] == 150.0);
}

TEST_CASE("parse: trimming limits and errors", "[geoeas]") {
    geoeas::ReadOptions o;
    o.tmin = 0.0;
    o.tmax = 100.0;
    auto t = geoeas::parse("t\n1\nv\n-1\n5\n100\n99.9\n", o);
    REQUIRE(t);
    CHECK(std::isnan(t->columns[0][0]));
    CHECK(t->columns[0][1] == 5.0);
    CHECK(std::isnan(t->columns[0][2]));   // >= tmax is trimmed, as in GSLIB
    CHECK(t->columns[0][3] == 99.9);

    CHECK(detail_code(geoeas::parse("t\nx\nv\n1\n").error()) == "gw.geoeas.parse");
    CHECK(detail_code(geoeas::parse("t\n2\na\nb\n1 2 3\n").error()) == "gw.geoeas.parse");
    CHECK(detail_code(geoeas::parse("t\n1\na\n1 abc\n").error()) == "gw.geoeas.parse");
    CHECK(detail_code(geoeas::parse("t\n3\na\n").error()) == "gw.geoeas.parse");
    CHECK_FALSE(geoeas::parse(""));
}

TEST_CASE("VarioWin fixtures read", "[geoeas]") {
    auto t = geoeas::read(fs::path(GW_VARIOWIN_FIXTURES) / "GOSSAN.DAT");
    REQUIRE(t);
    CHECK(t->names.size() == 7);
    CHECK(t->names[1].rfind("easting", 0) == 0);
    CHECK(t->rows() == 555 - 9);
    CHECK(t->columns[1][0] == -2048.7);
    auto pca = geoeas::read(fs::path(GW_VARIOWIN_FIXTURES) / "PCA.DAT");
    REQUIRE(pca);
    CHECK(pca->names.size() == 8);
}

TEST_CASE("points: dataset roles, origin shift both ways", "[geoeas]") {
    gwtest::TempDir tmp("geoeas_pts");
    Dataset ds = gwtest::sample_dataset(5, 12);
    ds.columns[4].values[3] = gwtest::kNaN;
    const auto file = tmp / "pts.dat";
    geoeas::PointExport ex;
    ex.columns = {0, 1, 2, 3};
    ex.weight_sets = {"declus"};
    geoeas::WriteOptions wo;
    wo.precision = 17;
    REQUIRE(geoeas::write_points(file, ds, ex, wo));

    auto t = geoeas::read(file);
    REQUIRE(t);
    CHECK(t->names == std::vector<std::string>{"x", "y", "z", "Cu", "declus"});
    CHECK(t->columns[0][0] == ds.columns[0].values[0] - 500000.0);   // shifted for GSLIB
    CHECK(t->columns[1][0] == ds.columns[1].values[0] - 5000000.0);
    CHECK(t->columns[3][0] == ds.columns[3].values[0]);               // variables unchanged
    CHECK(t->columns[4][1] == 1.5);

    geoeas::PointSpec spec;
    spec.x = 0;
    spec.y = 1;
    spec.z = 2;
    spec.variables = {3};
    spec.origin_shift = ds.origin_shift;
    auto back = geoeas::read_points(file, spec);
    REQUIRE(back);
    CHECK(back->is3d());
    CHECK(back->origin_shift == ds.origin_shift);
    for (std::size_t i = 0; i < 12; ++i) {
        // Shift and unshift round in double precision at the shift's magnitude.
        CHECK(std::abs(back->columns[0].values[i] - ds.columns[0].values[i]) < 1e-6);
        CHECK(std::abs(back->columns[1].values[i] - ds.columns[1].values[i]) < 1e-6);
    }
    CHECK(back->roles.at(ColumnRole::Variable) == std::vector<std::size_t>{3});

    // NaN is written as the UNEST code and read back as NaN when declared.
    geoeas::PointExport all;
    REQUIRE(geoeas::write_points(tmp / "all.dat", ds, all));
    geoeas::ReadOptions ro;
    ro.unest = {-999.0};
    auto t2 = geoeas::read(tmp / "all.dat", ro);
    REQUIRE(t2);
    CHECK(std::isnan(t2->columns[4][3]));

    // Default variables: all non-coordinate columns.
    geoeas::PointSpec xy;
    xy.x = 0;
    xy.y = 1;
    auto d2 = geoeas::to_dataset(*t2, xy);
    REQUIRE(d2);
    CHECK_FALSE(d2->is3d());
    CHECK(d2->roles.at(ColumnRole::Variable) == std::vector<std::size_t>{2, 3, 4});
    xy.x = 9;
    CHECK(detail_code(geoeas::to_dataset(*t2, xy).error()) == "gw.geoeas.bad_column");
}

TEST_CASE("grids: GSLIB order, bands, size check", "[geoeas]") {
    gwtest::TempDir tmp("geoeas_grid");
    const Grid g = gwtest::sample_grid(3);
    REQUIRE(geoeas::write_grid(tmp / "g.out", g));
    geoeas::ReadOptions ro;
    ro.unest = {-999.0};
    auto back = geoeas::read_grid(tmp / "g.out", g.def, ro);
    REQUIRE(back);
    CHECK(back->band_names == g.band_names);
    CHECK(back->bands[0][5] == g.bands[0][5]);
    CHECK(std::isnan(back->bands[1][1]));
    GridDef wrong = g.def;
    wrong.nx += 1;
    CHECK(detail_code(geoeas::read_grid(tmp / "g.out", wrong).error()) == "gw.geoeas.grid_size");
}

TEST_CASE("realizations into a GridStack", "[geoeas][gridstack]") {
    gwtest::TempDir tmp("geoeas_real");
    GridDef def;
    def.nx = 3;
    def.ny = 2;
    std::string text = "sgsim realizations\n1 3 2 1\nvalue\n";
    for (int r = 0; r < 4; ++r)
        for (int i = 0; i < 6; ++i) text += (i == 2 && r == 1 ? std::string("-99") : std::to_string(r * 10 + i)) + "\n";
    {
        std::ofstream(tmp / "sgsim.out") << text;
    }
    geoeas::ReadOptions ro;
    ro.unest = {-99.0};
    auto s = geoeas::read_realizations(tmp / "sgsim.out", def, 0, 0, tmp / "stack.gwgrid", ro);
    REQUIRE(s);
    CHECK(s->realizations() == 4);
    auto r1 = s->read(1);
    REQUIRE(r1);
    CHECK((*r1)[0] == 10.0f);
    CHECK(std::isnan((*r1)[2]));
    auto r3 = s->read(3);
    CHECK((*r3)[5] == 35.0f);
    // Wrong explicit count.
    CHECK_FALSE(geoeas::read_realizations(tmp / "sgsim.out", def, 3, 0, tmp / "s3.gwgrid", ro));
}
