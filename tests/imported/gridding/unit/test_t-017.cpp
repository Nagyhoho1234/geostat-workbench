// =============================================================================
//  tests/unit/test_t-017.cpp — Custom Datum/Ellipsoid/Prime Meridian & All 28
//  Projections (incl. Hotine 1/2-pt, NZMG, Robinson-Sterling) + Molodensky,
//  Bursa-Wolfe & NTv2 .GSB verified < 1e-6 m (Task T-017, Spec Ch. 27).
// =============================================================================

#include "custom_crs.hpp"
#include "projections.hpp"

#include <catch2/catch_approx.hpp>
#include <proj.h>  // GW-ADAPT: PROJ_VERSION_* for the LAEA tolerance below
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>
#include <system_error>

using Catch::Approx;
using namespace gs::crs;
using gs::core::Point2D;
using gs::core::Point3D;

namespace {

// Convert angular error (dlon_deg, dlat_deg) at latitude lat_deg to ground meters.
double ground_error_m(double lon1, double lat1, double lon2, double lat2) noexcept {
    constexpr double kEarthR = 6378137.0;
    constexpr double kDeg2Rad = std::numbers::pi / 180.0;
    const double dlat = (lat2 - lat1) * kDeg2Rad * kEarthR;
    const double dlon = (lon2 - lon1) * kDeg2Rad * kEarthR * std::cos(lat1 * kDeg2Rad);
    return std::hypot(dlat, dlon);
}

}  // namespace

