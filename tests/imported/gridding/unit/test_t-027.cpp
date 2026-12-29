// =============================================================================
//  tests/unit/test_t-027.cpp — .BLN blanking / breakline / fault codec
//  (Task T-027; Doc 04 §3, Spec Ch. 4 & 7).
//
//  Verification gate:
//    * flag 0 and flag 1 blanking polygons;
//    * 3D breaklines with Z;
//    * multi-ring polygons with islands / lakes;
//    * points, polylines, canonical round-trip, reader tolerances, malformed
//      inputs, semantic helpers and file I/O.
// =============================================================================

#include "../../libs/gs_io/src/bln_codec.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cstddef>
#include <system_error>
#include <utility>

using namespace gs::io;
using gs::core::ErrorCode;
using gs::core::Point3D;

namespace {

BlnObject make_point(double x, double y) {
    BlnObject o;
    o.type = BlnGeometryType::Point;
    o.flag = 1;
    o.vertices = {Point3D{x, y, 0.0}};
    return o;
}

BlnObject make_polyline(std::vector<Point3D> pts, bool has_z = false) {
    BlnObject o;
    o.type = BlnGeometryType::Polyline;
    o.flag = 0;
    o.has_z = has_z;
    o.vertices = std::move(pts);
    return o;
}

BlnObject make_polygon(std::vector<Point3D> ring, int flag) {
    BlnObject o;
    o.type = BlnGeometryType::Polygon;
    o.flag = flag;
    o.vertices = std::move(ring);
    return o;
}

// The documented 13-vertex complex-polygon example: 7-point outer ring +
// 5-point island ring + return to the outer start vertex.
const char* kComplexPolygonText =
    "13,0\n"
    "0,0\n"
    "10,0\n"
    "10,10\n"
    "6,10\n"
    "6,6\n"
    "4,6\n"
    "0,0\n"
    "2,2\n"
    "5,2\n"
    "5,5\n"
    "2,5\n"
    "2,2\n"
    "0,0\n";

}  // namespace

// --- Points --------------------------------------------------------------------

TEST_CASE("BLN: single-vertex object is a Point", "[t027][bln][point]") {
    const auto r = parse_bln("1,1\n10,20\n");
    REQUIRE(r.has_value());
    REQUIRE(r->objects.size() == 1);
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Point);
    REQUIRE(o.flag == 1);
    REQUIRE(o.flag_present);
    REQUIRE_FALSE(o.has_z);
    REQUIRE(o.name.empty());
    REQUIRE(o.inner_rings.empty());
    REQUIRE(o.vertices.size() == 1);
    REQUIRE(o.vertices[0].x == 10.0);
    REQUIRE(o.vertices[0].y == 20.0);
    REQUIRE(classify_bln(*r) == BlnKind::Fault);
}

TEST_CASE("BLN: point may carry a quoted name", "[t027][bln][point]") {
    const auto r = parse_bln("1,0 \"P-name 1\"\n-3.5,4.25\n");
    REQUIRE(r.has_value());
    REQUIRE(r->objects.size() == 1);
    REQUIRE(r->objects[0].type == BlnGeometryType::Point);
    REQUIRE(r->objects[0].flag == 0);
    REQUIRE(r->objects[0].name == "P-name 1");
    REQUIRE(r->objects[0].vertices[0].x == -3.5);
    REQUIRE(r->objects[0].vertices[0].y == 4.25);
}

// --- Polylines (faults) ----------------------------------------------------------

TEST_CASE("BLN: open vertex list is a Polyline (fault)", "[t027][bln][polyline]") {
    const auto r = parse_bln("4,0\n0,0\n10,0\n10,10\n20,10\n");
    REQUIRE(r.has_value());
    REQUIRE(r->objects.size() == 1);
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polyline);
    REQUIRE(o.flag == 0);
    REQUIRE_FALSE(o.has_z);
    REQUIRE(o.vertices.size() == 4);
    REQUIRE(o.vertices[3].x == 20.0);
    REQUIRE(o.vertices[3].y == 10.0);
    REQUIRE(classify_bln(*r) == BlnKind::Fault);
}

TEST_CASE("BLN: two-vertex polyline is not a polygon", "[t027][bln][polyline]") {
    const auto r = parse_bln("2,0\n0,0\n1,1\n");
    REQUIRE(r.has_value());
    REQUIRE(r->objects[0].type == BlnGeometryType::Polyline);
    REQUIRE(r->objects[0].vertices.size() == 2);
}

