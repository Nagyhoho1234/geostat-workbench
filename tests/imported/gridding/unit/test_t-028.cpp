// =============================================================================
//  tests/unit/test_t-028.cpp — GDAL/OGR & Native Vector/CAD Codecs Tests
//  (Task T-028, Spec Ch. 8, 26, 32: 2D/3D SHP + DBF attrs, 64-bit DXF
//   POLYLINE/LWPOLYLINE, GeoJSON, KML/KMZ, BNA, GSB, SEG-P1, PLY, VTK,
//   Export Contours 64-bit DXF & 3D SHP)
// =============================================================================

#include "../../libs/gs_io/src/vector_codecs.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <vector>
#include <string>

using Catch::Approx;
using namespace gs::io;

namespace {

std::filesystem::path make_temp_dir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path p = std::filesystem::temp_directory_path() / ("gs_t028_" + std::to_string(stamp));
    std::filesystem::create_directories(p);
    return p;
}

}  // namespace

TEST_CASE("T-028 3D Shapefile (.shp/.dbf/.prj) & GeoJSON round-trip with attributes", "[t028][io][vector]") {
    const auto dir = make_temp_dir();
    const auto crs_utm13 = gs::crs::sidecar_from_epsg(32613).value();

    VectorDataset ds;
    ds.name = "faults";
    ds.crs = crs_utm13;

    VectorFeature f1;
    f1.kind = VectorGeomKind::Polyline;
    f1.has_z = true;
    f1.vertices = {{500100.125, 4400200.5, 1525.75}, {500400.25, 4400500.75, 1610.5}};
    f1.set_attr("NAME", std::string("Fault_North"));
    f1.set_attr("ZLEVEL", 1525.75);
    f1.set_attr("CODE", int64_t{42});
    ds.features.push_back(f1);

    // 1. 3D ESRI Shapefile + .dbf + .prj
    const auto shp = dir / "faults.shp";
    REQUIRE(write_vector_file(shp, ds).has_value());
    REQUIRE(std::filesystem::exists(dir / "faults.dbf"));
    REQUIRE(std::filesystem::exists(dir / "faults.prj"));
    auto from_shp = read_vector_file(shp);
    REQUIRE(from_shp.has_value());
    REQUIRE(from_shp->features.size() == 1);
    REQUIRE(from_shp->features[0].has_z);
    REQUIRE(from_shp->features[0].vertices[0].x == Approx(500100.125).margin(1e-9));
    REQUIRE(from_shp->features[0].vertices[1].z == Approx(1610.5).margin(1e-9));
    REQUIRE(from_shp->features[0].attr_string("NAME").value() == "Fault_North");
    REQUIRE(from_shp->features[0].attr_double("ZLEVEL").value() == Approx(1525.75));
    REQUIRE(from_shp->features[0].attr_double("CODE").value() == Approx(42.0));
    REQUIRE(from_shp->crs.has_value());
    REQUIRE(from_shp->crs->epsg == 32613);

    // 2. GeoJSON round-trip
    const auto gj = dir / "faults.geojson";
    REQUIRE(write_vector_file(gj, ds).has_value());
    auto from_gj = read_vector_file(gj);
    REQUIRE(from_gj.has_value());
    REQUIRE(from_gj->features.size() == 1);
    REQUIRE(from_gj->features[0].vertices[1].z == Approx(1610.5).margin(1e-9));

    std::filesystem::remove_all(dir);
}