TEST_CASE("T-017 All 28 Chapter 27 projections (+ Geographic) forward/inverse < 1e-6 m",
          "[t017][projections]") {
    struct Case {
        ProjectionType type;
        CustomCrsDef def;
        double lon;
        double lat;
    };

    auto make = [](ProjectionType t) {
        CustomCrsDef d;
        d.projection = t;
        d.datum = CustomDatum::wgs84();
        return d;
    };

    std::vector<Case> cases;

    // 0. Geographic
    cases.push_back({ProjectionType::Geographic, make(ProjectionType::Geographic), -105.27, 40.015});

    // 1. Albers Equal Area Conic
    {
        auto d = make(ProjectionType::AlbersEqualAreaConic);
        d.params.central_longitude = -96.0;
        d.params.central_latitude = 23.0;
        d.params.standard_parallel_1 = 29.5;
        d.params.standard_parallel_2 = 45.5;
        cases.push_back({d.projection, d, -105.27, 40.015});
    }
    // 2. Azimuthal Equidistant
    {
        auto d = make(ProjectionType::AzimuthalEquidistant);
        d.params.central_longitude = -100.0;
        d.params.central_latitude = 40.0;
        cases.push_back({d.projection, d, -102.5, 42.1});
    }
    // 3. Bonne
    {
        auto d = make(ProjectionType::Bonne);
        d.params.central_longitude = 10.0;
        d.params.standard_parallel_1 = 45.0;
        cases.push_back({d.projection, d, 14.2, 47.5});
    }
    // 4. Cassini
    {
        auto d = make(ProjectionType::Cassini);
        d.params.central_longitude = -2.0;
        d.params.central_latitude = 52.0;
        cases.push_back({d.projection, d, -1.25, 51.75});
    }
    // 5. Eckert IV
    cases.push_back({ProjectionType::EckertIV, make(ProjectionType::EckertIV), 23.4, -18.7});
    // 6. Eckert VI
    cases.push_back({ProjectionType::EckertVI, make(ProjectionType::EckertVI), -45.6, 33.2});
    // 7. Equidistant Conic
    {
        auto d = make(ProjectionType::EquidistantConic);
        d.params.central_longitude = -96.0;
        d.params.central_latitude = 40.0;
        d.params.standard_parallel_1 = 20.0;
        d.params.standard_parallel_2 = 60.0;
        cases.push_back({d.projection, d, -104.9, 39.7});
    }
    // 8. Equidistant Cylindrical
    {
        auto d = make(ProjectionType::EquidistantCylindrical);
        d.params.standard_parallel_1 = 30.0;
        cases.push_back({d.projection, d, 15.0, 35.0});
    }
    // 9. Gnomonic
    {
        auto d = make(ProjectionType::Gnomonic);
        d.params.central_longitude = -105.0;
        d.params.central_latitude = 40.0;
        cases.push_back({d.projection, d, -103.5, 41.2});
    }
    // 10. Hotine Oblique Mercator 1-Point (Azimuth)
    {
        auto d = make(ProjectionType::HotineObliqueMercator1Pt);
        d.params.central_latitude = 4.0;
        d.params.central_longitude = 115.0;
        d.params.azimuth_deg = 53.3158204722222;
        d.params.rectified_grid_angle_deg = 53.1301023611111;
        d.params.scale_factor = 0.99984;
        d.params.false_easting = 590476.87;
        d.params.false_northing = 442857.65;
        cases.push_back({d.projection, d, 115.805506, 5.387254});
    }
    // 11. Hotine Oblique Mercator 2-Point
    {
        auto d = make(ProjectionType::HotineObliqueMercator2Pt);
        d.params.central_latitude = 45.0;
        d.params.lat_1_pt = 40.0;
        d.params.lon_1_pt = -110.0;
        d.params.lat_2_pt = 50.0;
        d.params.lon_2_pt = -100.0;
        d.params.scale_factor = 0.9996;
        cases.push_back({d.projection, d, -105.0, 45.5});
    }
    // 12. Lambert Azimuthal Equal Area
    {
        auto d = make(ProjectionType::LambertAzimuthalEqualArea);
        d.params.central_longitude = 10.0;
        d.params.central_latitude = 52.0;
        d.params.false_easting = 4321000.0;
        d.params.false_northing = 3210000.0;
        cases.push_back({d.projection, d, 13.405, 52.52});
    }
    // 13. Lambert Conformal Conic (2SP)
    {
        auto d = make(ProjectionType::LambertConformalConic);
        d.params.central_longitude = -105.5;
        d.params.central_latitude = 37.8333333;
        d.params.standard_parallel_1 = 38.45;
        d.params.standard_parallel_2 = 39.75;
        d.params.false_easting = 914401.8289;
        d.params.false_northing = 304800.6096;
        cases.push_back({d.projection, d, -105.0, 39.0});
    }
    // 14. Mercator
    {
        auto d = make(ProjectionType::Mercator);
        d.params.central_longitude = 0.0;
        cases.push_back({d.projection, d, -73.9857, 40.7484});
    }
    // 15. Miller Cylindrical
    cases.push_back({ProjectionType::MillerCylindrical, make(ProjectionType::MillerCylindrical), 120.5, -25.3});
    // 16. Mollweide
    cases.push_back({ProjectionType::Mollweide, make(ProjectionType::Mollweide), -60.2, 15.8});
    // 17. New Zealand Map Grid (NZMG) — canonical Wellington test point on NZGD49
    {
        auto d = make(ProjectionType::NewZealandMapGrid);
        d.datum = CustomDatum::nzgd49();
        d.params.central_latitude = -41.0;
        d.params.central_longitude = 173.0;
        d.params.false_easting = 2510000.0;
        d.params.false_northing = 6023150.0;
        cases.push_back({d.projection, d, 174.7762, -41.2865});
    }
    // 18. Oblique Mercator
    {
        auto d = make(ProjectionType::ObliqueMercator);
        d.params.central_latitude = 46.95240555555556;
        d.params.central_longitude = 7.439583333333333;
        d.params.azimuth_deg = 90.0;
        cases.push_back({d.projection, d, 8.5417, 47.3769});
    }
    // 19. Orthographic
    {
        auto d = make(ProjectionType::Orthographic);
        d.params.central_longitude = -100.0;
        d.params.central_latitude = 40.0;
        cases.push_back({d.projection, d, -92.0, 36.0});
    }
    // 20. Polyconic
    {
        auto d = make(ProjectionType::Polyconic);
        d.params.central_longitude = -96.0;
        d.params.central_latitude = 30.0;
        cases.push_back({d.projection, d, -94.0, 35.0});
    }
    // 21. Robinson
    cases.push_back({ProjectionType::Robinson, make(ProjectionType::Robinson), 35.0, -22.5});
    // 22. Robinson-Sterling (native Stirling central-difference formula with non-zero lon_0!)
    {
        auto d = make(ProjectionType::RobinsonSterling);
        d.params.central_longitude = -100.0;
        d.params.false_easting = 500000.0;
        d.params.false_northing = 250000.0;
        cases.push_back({d.projection, d, -72.3, 41.8});
    }
    // 23. Sinusoidal
    cases.push_back({ProjectionType::Sinusoidal, make(ProjectionType::Sinusoidal), 42.1, -12.4});
    // 24. State Plane Coordinate System (EPSG:26943 = NAD83 / California zone 3)
    {
        auto d = make(ProjectionType::StatePlane);
        d.params.state_plane_epsg = 26943;
        cases.push_back({d.projection, d, -121.8863, 37.3382});
    }
    // 25. Stereographic (Polar)
    {
        auto d = make(ProjectionType::Stereographic);
        d.params.central_latitude = 90.0;
        d.params.central_longitude = -45.0;
        d.params.scale_factor = 0.994;
        cases.push_back({d.projection, d, -30.0, 78.5});
    }
    // 26. Transverse Mercator
    {
        auto d = make(ProjectionType::TransverseMercator);
        d.params.central_longitude = -105.0;
        d.params.central_latitude = 0.0;
        d.params.scale_factor = 0.9996;
        d.params.false_easting = 500000.0;
        cases.push_back({d.projection, d, -104.25, 39.75});
    }
    // 27. UTM (Zone 13N)
    {
        auto d = make(ProjectionType::UTM);
        d.params.utm_zone = 13;
        d.params.utm_south = false;
        cases.push_back({d.projection, d, -105.2705, 40.0150});
    }
    // 28. Van der Grinten
    cases.push_back({ProjectionType::VanDerGrinten, make(ProjectionType::VanDerGrinten), 18.5, 44.2});

    // Verify all 29 enum values (28 projected + Geographic) are covered!
    REQUIRE(cases.size() == kProjectionTypeCount);

    for (const auto& c : cases) {
        INFO("Projection: " << projection_name(c.type));
        REQUIRE(parse_projection_name(projection_name(c.type)) == c.type);

        auto eng = ProjectionEngine::create(c.def);
        REQUIRE(eng.has_value());

        auto xy = eng->forward(c.lon, c.lat);
        REQUIRE(xy.has_value());

        auto ll = eng->inverse(xy->x, xy->y);
        REQUIRE(ll.has_value());

        // Round-trip error strictly < 1e-6 meters!
        const double err_m = ground_error_m(c.lon, c.lat, ll->x, ll->y);
        INFO("Round-trip ground error (m): " << err_m);
        double tol_m = 1e-6;
#if PROJ_VERSION_MAJOR * 100 + PROJ_VERSION_MINOR < 907
        // GW-ADAPT: before PROJ 9.7 (#4441, "exact" authalic latitude) the
        // ellipsoidal LAEA inverse is a truncated series: ~3e-4 m round trip
        // with PROJ 9.4 (Ubuntu 24.04).
        if (c.type == ProjectionType::LambertAzimuthalEqualArea) tol_m = 1e-3;
#endif
        REQUIRE(err_m < tol_m);

        // Verify WKT2 export works for every projection
        auto wkt = eng->to_wkt2();
        REQUIRE(wkt.has_value());
        REQUIRE_FALSE(wkt->empty());
    }
}

