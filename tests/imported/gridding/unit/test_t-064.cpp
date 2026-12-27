// =============================================================================
//  tests/unit/test_t-064.cpp — Planar Measure & Geometry Attributes Engine
//  Tests (Task T-064, Spec Ch. 25 & Ch. 26: all 14 linear / 16 area units,
//   spherical CRS blocking, non-overwriting Geometry Attributes)
// =============================================================================

#include "../../libs/gs_geom/src/measure.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

using Catch::Approx;
using namespace gs::geom;
using gs::core::ErrorCode;
using gs::core::Point2D;

TEST_CASE("T-064 All 14 linear & 16 area unit conversions match exact definitions", "[t064][geom][units]") {
    // Verify all 14 linear units round-trip via Meters and name parsing
    const LinearUnit all_lin[kLinearUnitCount] = {
        LinearUnit::Millimeters, LinearUnit::Centimeters, LinearUnit::Meters,
        LinearUnit::Kilometers, LinearUnit::Inches, LinearUnit::Feet,
        LinearUnit::SurveyFeet, LinearUnit::Yards, LinearUnit::Miles,
        LinearUnit::NauticalMiles, LinearUnit::Chains, LinearUnit::Rods,
        LinearUnit::Links, LinearUnit::Fathoms,
    };
    for (LinearUnit u : all_lin) {
        const auto parsed = parse_linear_unit(linear_unit_name(u));
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == u);
        const double m = convert_linear(1.0, u, LinearUnit::Meters).value();
        REQUIRE(m == Approx(meters_per_linear_unit(u)).margin(1e-15));
        const double back = convert_linear(m, LinearUnit::Meters, u).value();
        REQUIRE(back == Approx(1.0).margin(1e-12));
    }

    // Key exact surveying identities
    REQUIRE(convert_linear(1.0, LinearUnit::Miles, LinearUnit::Feet).value() == Approx(5280.0).margin(1e-12));
    REQUIRE(convert_linear(1.0, LinearUnit::Miles, LinearUnit::Chains).value() == Approx(80.0).margin(1e-12));
    REQUIRE(convert_linear(1.0, LinearUnit::Chains, LinearUnit::Rods).value() == Approx(4.0).margin(1e-12));
    REQUIRE(convert_linear(1.0, LinearUnit::Chains, LinearUnit::Links).value() == Approx(100.0).margin(1e-12));
    REQUIRE(convert_linear(1.0, LinearUnit::Fathoms, LinearUnit::Feet).value() == Approx(6.0).margin(1e-12));
    REQUIRE(convert_linear(1.0, LinearUnit::NauticalMiles, LinearUnit::Meters).value() == Approx(1852.0).margin(1e-12));
    REQUIRE(convert_linear(3937.0, LinearUnit::SurveyFeet, LinearUnit::Meters).value() == Approx(1200.0).margin(1e-12));

    // Verify all 16 area units round-trip via SquareMeters and name parsing
    const AreaUnit all_area[kAreaUnitCount] = {
        AreaUnit::SquareMillimeters, AreaUnit::SquareCentimeters, AreaUnit::SquareMeters,
        AreaUnit::SquareKilometers, AreaUnit::SquareInches, AreaUnit::SquareFeet,
        AreaUnit::SquareSurveyFeet, AreaUnit::SquareYards, AreaUnit::SquareMiles,
        AreaUnit::SquareNauticalMiles, AreaUnit::SquareChains, AreaUnit::SquareRods,
        AreaUnit::SquareLinks, AreaUnit::SquareFathoms, AreaUnit::Hectares, AreaUnit::Acres,
    };
    for (AreaUnit u : all_area) {
        const auto parsed = parse_area_unit(area_unit_name(u));
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == u);
        const double m2 = convert_area(1.0, u, AreaUnit::SquareMeters).value();
        REQUIRE(m2 == Approx(sq_meters_per_area_unit(u)).margin(1e-15));
        const double back = convert_area(m2, AreaUnit::SquareMeters, u).value();
        REQUIRE(back == Approx(1.0).margin(1e-12));
    }

    // Key exact area identities
    REQUIRE(convert_area(1.0, AreaUnit::SquareKilometers, AreaUnit::Hectares).value() == Approx(100.0).margin(1e-12));
    REQUIRE(convert_area(1.0, AreaUnit::SquareMiles, AreaUnit::Acres).value() == Approx(640.0).margin(1e-10));
    REQUIRE(convert_area(1.0, AreaUnit::Acres, AreaUnit::SquareChains).value() == Approx(10.0).margin(1e-10));
    REQUIRE(convert_area(1.0, AreaUnit::Acres, AreaUnit::SquareFeet).value() == Approx(43560.0).margin(1e-9));
}