TEST_CASE("T-028 Export Contours: 64-bit DXF (LWPOLYLINE & 3D POLYLINE) and 3D SHP", "[t028][io][contours]") {
    const auto dir = make_temp_dir();
    const auto crs_utm13 = gs::crs::sidecar_from_epsg(32613).value();

    std::vector<ContourLine> contours = {
        {1234.567890123, true, false, {{500000.123456789, 4400000.987654321}, {500100.5, 4400100.25}}},
        {1250.0, false, true, {{500200.0, 4400200.0}, {500300.0, 4400200.0}, {500250.0, 4400300.0}}},
    };

    // 1. 64-bit DXF LWPOLYLINE (group 38 Z)
    const auto dxf_lw = dir / "contours_lw.dxf";
    REQUIRE(export_contours_dxf_64bit(dxf_lw, contours, false, crs_utm13).has_value());
    auto back_lw = read_vector_file(dxf_lw);
    REQUIRE(back_lw.has_value());
    REQUIRE(back_lw->features.size() == 2);
    REQUIRE(back_lw->features[0].vertices[0].x == Approx(500000.123456789).margin(1e-9));
    REQUIRE(back_lw->features[0].vertices[0].y == Approx(4400000.987654321).margin(1e-9));
    REQUIRE(back_lw->features[0].vertices[0].z == Approx(1234.567890123).margin(1e-9));
    REQUIRE(back_lw->features[1].kind == VectorGeomKind::Polygon);

    // 2. 64-bit DXF 3D POLYLINE/VERTEX
    const auto dxf_3d = dir / "contours_3d.dxf";
    REQUIRE(export_contours_dxf_64bit(dxf_3d, contours, true, crs_utm13).has_value());
    auto back_3d = read_vector_file(dxf_3d);
    REQUIRE(back_3d.has_value());
    REQUIRE(back_3d->features.size() == 2);
    REQUIRE(back_3d->features[0].has_z);
    REQUIRE(back_3d->features[0].vertices[0].z == Approx(1234.567890123).margin(1e-9));

    // 3. 3D Shapefile contours with ZLEVEL & MAJOR DBF fields
    const auto shp_3d = dir / "contours_3d.shp";
    REQUIRE(export_contours_shp_3d(shp_3d, contours, crs_utm13).has_value());
    auto back_shp = read_vector_file(shp_3d);
    REQUIRE(back_shp.has_value());
    REQUIRE(back_shp->features.size() == 2);
    REQUIRE(back_shp->features[0].has_z);
    REQUIRE(back_shp->features[0].vertices[0].z == Approx(1234.567890123).margin(1e-9));
    REQUIRE(back_shp->features[0].attr_double("ZLEVEL").value() == Approx(1234.567890123).margin(1e-6));
    REQUIRE(back_shp->features[0].attr_double("MAJOR").value() == Approx(1.0));
    REQUIRE(back_shp->features[1].attr_double("MAJOR").value() == Approx(0.0));

    std::filesystem::remove_all(dir);
}

TEST_CASE("T-028 Native CAD/GIS/3D codecs: KML, KMZ, BNA, GSB, SEG-P1, PLY, VTK, MapInfo MIF", "[t028][io][formats]") {
    const auto dir = make_temp_dir();

    VectorDataset ds;
    ds.name = "survey";
    VectorFeature poly;
    poly.id = "Zone1";
    poly.layer = "BOUNDARY";
    poly.kind = VectorGeomKind::Polygon;
    poly.has_z = true;
    poly.vertices = {{0.0, 0.0, 10.0}, {10.0, 0.0, 20.0}, {10.0, 10.0, 30.0}, {0.0, 10.0, 40.0}};
    ds.features.push_back(poly);

    for (const char* fname : {"out.kml", "out.kmz", "out.bna", "out.gsb", "out.ply", "out.vtk", "out.mif"}) {
        const auto p = dir / fname;
        REQUIRE(write_vector_file(p, ds).has_value());
        auto back = read_vector_file(p);
        REQUIRE(back.has_value());
        REQUIRE(back->features.size() == 1);
        REQUIRE(back->features[0].vertices.size() == 4);
        REQUIRE(back->features[0].vertices[2].x == Approx(10.0).margin(1e-6));
        REQUIRE(back->features[0].vertices[2].y == Approx(10.0).margin(1e-6));
    }

    // SEG-P1 point seismic navigation round-trip
    VectorDataset sp_ds;
    VectorFeature pt;
    pt.layer = "LINE_A";
    pt.kind = VectorGeomKind::Point;
    pt.has_z = true;
    pt.vertices = {{501234.5, 4405678.25, 112.5}};
    sp_ds.features.push_back(pt);
    const auto sp1 = dir / "seismic.sp1";
    REQUIRE(write_vector_file(sp1, sp_ds).has_value());
    auto from_sp1 = read_vector_file(sp1);
    REQUIRE(from_sp1.has_value());
    REQUIRE(from_sp1->features.size() == 1);
    REQUIRE(from_sp1->features[0].vertices[0].x == Approx(501234.5).margin(1e-3));
    REQUIRE(from_sp1->features[0].vertices[0].z == Approx(112.5).margin(1e-3));

    REQUIRE(supported_vector_formats().size() == 17);
    std::filesystem::remove_all(dir);
}