// --- Closed polygons and blanking flags ---------------------------------------

TEST_CASE("BLN: closed ring is a Polygon with flag 1 (NoData inside)",
          "[t027][bln][polygon][flag]") {
    const auto r = parse_bln("5,1\n0,0\n10,0\n10,10\n0,10\n0,0\n");
    REQUIRE(r.has_value());
    REQUIRE(r->objects.size() == 1);
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polygon);
    REQUIRE(o.flag == 1);
    REQUIRE(o.flag_present);
    REQUIRE(is_nodata_inside(o));
    REQUIRE(o.vertices.size() == 5);
    REQUIRE(o.vertices.front().x == o.vertices.back().x);
    REQUIRE(o.vertices.front().y == o.vertices.back().y);
    REQUIRE(o.inner_rings.empty());
    REQUIRE(classify_bln(*r) == BlnKind::Blanking);
}

TEST_CASE("BLN: closed ring with flag 0 (NoData outside)", "[t027][bln][polygon][flag]") {
    const auto r = parse_bln("5,0\n0,0\n10,0\n10,10\n0,10\n0,0\n");
    REQUIRE(r.has_value());
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polygon);
    REQUIRE(o.flag == 0);
    REQUIRE_FALSE(is_nodata_inside(o));
    REQUIRE(o.vertices.size() == 5);
    REQUIRE(o.inner_rings.empty());
}

TEST_CASE("BLN: polygon with omitted flag defaults to 1 and records absence",
          "[t027][bln][polygon][flag]") {
    const auto r = parse_bln("4\n0,0\n1,0\n1,1\n0,0\n");
    REQUIRE(r.has_value());
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polygon);
    REQUIRE(o.flag == 1);
    REQUIRE_FALSE(o.flag_present);
    REQUIRE(o.vertices.size() == 4);
}

// --- 3D breaklines ---------------------------------------------------------------

TEST_CASE("BLN: 3D breakline preserves Z per vertex", "[t027][bln][breakline][z]") {
    const auto r = parse_bln("3,0 \"Ridge\"\n0,0,100\n10,5,150.5\n20,0,200\n");
    REQUIRE(r.has_value());
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polyline);
    REQUIRE(o.has_z);
    REQUIRE(o.name == "Ridge");
    REQUIRE(o.vertices.size() == 3);
    REQUIRE(o.vertices[0].z == 100.0);
    REQUIRE(o.vertices[1].z == 150.5);
    REQUIRE(o.vertices[1].y == 5.0);
    REQUIRE(o.vertices[2].z == 200.0);
    REQUIRE(classify_bln(*r) == BlnKind::Breakline);
}

TEST_CASE("BLN: 3D breakline accepts flag omitted and whitespace separators",
          "[t027][bln][breakline][z]") {
    const auto r = parse_bln("3\n0 0 1.5\n1 0 2.5\n1 1 3.5\n");
    REQUIRE(r.has_value());
    const BlnObject& o = r->objects[0];
    REQUIRE(o.has_z);
    REQUIRE(o.type == BlnGeometryType::Polyline);
    REQUIRE(o.vertices[2].z == 3.5);
    REQUIRE(classify_bln(*r) == BlnKind::Breakline);
}

TEST_CASE("BLN: 3D closed polygon keeps Z on outer and inner rings",
          "[t027][bln][polygon][z]") {
    // The sub-ring is followed by a return to the outer start vertex.
    const auto r = parse_bln(
        "9,1\n"
        "0,0,10\n10,0,10\n10,10,10\n0,0,10\n"
        "2,2,5\n4,2,5\n4,4,5\n2,2,5\n"
        "0,0,10\n");
    REQUIRE(r.has_value());
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polygon);
    REQUIRE(o.has_z);
    REQUIRE(o.vertices.size() == 4);
    REQUIRE(o.vertices[2].z == 10.0);
    REQUIRE(o.inner_rings.size() == 1);
    REQUIRE(o.inner_rings[0].size() == 4);
    REQUIRE(o.inner_rings[0][1].z == 5.0);
}

// --- Islands / lakes --------------------------------------------------------------