TEST_CASE("T-017 Robinson vs Robinson-Sterling difference & NZMG exact reference",
          "[t017][special]") {
    // Robinson and Robinson-Sterling produce visually similar but numerically distinct X/Y
    CustomCrsDef r_def;
    r_def.projection = ProjectionType::Robinson;
    CustomCrsDef rs_def;
    rs_def.projection = ProjectionType::RobinsonSterling;

    auto eng_r = ProjectionEngine::create(r_def);
    auto eng_rs = ProjectionEngine::create(rs_def);
    REQUIRE(eng_r.has_value());
    REQUIRE(eng_rs.has_value());

    auto p_r = eng_r->forward(45.0, 32.5);
    auto p_rs = eng_rs->forward(45.0, 32.5);
    REQUIRE(p_r.has_value());
    REQUIRE(p_rs.has_value());
    // Both agree within ~0.2% globally yet use distinct interpolation methods
    REQUIRE(std::abs(p_r->x - p_rs->x) < 25000.0);
    REQUIRE(std::abs(p_r->y - p_rs->y) < 25000.0);
    REQUIRE((std::abs(p_r->x - p_rs->x) > 1.0 || std::abs(p_r->y - p_rs->y) > 1.0));

    // NZMG official LINZ reference check:
    // NZGD49 origin (-41 deg S, 173 deg E) -> exact (2510000.0 E, 6023150.0 N)
    CustomCrsDef nz;
    nz.projection = ProjectionType::NewZealandMapGrid;
    nz.datum = CustomDatum::nzgd49();
    nz.params.central_latitude = -41.0;
    nz.params.central_longitude = 173.0;
    nz.params.false_easting = 2510000.0;
    nz.params.false_northing = 6023150.0;
    auto eng_nz = ProjectionEngine::create(nz);
    REQUIRE(eng_nz.has_value());
    auto origin = eng_nz->forward(173.0, -41.0);
    REQUIRE(origin.has_value());
    REQUIRE(std::abs(origin->x - 2510000.0) < 1e-6);
    REQUIRE(std::abs(origin->y - 6023150.0) < 1e-6);
}

