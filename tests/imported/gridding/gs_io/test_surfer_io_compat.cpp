// =============================================================================
//  tests/gs_io/test_surfer_io_compat.cpp — reading vector files written by Surfer
// =============================================================================
//  Regression tests for two reader bugs found by the surfer-compare harness
//  (phase E). The data files in tests/gs_io/data are trimmed copies of files
//  Surfer 30.1 wrote:
//    * surfer_contours_closed.dxf — ExportContours DXF (POLYLINE/VERTEX). The
//      second contour is closed (flag 70 = 129) and repeats its first vertex.
//    * surfer_plot_unquoted_names.bln — PlotDocument.Export2 "bln"; Surfer
//      writes the headers as "2,1 35" (unquoted name = contour level).
// =============================================================================

#include "../../libs/gs_io/src/bln_codec.hpp"
#include "../../libs/gs_io/src/vector_codecs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#ifndef GS_IO_TEST_DATA_DIR
#error "GS_IO_TEST_DATA_DIR must point to tests/gs_io/data"
#endif

using namespace gs::io;

namespace {
std::filesystem::path data_file(const char* name) {
    return std::filesystem::path(GS_IO_TEST_DATA_DIR) / name;
}
}  // namespace

TEST_CASE("DXF: closed POLYLINE from Surfer is stored as an open ring", "[io][dxf][surfer_compat]") {
    const auto ds = read_vector_file(data_file("surfer_contours_closed.dxf"));
    REQUIRE(ds.has_value());
    REQUIRE(ds->features.size() == 2);

    // Open contour (flag 128): the 21 vertices are kept as they are.
    CHECK(ds->features[0].kind != VectorGeomKind::Polygon);
    CHECK(ds->features[0].vertices.size() == 21);

    // Closed contour (flag 129): 39 vertices in the file, the last one equals
    // the first; the ring keeps 38 and does not repeat the start.
    const auto& ring = ds->features[1];
    CHECK(ring.kind == VectorGeomKind::Polygon);
    REQUIRE(ring.vertices.size() == 38);
    const auto& a = ring.vertices.front();
    const auto& b = ring.vertices.back();
    CHECK_FALSE((a.x == b.x && a.y == b.y));
    CHECK(a.x == 22.5);
    CHECK(a.y == 48.4770899157);
}

TEST_CASE("DXF: closed LWPOLYLINE with a repeated closing vertex", "[io][dxf][surfer_compat]") {
    const std::string dxf =
        "0\nSECTION\n2\nENTITIES\n"
        "0\nLWPOLYLINE\n8\n0\n90\n5\n70\n1\n"
        "10\n0\n20\n0\n10\n1\n20\n0\n10\n1\n20\n1\n10\n0\n20\n1\n10\n0\n20\n0\n"
        "0\nLWPOLYLINE\n8\n0\n90\n4\n70\n1\n"
        "10\n0\n20\n0\n10\n2\n20\n0\n10\n2\n20\n2\n10\n0\n20\n2\n"
        "0\nENDSEC\n0\nEOF\n";
    const auto dir = std::filesystem::temp_directory_path() / "gs_surfer_io_compat";
    std::filesystem::create_directories(dir);
    const auto path = dir / "lw_closed.dxf";
    {
        std::ofstream out(path, std::ios::binary);
        out << dxf;
    }
    const auto ds = read_vector_file(path);
    std::filesystem::remove_all(dir);
    REQUIRE(ds.has_value());
    REQUIRE(ds->features.size() == 2);
    CHECK(ds->features[0].kind == VectorGeomKind::Polygon);
    CHECK(ds->features[0].vertices.size() == 4);  // repeated start dropped
    CHECK(ds->features[1].kind == VectorGeomKind::Polygon);
    CHECK(ds->features[1].vertices.size() == 4);  // already open: unchanged
}

TEST_CASE("BLN: unquoted object names as Surfer writes them", "[io][bln][surfer_compat]") {
    const auto file = load_bln(data_file("surfer_plot_unquoted_names.bln"));
    REQUIRE(file.has_value());
    REQUIRE(file->objects.size() == 2);
    CHECK(file->objects[0].name == "35");
    CHECK(file->objects[0].flag == 1);
    CHECK(file->objects[0].vertices.size() == 2);
    CHECK(file->objects[1].name == "35");
    CHECK(file->objects[1].vertices.size() == 5);
    CHECK(file->objects[1].vertices[3].x == 80.0);

    SECTION("comma-separated name") {
        const auto r = parse_bln("2,1,Name\n0,0\n1,1\n");
        REQUIRE(r.has_value());
        CHECK(r->objects[0].name == "Name");
        CHECK(r->objects[0].flag == 1);
    }
    SECTION("name with spaces keeps them; trailing blanks are dropped") {
        const auto r = parse_bln("2,0 Lake shore  \n0,0\n1,1\n");
        REQUIRE(r.has_value());
        CHECK(r->objects[0].name == "Lake shore");
        CHECK(r->objects[0].flag == 0);
    }
    SECTION("quoted names still work, text after the closing quote is still an error") {
        REQUIRE(parse_bln("2,1 \"A b\"\n0,0\n1,1\n").has_value());
        CHECK_FALSE(parse_bln("1,1 \"name\" junk\n0,0\n").has_value());
    }
}