TEST_CASE("BLN: 13-vertex complex polygon splits into outer ring + island",
          "[t027][bln][polygon][island]") {
    const auto r = parse_bln(kComplexPolygonText, "lakes.bln");
    REQUIRE(r.has_value());
    REQUIRE(r->objects.size() == 1);
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polygon);
    REQUIRE(o.flag == 0);
    REQUIRE(o.vertices.size() == 7);
    REQUIRE(o.vertices.front().x == 0.0);
    REQUIRE(o.vertices.front().y == 0.0);
    REQUIRE(o.vertices[4].x == 6.0);
    REQUIRE(o.vertices[4].y == 6.0);
    REQUIRE(o.vertices.back().x == 0.0);
    REQUIRE(o.vertices.back().y == 0.0);

    REQUIRE(o.inner_rings.size() == 1);
    const auto& island = o.inner_rings[0];
    REQUIRE(island.size() == 5);
    REQUIRE(island.front().x == 2.0);
    REQUIRE(island.front().y == 2.0);
    REQUIRE(island[1].x == 5.0);
    REQUIRE(island[1].y == 2.0);
    REQUIRE(island.back().x == 2.0);
    REQUIRE(island.back().y == 2.0);
}

TEST_CASE("BLN: polygon with two inner rings (multiple lakes)", "[t027][bln][polygon][island]") {
    const std::string text =
        "11,1\n"
        "0,0\n100,0\n100,100\n0,100\n0,0\n"
        "10,10\n20,10\n20,20\n10,10\n"
        "0,0\n"
        "60,60\n80,60\n80,80\n60,80\n60,60\n"
        "0,0\n";
    // Declared count must match: 5 + 4 + 1 + 5 + 1 = 16
    const std::string fixed = "16,1\n" + text.substr(text.find('\n') + 1);
    const auto r = parse_bln(fixed);
    REQUIRE(r.has_value());
    const BlnObject& o = r->objects[0];
    REQUIRE(o.type == BlnGeometryType::Polygon);
    REQUIRE(o.vertices.size() == 5);
    REQUIRE(o.inner_rings.size() == 2);
    REQUIRE(o.inner_rings[0].size() == 4);
    REQUIRE(o.inner_rings[0][2].x == 20.0);
    REQUIRE(o.inner_rings[1].size() == 5);
    REQUIRE(o.inner_rings[1][1].x == 80.0);
    REQUIRE(o.inner_rings[1][1].y == 60.0);
}

TEST_CASE("BLN: complex polygon round-trips through write_bln", "[t027][bln][polygon][roundtrip]") {
    const auto first = parse_bln(kComplexPolygonText);
    REQUIRE(first.has_value());

    const auto text = write_bln(*first);
    REQUIRE(text.has_value());
    // 7 outer + 5 island + 1 return to outer start = 13 rows.
    REQUIRE(text->rfind("13,0\n", 0) == 0);

    const auto second = parse_bln(*text);
    REQUIRE(second.has_value());
    REQUIRE(second->objects.size() == 1);
    const BlnObject& a = first->objects[0];
    const BlnObject& b = second->objects[0];
    REQUIRE(b.type == a.type);
    REQUIRE(b.flag == a.flag);
    REQUIRE(b.vertices.size() == a.vertices.size());
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        REQUIRE(b.vertices[i].x == a.vertices[i].x);
        REQUIRE(b.vertices[i].y == a.vertices[i].y);
    }
    REQUIRE(b.inner_rings.size() == a.inner_rings.size());
    for (std::size_t i = 0; i < a.inner_rings.size(); ++i) {
        REQUIRE(b.inner_rings[i].size() == a.inner_rings[i].size());
        for (std::size_t j = 0; j < a.inner_rings[i].size(); ++j) {
            REQUIRE(b.inner_rings[i][j].x == a.inner_rings[i][j].x);
            REQUIRE(b.inner_rings[i][j].y == a.inner_rings[i][j].y);
        }
    }
}

// --- Canonical writer + full model round-trip ------------------------------------

TEST_CASE("BLN: writer emits canonical text", "[t027][bln][write]") {
    BlnFile file;
    BlnObject p = make_point(10.0, 20.0);
    p.flag = 1;
    p.name = "P1";
    file.objects.push_back(p);
    file.objects.push_back(make_polyline({Point3D{0.0, 0.0, 0.0}, Point3D{1.5, -2.25, 0.0}}));

    const auto text = write_bln(file);
    REQUIRE(text.has_value());
    REQUIRE(*text ==
            "1,1 \"P1\"\n"
            "10,20\n"
            "2,0\n"
            "0,0\n"
            "1.5,-2.25\n");
}