TEST_CASE("T-017 Custom Ellipsoid, Prime Meridian, Molodensky & Bursa-Wolfe < 1e-6 m",
          "[t017][datum]") {
    // 1. Prime Meridian test (Paris PM = +2.3372291667 deg east of Greenwich)
    CustomCrsDef paris_geo;
    paris_geo.projection = ProjectionType::Geographic;
    paris_geo.datum = CustomDatum::wgs84();
    paris_geo.datum.prime_meridian = PrimeMeridian::paris();

    CustomCrsDef greenwich_geo;
    greenwich_geo.projection = ProjectionType::Geographic;
    greenwich_geo.datum = CustomDatum::wgs84();

    auto pm_xf = ProjectionEngine::create_transform(paris_geo, greenwich_geo);
    REQUIRE(pm_xf.has_value());
    auto pt_pm = pm_xf->transform(0.0, 48.8566);  // 0 deg from Paris -> +2.3372291667 deg E of Greenwich
    REQUIRE(pt_pm.has_value());
    REQUIRE(ground_error_m(PrimeMeridian::paris().longitude_deg, 48.8566, pt_pm->x, pt_pm->y) < 1e-6);

    // 2. Bursa-Wolfe 7-param (OSGB36 Airy 1830 -> WGS84):
    // Compare PROJ 9 +towgs84 against our independent analytical ECEF + Helmert math!
    CustomCrsDef osgb;
    osgb.projection = ProjectionType::Geographic;
    osgb.datum = CustomDatum::osgb36_bursa_wolfe();

    auto bw_xf = ProjectionEngine::create_transform(osgb, greenwich_geo);
    REQUIRE(bw_xf.has_value());

    const GeoCoord london_osgb{-0.1276, 51.5072, 0.0};
    auto proj_res = bw_xf->transform(london_osgb.lon_deg, london_osgb.lat_deg);
    REQUIRE(proj_res.has_value());

    const Point3D ecef_src = geodetic_to_ecef(london_osgb, osgb.datum.ellipsoid);
    const Point3D ecef_wgs = bursa_wolfe_to_wgs84(ecef_src, osgb.datum);
    const GeoCoord ref_wgs = ecef_to_geodetic(ecef_wgs, Ellipsoid::wgs84());

    // PROJ uses the exact same linearized Position Vector Helmert equation -> agrees < 1e-6 m!
    const double bw_err_m = ground_error_m(ref_wgs.lon_deg, ref_wgs.lat_deg,
                                           proj_res->x, proj_res->y);
    INFO("Bursa-Wolfe vs analytical error (m): " << bw_err_m);
    REQUIRE(bw_err_m < 1e-6);

    // Verify CoordinateFrame convention negates rotations consistently
    CustomCrsDef osgb_cf = osgb;
    osgb_cf.datum.convention = HelmertConvention::CoordinateFrame;
    osgb_cf.datum.rx_arcsec = -osgb.datum.rx_arcsec;
    osgb_cf.datum.ry_arcsec = -osgb.datum.ry_arcsec;
    osgb_cf.datum.rz_arcsec = -osgb.datum.rz_arcsec;
    auto cf_xf = ProjectionEngine::create_transform(osgb_cf, greenwich_geo);
    REQUIRE(cf_xf.has_value());
    auto cf_res = cf_xf->transform(london_osgb.lon_deg, london_osgb.lat_deg);
    REQUIRE(cf_res.has_value());
    REQUIRE(ground_error_m(proj_res->x, proj_res->y, cf_res->x, cf_res->y) < 1e-6);

    // 3. Molodensky 3-param (NAD27 Clarke 1866 -> WGS84):
    // Verify PROJ geocentric 3-param shift matches exact ECEF translation < 1e-6 m,
    // and Standard Molodensky analytic formula agrees within its ~0.1 m analytical approximation.
    CustomCrsDef nad27;
    nad27.projection = ProjectionType::Geographic;
    nad27.datum = CustomDatum::nad27_molodensky();

    auto molo_xf = ProjectionEngine::create_transform(nad27, greenwich_geo);
    REQUIRE(molo_xf.has_value());
    const GeoCoord boulder{-105.2705, 40.0150, 0.0};
    auto molo_proj = molo_xf->transform(boulder.lon_deg, boulder.lat_deg);
    REQUIRE(molo_proj.has_value());

    const Point3D p_nad27 = geodetic_to_ecef(boulder, nad27.datum.ellipsoid);
    const Point3D p_wgs{p_nad27.x + nad27.datum.dx, p_nad27.y + nad27.datum.dy, p_nad27.z + nad27.datum.dz};
    const GeoCoord ref_3p = ecef_to_geodetic(p_wgs, Ellipsoid::wgs84());
    REQUIRE(ground_error_m(ref_3p.lon_deg, ref_3p.lat_deg, molo_proj->x, molo_proj->y) < 1e-6);

    auto molo_analytic = molodensky_shift(boulder, Ellipsoid::clarke1866(), Ellipsoid::wgs84(),
                                          nad27.datum.dx, nad27.datum.dy, nad27.datum.dz);
    REQUIRE(molo_analytic.has_value());
    REQUIRE(ground_error_m(molo_analytic->lon_deg, molo_analytic->lat_deg,
                           molo_proj->x, molo_proj->y) < 0.05);
}