TEST_CASE("T-064 Planar Measure tool & spherical CRS guard (Ch. 25/26)", "[t064][geom][measure]") {
    // 100 m x 100 m square = 10,000 m^2 = 1.0 Hectare, perimeter = 400 m
    auto sq = make_rectangle(Point2D{0.0, 0.0}, Point2D{100.0, 100.0}).value();
    auto hole = make_rectangle(Point2D{25.0, 25.0}, Point2D{75.0, 75.0}).value();  // 50x50 = 2500 m^2

    MeasureCrsContext proj_ctx{MeasureSpace::Map, false, 1.0};
    auto m_solid = measure_polygon(sq, {}, proj_ctx, LinearUnit::Meters, AreaUnit::Hectares);
    REQUIRE(m_solid.has_value());
    REQUIRE(m_solid->enclosed_area == Approx(1.0).margin(1e-12));
    REQUIRE(m_solid->total_perimeter == Approx(400.0).margin(1e-12));
    REQUIRE(m_solid->centroid.x == Approx(50.0).margin(1e-12));
    REQUIRE(m_solid->centroid.y == Approx(50.0).margin(1e-12));

    // Polygon with hole: area = 0.75 ha, perimeter = 400 + 200 = 600 m, rings = 2
    std::vector<PolygonFeature> holes{hole};
    auto m_holed = measure_polygon(sq, holes, proj_ctx, LinearUnit::Meters, AreaUnit::Hectares);
    REQUIRE(m_holed.has_value());
    REQUIRE(m_holed->enclosed_area == Approx(0.75).margin(1e-12));
    REQUIRE(m_holed->total_perimeter == Approx(600.0).margin(1e-12));
    REQUIRE(m_holed->ring_count == 2);
    REQUIRE(m_holed->vertex_count == 8);

    // Polyline: 3-4-5 right triangle leg sum = 7, plus 5 = 12 km? Use 3000m East + 4000m North -> 7 km
    auto pl = make_polyline(std::vector<Point2D>{{0, 0}, {3000, 0}, {3000, 4000}}).value();
    auto pm = measure_polyline(pl, proj_ctx, LinearUnit::Kilometers);
    REQUIRE(pm.has_value());
    REQUIRE(pm->total_length == Approx(7.0).margin(1e-12));
    REQUIRE(pm->last_segment_length == Approx(4.0).margin(1e-12));
    REQUIRE(pm->last_segment_azimuth_deg == Approx(0.0).margin(1e-12));  // Due North

    // SPHERICAL CRS MUST BLOCK length/area/perimeter measurements!
    MeasureCrsContext sph_ctx{MeasureSpace::Map, true, 1.0};
    REQUIRE_FALSE(allows_planar_measurement(sph_ctx));
    auto bad_poly = measure_polygon(sq, {}, sph_ctx);
    REQUIRE_FALSE(bad_poly.has_value());
    REQUIRE(bad_poly.error().code == ErrorCode::CrsMismatch);
    auto bad_line = measure_polyline(pl, sph_ctx);
    REQUIRE_FALSE(bad_line.has_value());
    REQUIRE(bad_line.error().code == ErrorCode::CrsMismatch);

    // Page space is ALWAYS allowed even if is_spherical flag is set on layer/map
    MeasureCrsContext page_ctx{MeasureSpace::Page, true, 0.0254};  // page inches
    REQUIRE(allows_planar_measurement(page_ctx));
    REQUIRE(measure_polygon(sq, {}, page_ctx, LinearUnit::Inches, AreaUnit::SquareInches).has_value());
}

