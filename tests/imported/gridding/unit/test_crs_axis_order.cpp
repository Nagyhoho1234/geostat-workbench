// =============================================================================
//  gs_crs — authority axis order via PROJ (gs::crs::crs_is_northing_first).
//  Regression for the old "EPSG 4000-4999 ⇒ lat/lon" guess used by WMS/WFS/WMTS.
// =============================================================================

#include "proj_env.hpp"

#include <catch2/catch_test_macros.hpp>

#include <proj.h>

namespace {

bool proj_db_reachable() {
    PJ_CONTEXT* ctx = proj_context_create();
    if (!ctx) return false;
    gs::crs::configure_proj_context(ctx);
    const bool ok = gs::crs::proj_database_available(ctx);
    proj_context_destroy(ctx);
    return ok;
}

}  // namespace

#ifdef SKIP
#define GS_SKIP_TEST(msg) SKIP(msg)
#else
#define GS_SKIP_TEST(msg) do { WARN(msg); return; } while (false)
#endif

TEST_CASE("crs_is_northing_first resolves authority axis order via PROJ", "[gs_crs][axis]") {
    if (!proj_db_reachable()) {
        GS_SKIP_TEST("proj.db not available: " << gs::crs::proj_data_missing_message());
    }
    using gs::crs::AxisOrder;
    using gs::crs::crs_axis_order;
    using gs::crs::crs_is_northing_first;

    CHECK(crs_is_northing_first("EPSG:4326"));
    CHECK_FALSE(crs_is_northing_first("EPSG:3857"));
    CHECK_FALSE(crs_is_northing_first("EPSG:4647"));  // ETRS89 / UTM 32N (zE-N): heuristic said lat/lon
    CHECK(crs_is_northing_first("EPSG:3006"));        // SWEREF99 TM: N,E
    CHECK(crs_is_northing_first("EPSG:7844"));        // GDA2020 geographic: lat,lon

    CHECK(crs_axis_order("EPSG:4326") == AxisOrder::NorthingFirst);
    CHECK(crs_axis_order("EPSG:3857") == AxisOrder::EastingFirst);

    // OGC spellings resolve to the same answer.
    CHECK(crs_is_northing_first("urn:ogc:def:crs:EPSG::4326"));
    CHECK(crs_is_northing_first("http://www.opengis.net/def/crs/EPSG/0/3006"));
    CHECK(crs_is_northing_first("4326"));
    CHECK_FALSE(crs_is_northing_first("CRS:84"));
    CHECK_FALSE(crs_is_northing_first("OGC:CRS84"));

    // Cached second lookup returns the same value.
    CHECK(crs_is_northing_first("EPSG:3006"));
}

TEST_CASE("parse_epsg_code handles OGC spellings", "[gs_crs][axis]") {
    using gs::crs::parse_epsg_code;
    CHECK(parse_epsg_code("EPSG:4326").value_or(0) == 4326);
    CHECK(parse_epsg_code("epsg:3857").value_or(0) == 3857);
    CHECK(parse_epsg_code("urn:ogc:def:crs:EPSG:6.6:4326").value_or(0) == 4326);
    CHECK(parse_epsg_code("urn:ogc:def:crs:EPSG::3006").value_or(0) == 3006);
    CHECK(parse_epsg_code("http://www.opengis.net/def/crs/EPSG/0/7844").value_or(0) == 7844);
    CHECK(parse_epsg_code(" 4647 ").value_or(0) == 4647);
    CHECK_FALSE(parse_epsg_code("CRS:84").has_value());
    CHECK_FALSE(parse_epsg_code("").has_value());
}

TEST_CASE("crs_is_northing_first falls back to heuristic for unknown CRS", "[gs_crs][axis]") {
    // Not resolvable by PROJ → legacy heuristic.
    CHECK_FALSE(gs::crs::crs_is_northing_first("EPSG:999999"));
    CHECK_FALSE(gs::crs::crs_is_northing_first("not a crs"));
}

// --- Review round 3: geographic vs projected comes from PROJ, not the code ----

TEST_CASE("crs_is_geographic asks PROJ for the coordinate-system type", "[gs_crs][geographic]") {
    if (!proj_db_reachable()) {
        GS_SKIP_TEST("proj.db not available: " << gs::crs::proj_data_missing_message());
    }
    using gs::crs::crs_geographic_from_proj;
    using gs::crs::crs_is_geographic;

    CHECK(crs_is_geographic("EPSG:4326"));
    CHECK(crs_is_geographic("EPSG:4258"));        // ETRS89
    CHECK_FALSE(crs_is_geographic("EPSG:3857"));
    CHECK_FALSE(crs_is_geographic("EPSG:32633"));
    CHECK_FALSE(crs_is_geographic("EPSG:23700"));  // HD72 / EOV

    // Inside the 4000-4999 block but NOT in degrees (the old range guess said
    // "geographic"): geocentric XYZ metres and a projected UTM zone.
    CHECK_FALSE(crs_is_geographic("EPSG:4978"));   // WGS 84 geocentric
    CHECK_FALSE(crs_is_geographic("EPSG:4647"));   // ETRS89 / UTM 32N (zE-N)
    // Geographic but outside the block (the old guess said "metres").
    CHECK(crs_is_geographic("EPSG:7844"));         // GDA2020
    CHECK(crs_is_geographic("EPSG:6318"));         // NAD83(2011)
    // 3D geographic and compound (horizontal part decides).
    CHECK(crs_is_geographic("EPSG:4979"));
    CHECK(crs_is_geographic("EPSG:4326+5773"));
    CHECK_FALSE(crs_is_geographic("EPSG:32633+5773"));

    // OGC spellings.
    CHECK(crs_is_geographic("urn:ogc:def:crs:EPSG::4326"));
    CHECK(crs_is_geographic("http://www.opengis.net/def/crs/EPSG/0/7844"));
    CHECK_FALSE(crs_is_geographic("urn:ogc:def:crs:EPSG::3857"));
    CHECK(crs_is_geographic("CRS:84"));
    CHECK(crs_is_geographic("OGC:CRS84"));
    CHECK(crs_is_geographic(" 4326 "));

    // Tri-state query + cached repeat.
    REQUIRE(crs_geographic_from_proj("EPSG:4978").has_value());
    CHECK_FALSE(*crs_geographic_from_proj("EPSG:4978"));
    CHECK(crs_geographic_from_proj("EPSG:7844").value_or(false));
    // The axis-order answers share the cache entry and are unaffected.
    CHECK(gs::crs::crs_is_northing_first("EPSG:7844"));
    CHECK_FALSE(gs::crs::crs_is_northing_first("EPSG:4647"));
}

TEST_CASE("crs_is_geographic falls back to the EPSG block only when PROJ cannot answer",
          "[gs_crs][geographic]") {
    using gs::crs::crs_geographic_from_proj;
    using gs::crs::crs_is_geographic;
    CHECK_FALSE(crs_geographic_from_proj("").has_value());
    CHECK_FALSE(crs_geographic_from_proj("not a crs").has_value());
    CHECK_FALSE(crs_geographic_from_proj("EPSG:999999").has_value());
    CHECK_FALSE(crs_is_geographic("EPSG:999999"));
    CHECK_FALSE(crs_is_geographic("not a crs"));
    CHECK_FALSE(crs_is_geographic(""));
    // CRS:84 never needs the database.
    CHECK(crs_is_geographic("CRS:84"));
}