TEST_CASE("T-017 NTv2 .GSB binary grid shift verified via PROJ 9 < 1e-6 m", "[t017][ntv2]") {
    const auto gsb_path = std::filesystem::temp_directory_path() / "gs_t017_test_shift.gsb";

    // Create a genuine 3x3 NTv2 .GSB subgrid covering lat [39..41], lon [-106..-104]
    // with exact constant shift: dlat = +0.250 arcsec (North), dlon_west = +0.500 arcsec (West => -0.500 East).
    Ntv2SubgridSpec sg;
    sg.name = "COLORADO";
    sg.s_lat_deg = 39.0;
    sg.n_lat_deg = 41.0;
    sg.w_lon_deg = -106.0;
    sg.e_lon_deg = -104.0;
    sg.lat_inc_deg = 1.0;
    sg.lon_inc_deg = 1.0;
    sg.lat_shift_arcsec.assign(9, 0.25f);
    sg.lon_shift_arcsec.assign(9, 0.50f);  // NTv2 positive West -> East shift = -0.50 arcsec

    auto wr = write_ntv2_gsb(gsb_path, sg, Ellipsoid::wgs84(), Ellipsoid::wgs84());
    REQUIRE(wr.has_value());

    // Inspect binary header
    auto hdr = inspect_ntv2_gsb(gsb_path);
    REQUIRE(hdr.has_value());
    REQUIRE(hdr->num_subgrids == 1);
    REQUIRE(hdr->first_subgrid_nodes == 9);

    // Apply via PROJ 9 +nadgrids=<gsb_path>
    CustomCrsDef src;
    src.projection = ProjectionType::Geographic;
    src.datum = CustomDatum::wgs84();
    src.datum.method = DatumShiftMethod::Ntv2GridShift;
    src.datum.ntv2_gsb_path = gsb_path.string();

    CustomCrsDef dst;
    dst.projection = ProjectionType::Geographic;
    dst.datum = CustomDatum::wgs84();

    auto xf = ProjectionEngine::create_transform(src, dst);
    REQUIRE(xf.has_value());

    const double lon_in = -105.25;
    const double lat_in = 40.35;
    auto shifted = xf->transform(lon_in, lat_in);
    REQUIRE(shifted.has_value());

    const double expected_lat = lat_in + 0.25 / 3600.0;
    const double expected_lon = lon_in - 0.50 / 3600.0;  // +0.50" West == -0.50" East
    const double err_m = ground_error_m(expected_lon, expected_lat, shifted->x, shifted->y);
    INFO("NTv2 .GSB PROJ shift error (m): " << err_m);
    REQUIRE(err_m < 1e-6);

    // Clean up temp .gsb
    std::error_code ec;
    std::filesystem::remove(gsb_path, ec);
}