TEST_CASE("T-064 Geometry Attributes: spherical rules & non-overwriting indexed naming", "[t064][geom][attrs]") {
    auto sq = make_rectangle(Point2D{10.0, 20.0}, Point2D{110.0, 120.0}).value();

    // 1. On spherical CRS, Area/Perimeter blocked, but Position X/Y, Rings, Vertices SUCCEED!
    GeometryAttributeOptions sph_all;
    sph_all.crs = MeasureCrsContext{MeasureSpace::Map, true, 1.0};
    sph_all.flags = GeometryAttributeFlags::all();
    auto blocked = add_geometry_attributes(sq, sph_all);
    REQUIRE_FALSE(blocked.has_value());
    REQUIRE(blocked.error().code == ErrorCode::CrsMismatch);

    GeometryAttributeOptions sph_safe;
    sph_safe.crs = MeasureCrsContext{MeasureSpace::Map, true, 1.0};
    sph_safe.flags.position_x = true;
    sph_safe.flags.position_y = true;
    sph_safe.flags.rings = true;
    sph_safe.flags.vertices = true;
    auto ok_sph = add_geometry_attributes(sq, sph_safe);
    REQUIRE(ok_sph.has_value());
    REQUIRE(sq.attributes.numeric("Position X").value() == Approx(60.0));
    REQUIRE(sq.attributes.numeric("Position Y").value() == Approx(70.0));
    REQUIRE(sq.attributes.numeric("Rings").value() == Approx(1.0));
    REQUIRE(sq.attributes.numeric("Vertices").value() == Approx(4.0));

    // 2. Projected CRS adds Area & Perimeter and never overwrites existing attributes (appends " 1")
    GeometryAttributeOptions proj_opts;
    proj_opts.crs = MeasureCrsContext{MeasureSpace::Local, false, 1.0};
    proj_opts.length_unit = LinearUnit::Meters;
    proj_opts.area_unit = AreaUnit::Hectares;
    proj_opts.flags.area = true;
    proj_opts.flags.perimeter = true;
    proj_opts.flags.position_x = true;  // already exists -> "Position X 1"

    auto added = add_geometry_attributes(sq, proj_opts);
    REQUIRE(added.has_value());
    REQUIRE(sq.attributes.numeric("Area (Hectares)").value() == Approx(1.0));
    REQUIRE(sq.attributes.numeric("Perimeter (Meters)").value() == Approx(400.0));
    REQUIRE(sq.attributes.contains("Position X 1"));
    REQUIRE(sq.attributes.numeric("Position X 1").value() == Approx(60.0));
}

TEST_CASE("F-31 Ellipsoidal geodesic distance & polygon area on WGS84", "[t064][f31][geodesic]") {
    // 1 degree of longitude at equator on WGS84 = pi/180 * 6378137 = 111319.490793 m
    auto eq = geodesic_inverse(0.0, 0.0, 1.0, 0.0);
    REQUIRE(eq.has_value());
    REQUIRE(eq->distance_m == Approx(111319.490793).margin(0.05));
    REQUIRE(eq->azimuth1_deg == Approx(90.0).margin(1e-6));

    // 1 degree of latitude from equator to 1 deg N on WGS84 ~= 110574.39 m, azimuth = 0 deg (North)
    auto mer = geodesic_inverse(0.0, 0.0, 0.0, 1.0);
    REQUIRE(mer.has_value());
    REQUIRE(mer->distance_m == Approx(110574.39).margin(0.1));
    REQUIRE(mer->azimuth1_deg == Approx(0.0).margin(1e-6));

    // Polyline measurement via explicit measure_geodesic_polyline and via MeasureCrsContext::geodesic=true
    auto pl = make_polyline(std::vector<Point2D>{{0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}}).value();
    MeasureCrsContext geo_ctx{MeasureSpace::Map, true, 1.0};
    geo_ctx.geodesic = true;
    auto pm = measure_polyline(pl, geo_ctx, LinearUnit::Kilometers);
    REQUIRE(pm.has_value());
    REQUIRE(pm->total_length == Approx((111319.4908 + 110574.39) / 1000.0).margin(0.01));

    // 1 deg x 1 deg WGS84 square at equator [0,1] x [0,1]: exact ellipsoidal area ~= 12308.78 km^2
    auto sq = make_rectangle(Point2D{0.0, 0.0}, Point2D{1.0, 1.0}).value();
    auto gm = measure_polygon(sq, {}, geo_ctx, LinearUnit::Kilometers, AreaUnit::SquareKilometers);
    REQUIRE(gm.has_value());
    REQUIRE(gm->enclosed_area == Approx(12308.78).margin(0.5));
    REQUIRE(gm->total_perimeter == Approx(443.77).margin(0.5));

    // add_geometry_attributes succeeds when geodesic=true on spherical CRS
    GeometryAttributeOptions gopts;
    gopts.crs = geo_ctx;
    gopts.length_unit = LinearUnit::Kilometers;
    gopts.area_unit = AreaUnit::SquareKilometers;
    gopts.flags.area = true;
    gopts.flags.perimeter = true;
    auto added = add_geometry_attributes(sq, gopts);
    REQUIRE(added.has_value());
    REQUIRE(sq.attributes.numeric("Area (Square kilometers)").value() == Approx(12308.78).margin(0.5));
}