TEST_CASE("BLN: 3D breakline writes Z column and round-trips", "[t027][bln][write][z]") {
    BlnFile file;
    file.objects.push_back(make_polyline(
        {Point3D{0.0, 0.0, 100.0}, Point3D{10.0, 5.0, 150.5}, Point3D{0.0, 20.0, 200.25}},
        true));
    file.objects[0].name = "BL";

    const auto text = write_bln(file);
    REQUIRE(text.has_value());
    REQUIRE(*text ==
            "3,0 \"BL\"\n"
            "0,0,100\n"
            "10,5,150.5\n"
            "0,20,200.25\n");

    const auto back = parse_bln(*text);
    REQUIRE(back.has_value());
    const BlnObject& o = back->objects[0];
    REQUIRE(o.has_z);
    REQUIRE(o.type == BlnGeometryType::Polyline);
    REQUIRE(o.name == "BL");
    REQUIRE(o.vertices.size() == 3);
    REQUIRE(o.vertices[1].z == 150.5);
    REQUIRE(o.vertices[2].z == 200.25);
}

TEST_CASE("BLN: mixed model round-trips exactly", "[t027][bln][roundtrip]") {
    BlnFile file;

    BlnObject pt = make_point(1.25, -0.5);
    pt.flag = 0;
    file.objects.push_back(pt);

    BlnObject line = make_polyline(
        {Point3D{0.0, 0.0, 0.0}, Point3D{3.0, 4.0, 0.0}, Point3D{6.0, 4.0, 0.0}});
    line.name = "Fault \"A\"";
    file.objects.push_back(line);

    BlnObject poly = make_polygon(
        {Point3D{0.0, 0.0, 0.0}, Point3D{10.0, 0.0, 0.0}, Point3D{10.0, 10.0, 0.0},
         Point3D{5.0, 5.0, 0.0}, Point3D{0.0, 10.0, 0.0}, Point3D{0.0, 0.0, 0.0}},
        1);
    poly.inner_rings.push_back(
        {Point3D{2.0, 2.0, 0.0}, Point3D{4.0, 2.0, 0.0}, Point3D{4.0, 4.0, 0.0},
         Point3D{2.0, 2.0, 0.0}});
    poly.inner_rings.push_back(
        {Point3D{6.0, 6.0, 0.0}, Point3D{8.0, 6.0, 0.0}, Point3D{8.0, 8.0, 0.0},
         Point3D{6.0, 6.0, 0.0}});
    file.objects.push_back(poly);

    const auto text = write_bln(file);
    REQUIRE(text.has_value());
    REQUIRE(text->find("Fault \"\"A\"\"") != std::string::npos);

    const auto back = parse_bln(*text);
    REQUIRE(back.has_value());
    REQUIRE(back->objects.size() == 3);

    const BlnObject& b0 = back->objects[0];
    REQUIRE(b0.type == BlnGeometryType::Point);
    REQUIRE(b0.flag == 0);
    REQUIRE(b0.vertices.size() == 1);
    REQUIRE(b0.vertices[0].x == 1.25);
    REQUIRE(b0.vertices[0].y == -0.5);

    const BlnObject& b1 = back->objects[1];
    REQUIRE(b1.type == BlnGeometryType::Polyline);
    REQUIRE(b1.flag == 0);
    REQUIRE(b1.name == "Fault \"A\"");
    REQUIRE(b1.vertices.size() == 3);
    REQUIRE(b1.vertices[2].x == 6.0);

    const BlnObject& b2 = back->objects[2];
    REQUIRE(b2.type == BlnGeometryType::Polygon);
    REQUIRE(b2.flag == 1);
    REQUIRE(b2.vertices.size() == 6);
    REQUIRE(b2.inner_rings.size() == 2);
    REQUIRE(b2.inner_rings[0].size() == 4);
    REQUIRE(b2.inner_rings[1].size() == 4);
    REQUIRE(b2.inner_rings[1][1].x == 8.0);
}

// --- Reader tolerances -----------------------------------------------------------