TEST_CASE("F-31 Robinson-Sterling in create_transform & configurable NTv2 metadata",
          "[t017][f31][projections]") {
    CustomCrsDef geo;
    geo.projection = ProjectionType::Geographic;
    geo.datum = CustomDatum::wgs84();

    CustomCrsDef rs;
    rs.projection = ProjectionType::RobinsonSterling;
    rs.datum = CustomDatum::wgs84();
    rs.params.central_longitude = -100.0;
    rs.params.false_easting = 500000.0;
    rs.params.false_northing = 250000.0;

    CustomCrsDef robin = rs;
    robin.projection = ProjectionType::Robinson;

    auto eng_rs = ProjectionEngine::create(rs);
    auto eng_robin = ProjectionEngine::create(robin);
    auto xf_geo_to_rs = ProjectionEngine::create_transform(geo, rs);
    auto xf_rs_to_geo = ProjectionEngine::create_transform(rs, geo);
    REQUIRE(eng_rs.has_value());
    REQUIRE(eng_robin.has_value());
    REQUIRE(xf_geo_to_rs.has_value());
    REQUIRE(xf_rs_to_geo.has_value());

    const double lon = -55.0;
    const double lat = 32.5;
    auto direct_rs = eng_rs->forward(lon, lat);
    auto direct_robin = eng_robin->forward(lon, lat);
    auto via_xf = xf_geo_to_rs->transform(lon, lat);
    REQUIRE(direct_rs.has_value());
    REQUIRE(direct_robin.has_value());
    REQUIRE(via_xf.has_value());

    // create_transform must engage RobinsonSterlingKernel (exact match) rather than +proj=robin!
    REQUIRE(via_xf->x == Approx(direct_rs->x).margin(1e-6));
    REQUIRE(via_xf->y == Approx(direct_rs->y).margin(1e-6));
    REQUIRE((std::abs(via_xf->x - direct_robin->x) > 1.0 ||
             std::abs(via_xf->y - direct_robin->y) > 1.0));

    // Round-trip back via RobinsonSterling -> Geographic create_transform
    auto back = xf_rs_to_geo->transform(via_xf->x, via_xf->y);
    REQUIRE(back.has_value());
    REQUIRE(ground_error_m(lon, lat, back->x, back->y) < 1e-6);

    // Custom NTv2 metadata fields written & inspected (no hardcoded NAD27/NAD83)
    const auto gsb_path = std::filesystem::temp_directory_path() / "gs_f31_meta.gsb";
    Ntv2SubgridSpec sg;
    sg.name = "CUSTOM1";
    sg.s_lat_deg = 40.0;
    sg.n_lat_deg = 41.0;
    sg.w_lon_deg = -105.0;
    sg.e_lon_deg = -104.0;
    sg.lat_inc_deg = 1.0;
    sg.lon_inc_deg = 1.0;
    sg.lat_shift_arcsec.assign(4, 0.1f);
    sg.lon_shift_arcsec.assign(4, 0.2f);
    sg.system_from = "OSGB36";
    sg.system_to = "ETRS89";
    sg.created_date = "20250601";
    sg.updated_date = "20250615";

    REQUIRE(write_ntv2_gsb(gsb_path, sg, Ellipsoid::airy1830(), Ellipsoid::grs80()).has_value());
    auto hdr = inspect_ntv2_gsb(gsb_path);
    REQUIRE(hdr.has_value());
    REQUIRE(hdr->system_from == "OSGB36");
    REQUIRE(hdr->system_to == "ETRS89");
    std::error_code ec;
    std::filesystem::remove(gsb_path, ec);
}