TEST_CASE("BLN: tolerates UTF-8 BOM, CRLF, blank lines and leader blanks",
          "[t027][bln][tolerance]") {
    const std::string text =
        "\xEF\xBB\xBF" "2,0\r\n"
        "\r\n"
        "  0,0\r\n"
        "  1,1\r\n"
        "\r\n"
        "\r\n"
        "1,1\r\n"
        "  9,8\r\n";
    const auto r = parse_bln(text, "bom.bln");
    REQUIRE(r.has_value());
    REQUIRE(r->objects.size() == 2);
    REQUIRE(r->objects[0].type == BlnGeometryType::Polyline);
    REQUIRE(r->objects[0].vertices.size() == 2);
    REQUIRE(r->objects[1].type == BlnGeometryType::Point);
    REQUIRE(r->objects[1].vertices[0].x == 9.0);
}

TEST_CASE("BLN: tolerates header and coordinate separator variants",
          "[t027][bln][tolerance]") {
    SECTION("space separated header count and flag") {
        const auto r = parse_bln("2 0\n0,0\n1 1\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].flag == 0);
        REQUIRE(r->objects[0].flag_present);
        REQUIRE(r->objects[0].vertices.size() == 2);
    }
    SECTION("trailing comma after count") {
        const auto r = parse_bln("1,\n5,6\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].type == BlnGeometryType::Point);
        REQUIRE_FALSE(r->objects[0].flag_present);
        REQUIRE(r->objects[0].flag == 1);
    }
    SECTION("count followed directly by name") {
        const auto r = parse_bln("1, \"OnlyName\"\n5,6\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].name == "OnlyName");
        REQUIRE_FALSE(r->objects[0].flag_present);
    }
    SECTION("mixed comma and whitespace inside coordinates") {
        const auto r = parse_bln("2,0\n1 , 2\n3\t4\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].vertices[0].x == 1.0);
        REQUIRE(r->objects[0].vertices[0].y == 2.0);
        REQUIRE(r->objects[0].vertices[1].x == 3.0);
        REQUIRE(r->objects[0].vertices[1].y == 4.0);
    }
    SECTION("leading plus signs and exponent notation") {
        const auto r = parse_bln("2,0\n+1.5,-2e1\n3.25E+02,+0.5\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].vertices[0].x == 1.5);
        REQUIRE(r->objects[0].vertices[0].y == -20.0);
        REQUIRE(r->objects[0].vertices[1].x == 325.0);
        REQUIRE(r->objects[0].vertices[1].y == 0.5);
    }
    SECTION("doubled quotes inside a name") {
        const auto r = parse_bln("1,1 \"A \"\"quoted\"\" name\"\n0,0\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].name == "A \"quoted\" name");
    }
}

TEST_CASE("BLN: empty or whitespace-only text yields an empty Blanking file",
          "[t027][bln][edge]") {
    const auto a = parse_bln("");
    REQUIRE(a.has_value());
    REQUIRE(a->objects.empty());
    REQUIRE(classify_bln(*a) == BlnKind::Blanking);

    const auto b = parse_bln("\r\n  \n\t\n");
    REQUIRE(b.has_value());
    REQUIRE(b->objects.empty());
    REQUIRE(classify_bln(*b) == BlnKind::Blanking);
}

// --- Malformed inputs ------------------------------------------------------------

TEST_CASE("BLN: malformed headers are rejected with ParseError", "[t027][bln][malformed]") {
    SECTION("non-numeric vertex count") {
        const auto r = parse_bln("abc,1\n0,0\n", "bad.bln");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
        REQUIRE(r.error().detail.find("bad.bln:1") != std::string::npos);
    }
    SECTION("zero vertex count") {
        const auto r = parse_bln("0,1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("negative vertex count") {
        const auto r = parse_bln("-3,1\n0,0\n0,0\n0,0\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("fractional vertex count") {
        const auto r = parse_bln("2.5,1\n0,0\n1,1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("flag out of range") {
        const auto r = parse_bln("2,2\n0,0\n1,1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("negative flag") {
        const auto r = parse_bln("2,-1\n0,0\n1,1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("non-numeric flag") {
        const auto r = parse_bln("2,yes\n0,0\n1,1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    // GW-ADAPT: Surfer's unquoted BLN names are accepted (Gridding Studio 781b099).
    SECTION("unquoted text after flag is the object name (Surfer)") {
        const auto r = parse_bln("2,1 extra\n0,0\n1,1\n");
        REQUIRE(r.has_value());
        REQUIRE(r->objects[0].name == "extra");
    }
    SECTION("unterminated quoted name") {
        const auto r = parse_bln("1,1 \"open\n0,0\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("text after closing quote") {
        const auto r = parse_bln("1,1 \"name\" junk\n0,0\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
}

TEST_CASE("BLN: malformed vertex blocks are rejected with ParseError",
          "[t027][bln][malformed]") {
    SECTION("truncated vertex list") {
        const auto r = parse_bln("4,0\n0,0\n1,0\n", "short.bln");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
        REQUIRE(r.error().detail.find("short.bln:1") != std::string::npos);
    }
    SECTION("missing Y coordinate") {
        const auto r = parse_bln("2,0\n0,0\n1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("non-numeric X coordinate") {
        const auto r = parse_bln("1,0\nfoo,1\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("non-numeric Z coordinate") {
        const auto r = parse_bln("2,0\n0,0,1\n1,1,nope\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("NaN and Inf coordinates") {
        REQUIRE_FALSE(parse_bln("1,0\nnan,1\n").has_value());
        REQUIRE_FALSE(parse_bln("1,0\ninf,1\n").has_value());
        REQUIRE_FALSE(parse_bln("1,0\n0,1e400\n").has_value());
    }
    SECTION("too many columns") {
        const auto r = parse_bln("1,0\n1,2,3,4\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("mixed 2D and 3D vertices in one object") {
        const auto r = parse_bln("3,0\n0,0\n1,1,5\n2,2\n");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
    }
    SECTION("second object malformed after a valid first object") {
        const auto r = parse_bln("1,0\n0,0\n2,0\n0,0\nbad,row\n", "two.bln");
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::ParseError);
        REQUIRE(r.error().detail.find("two.bln:5") != std::string::npos);
    }
}

TEST_CASE("BLN: write_bln rejects structurally inconsistent objects",
          "[t027][bln][write][malformed]") {
    SECTION("invalid flag") {
        BlnFile f;
        BlnObject p = make_point(0.0, 0.0);
        p.flag = 2;
        f.objects.push_back(p);
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("point with two vertices") {
        BlnFile f;
        BlnObject p = make_point(0.0, 0.0);
        p.vertices.push_back(Point3D{1.0, 1.0, 0.0});
        f.objects.push_back(p);
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("polygon ring not closed") {
        BlnFile f;
        f.objects.push_back(make_polygon(
            {Point3D{0.0, 0.0, 0.0}, Point3D{1.0, 0.0, 0.0}, Point3D{1.0, 1.0, 0.0}}, 1));
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("polygon with single vertex") {
        BlnFile f;
        BlnObject p;
        p.type = BlnGeometryType::Polygon;
        p.flag = 1;
        p.vertices = {Point3D{0.0, 0.0, 0.0}};
        f.objects.push_back(p);
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("polygon with degenerate inner ring") {
        BlnFile f;
        BlnObject p = make_polygon(
            {Point3D{0.0, 0.0, 0.0}, Point3D{4.0, 0.0, 0.0}, Point3D{4.0, 4.0, 0.0},
             Point3D{0.0, 0.0, 0.0}},
            1);
        p.inner_rings.push_back({Point3D{1.0, 1.0, 0.0}});
        f.objects.push_back(p);
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("polyline with one vertex") {
        BlnFile f;
        f.objects.push_back(make_polyline({Point3D{0.0, 0.0, 0.0}}));
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("polyline whose end equals its start") {
        BlnFile f;
        f.objects.push_back(make_polyline(
            {Point3D{0.0, 0.0, 0.0}, Point3D{1.0, 0.0, 0.0}, Point3D{0.0, 0.0, 0.0}}));
        const auto r = write_bln(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
}

// --- Classification helpers ------------------------------------------------------

TEST_CASE("BLN: classify_bln roles", "[t027][bln][classify]") {
    SECTION("any polygon -> Blanking") {
        BlnFile f;
        f.objects.push_back(make_polyline({Point3D{0, 0, 0}, Point3D{1, 1, 0}}));
        f.objects.push_back(make_polygon(
            {Point3D{0, 0, 0}, Point3D{1, 0, 0}, Point3D{0, 0, 0}}, 1));
        REQUIRE(classify_bln(f) == BlnKind::Blanking);
    }
    SECTION("any Z -> Breakline wins over polygon") {
        BlnFile f;
        f.objects.push_back(make_polygon(
            {Point3D{0, 0, 0}, Point3D{1, 0, 0}, Point3D{0, 0, 0}}, 1));
        f.objects.push_back(make_polyline({Point3D{0, 0, 0}, Point3D{1, 1, 3}}, true));
        REQUIRE(classify_bln(f) == BlnKind::Breakline);
    }
    SECTION("points/polylines only -> Fault") {
        BlnFile f;
        f.objects.push_back(make_point(0, 0));
        f.objects.push_back(make_polyline({Point3D{0, 0, 0}, Point3D{1, 1, 0}}));
        REQUIRE(classify_bln(f) == BlnKind::Fault);
    }
}

// --- File I/O --------------------------------------------------------------------

TEST_CASE("BLN: save_bln / load_bln round-trip on disk", "[t027][bln][io]") {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "gs_t027_roundtrip.bln";
    std::error_code ec;
    std::filesystem::remove(path, ec);

    BlnFile file;
    BlnObject poly = make_polygon(
        {Point3D{0, 0, 0}, Point3D{10, 0, 0}, Point3D{10, 10, 0}, Point3D{0, 10, 0},
         Point3D{0, 0, 0}},
        1);
    poly.name = "Region \"N\"";
    poly.inner_rings.push_back(
        {Point3D{2, 2, 0}, Point3D{4, 2, 0}, Point3D{4, 4, 0}, Point3D{2, 2, 0}});
    file.objects.push_back(poly);
    file.objects.push_back(
        make_polyline({Point3D{0, 0, 100}, Point3D{5, 5, 120}}, true));

    const auto saved = save_bln(file, path);
    REQUIRE(saved.has_value());

    const auto loaded = load_bln(path);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->objects.size() == 2);
    REQUIRE(loaded->objects[0].type == BlnGeometryType::Polygon);
    REQUIRE(loaded->objects[0].name == "Region \"N\"");
    REQUIRE(loaded->objects[0].inner_rings.size() == 1);
    REQUIRE(loaded->objects[1].has_z);
    REQUIRE(loaded->objects[1].vertices[1].z == 120.0);

    std::filesystem::remove(path, ec);
}

TEST_CASE("BLN: load_bln reports FileNotFound for missing paths", "[t027][bln][io]") {
    const std::filesystem::path missing =
        std::filesystem::temp_directory_path() / "gs_t027_does_not_exist_12345.bln";
    std::error_code ec;
    std::filesystem::remove(missing, ec);

    const auto loaded = load_bln(missing);
    REQUIRE_FALSE(loaded.has_value());
    REQUIRE(loaded.error().code == ErrorCode::FileNotFound);

    BlnFile empty;
    const std::filesystem::path bad_dir =
        std::filesystem::temp_directory_path() / "gs_t027_no_such_dir_12345" / "out.bln";
    const auto saved = save_bln(empty, bad_dir);
    REQUIRE_FALSE(saved.has_value());
    REQUIRE(saved.error().code == ErrorCode::FileNotFound);
}

// --- to_fault_traces -------------------------------------------------------------

TEST_CASE("BLN: to_fault_traces converts polylines and single-ring polygons",
          "[t027][bln][fault]") {
    BlnFile f;
    f.objects.push_back(make_polyline(
        {Point3D{0, 0, 0}, Point3D{5, 0, 0}, Point3D{5, 5, 0}}));
    f.objects.push_back(make_polygon(
        {Point3D{1, 1, 0}, Point3D{2, 1, 0}, Point3D{2, 2, 0}, Point3D{1, 1, 0}}, 0));

    const auto traces = to_fault_traces(f);
    REQUIRE(traces.has_value());
    REQUIRE(traces->size() == 2);
    REQUIRE_FALSE((*traces)[0].closed);
    REQUIRE((*traces)[0].vertices.size() == 3);
    REQUIRE((*traces)[0].vertices[1].x == 5.0);
    REQUIRE((*traces)[0].vertices[1].y == 0.0);
    REQUIRE((*traces)[1].closed);
    REQUIRE((*traces)[1].vertices.size() == 4);
    REQUIRE((*traces)[1].vertices[2].y == 2.0);
}

TEST_CASE("BLN: to_fault_traces rejects points and multi-ring polygons",
          "[t027][bln][fault][malformed]") {
    SECTION("point object") {
        BlnFile f;
        f.objects.push_back(make_point(0, 0));
        const auto r = to_fault_traces(f);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
    SECTION("multi-ring polygon") {
        const auto parsed = parse_bln(kComplexPolygonText);
        REQUIRE(parsed.has_value());
        const auto r = to_fault_traces(*parsed);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == ErrorCode::InvalidArgument);
    }
}
