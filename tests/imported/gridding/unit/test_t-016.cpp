// =============================================================================
//  tests/unit/test_t-016.cpp — PROJ 9 CRS catalog & search (Task T-016, Ch. 27)
//
//  Verification gate:
//    * Returns all 6 projected/geographic categories
//      (Local / Geographic / Polar / Regional / StatePlane / UTM / World)
//    * Favorites add/remove/persist round-trip
//    * Fast substring search + exact EPSG lookup
// =============================================================================

#include "catalog.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>
#include <cctype>
#include <cstddef>
#include <optional>

using namespace gs::crs;

namespace {

bool contains_id(const std::vector<const CrsInfo*>& list, const std::string& id) {
    return std::any_of(list.begin(), list.end(),
                       [&](const CrsInfo* e) { return e->id() == id; });
}

}  // namespace

TEST_CASE("T-016 catalog loads 2,500+ EPSG CRS", "[t016][catalog]") {
    CrsCatalog& cat = default_crs_catalog();
    REQUIRE(cat.loaded());
    REQUIRE(cat.size() >= 2500);
    INFO("catalog size = " << cat.size());

    // No duplicate ids.
    std::vector<std::string> ids;
    ids.reserve(cat.size());
    for (const CrsInfo& e : cat.all()) ids.push_back(e.id());
    std::sort(ids.begin(), ids.end());
    REQUIRE(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
}

TEST_CASE("T-016 returns every category", "[t016][catalog]") {
    CrsCatalog& cat = default_crs_catalog();

    const std::vector<CrsCategory> all_categories = {
        CrsCategory::Local,  CrsCategory::Geographic, CrsCategory::Polar,
        CrsCategory::Regional, CrsCategory::StatePlane, CrsCategory::Utm,
        CrsCategory::World};

    for (const CrsCategory c : all_categories) {
        const auto list = cat.by_category(c);
        INFO("category " << crs_category_name(c) << " count=" << list.size());
        REQUIRE_FALSE(list.empty());
        REQUIRE(cat.category_count(c) == list.size());
        for (const CrsInfo* e : list) {
            REQUIRE(e->category == c);
        }
        REQUIRE(std::string(crs_category_name(c)) != "Unknown");
    }

    // Local: exactly the unreferenced local system.
    const auto local = cat.by_category(CrsCategory::Local);
    REQUIRE(local.size() == 1);
    REQUIRE(local[0]->kind == CrsKind::Local);
    REQUIRE(local[0]->name == "Unreferenced local system");

    // Category sum equals total entry count.
    std::size_t sum = 0;
    for (const CrsCategory c : all_categories) sum += cat.category_count(c);
    REQUIRE(sum == cat.size());
}

TEST_CASE("T-016 representative members per category", "[t016][catalog]") {
    CrsCatalog& cat = default_crs_catalog();

    // Geographic
    const CrsInfo* wgs84 = cat.find_exact("EPSG:4326");
    REQUIRE(wgs84 != nullptr);
    REQUIRE(wgs84->category == CrsCategory::Geographic);
    REQUIRE(wgs84->kind == CrsKind::Geographic);
    REQUIRE(wgs84->name == "WGS 84");
    REQUIRE(contains_id(cat.by_category(CrsCategory::Geographic), "EPSG:4326"));
    // Every geographic entry is a geographic CRS.
    for (const CrsInfo* e : cat.by_category(CrsCategory::Geographic)) {
        REQUIRE(e->kind == CrsKind::Geographic);
        REQUIRE(e->category == CrsCategory::Geographic);
    }

    // Polar
    for (const int code : {3031, 3413, 3995, 5041, 5042}) {
        const CrsInfo* e = cat.find_epsg(code);
        INFO("polar EPSG:" << code);
        REQUIRE(e != nullptr);
        REQUIRE(e->category == CrsCategory::Polar);
    }

    // UTM
    for (const int code : {32601, 32633, 32660, 32701, 32733, 32760}) {
        const CrsInfo* e = cat.find_epsg(code);
        INFO("utm EPSG:" << code);
        REQUIRE(e != nullptr);
        REQUIRE(e->category == CrsCategory::Utm);
    }
    REQUIRE(cat.category_count(CrsCategory::Utm) >= 100);

    // State Plane (NAD83 metric, NAD83 ftUS, NAD27)
    for (const int code : {2225, 26941, 26741, 32118}) {
        const CrsInfo* e = cat.find_epsg(code);
        INFO("state plane EPSG:" << code);
        REQUIRE(e != nullptr);
        REQUIRE(e->category == CrsCategory::StatePlane);
    }
    REQUIRE(cat.category_count(CrsCategory::StatePlane) >= 200);

    // World
    for (const int code : {3395, 3857, 4087}) {
        const CrsInfo* e = cat.find_epsg(code);
        INFO("world EPSG:" << code);
        REQUIRE(e != nullptr);
        REQUIRE(e->category == CrsCategory::World);
    }

    // Regional
    for (const int code : {27700, 2154, 2193}) {
        const CrsInfo* e = cat.find_epsg(code);
        INFO("regional EPSG:" << code);
        REQUIRE(e != nullptr);
        REQUIRE(e->category == CrsCategory::Regional);
    }

    // No UTM entry leaks into State Plane.
    for (const CrsInfo* e : cat.by_category(CrsCategory::Utm)) {
        REQUIRE(e->name.find("UTM") != std::string::npos);
    }
}

TEST_CASE("T-016 exact EPSG lookup forms", "[t016][catalog]") {
    const CrsCatalog& cat = default_crs_catalog();
    const CrsInfo* wgs84 = cat.find_exact("EPSG:4326");
    REQUIRE(wgs84 != nullptr);

    for (const char* q : {"EPSG:4326", "epsg:4326", "epsg::4326", "4326",
                          " urn:ogc:def:crs:EPSG::4326 ",
                          "http://www.opengis.net/def/crs/EPSG/0/4326", "WGS 84", "wgs 84"}) {
        INFO("query = " << q);
        const CrsInfo* e = cat.find_exact(q);
        REQUIRE(e != nullptr);
        REQUIRE(e->id() == "EPSG:4326");
    }

    REQUIRE(cat.find_epsg(4326) == wgs84);
    REQUIRE(cat.find_by_name("WGS 84") == wgs84);
    REQUIRE(cat.find_exact("EPSG:32633") != nullptr);
    REQUIRE(cat.find_exact("EPSG:32633")->name == "WGS 84 / UTM zone 33N");
    REQUIRE(cat.find_exact("utm zone 33n") == cat.find_epsg(32633));
    REQUIRE(cat.find_exact("LOCAL")->kind == CrsKind::Local);
    REQUIRE(cat.find_exact("Unreferenced local system")->category == CrsCategory::Local);

    // Unknown / invalid input.
    REQUIRE(cat.find_exact("EPSG:99999999") == nullptr);
    REQUIRE(cat.find_epsg(-1) == nullptr);
    REQUIRE(cat.find_epsg(99999999) == nullptr);
    REQUIRE(cat.find_exact("") == nullptr);
    REQUIRE(cat.find_exact("   ") == nullptr);
    REQUIRE(cat.find_exact("Not A Real CRS Name") == nullptr);
}

TEST_CASE("T-016 substring search is case-insensitive and ranked", "[t016][catalog]") {
    const CrsCatalog& cat = default_crs_catalog();

    // Single token, any case.
    const auto utm33 = cat.search("UTM ZONE 33N", CrsCategory::Utm);
    REQUIRE_FALSE(utm33.empty());
    for (const CrsInfo* e : utm33) {
        REQUIRE(e->category == CrsCategory::Utm);
        REQUIRE(e->name.find("33N") != std::string::npos);
    }
    REQUIRE(contains_id(utm33, "EPSG:32633"));
    const auto utm33_all = cat.search("UTM ZONE 33", CrsCategory::Utm);
    REQUIRE(contains_id(utm33_all, "EPSG:32633"));
    REQUIRE(contains_id(utm33_all, "EPSG:32733"));

    // Exact-name match ranks first.
    const auto ranked = cat.search("WGS 84 / UTM zone 33N");
    REQUIRE_FALSE(ranked.empty());
    REQUIRE(ranked.front()->id() == "EPSG:32633");

    // Multi-token AND semantics.
    const auto ca3 = cat.search("NAD83 California zone 3");
    REQUIRE_FALSE(ca3.empty());
    REQUIRE(contains_id(ca3, "EPSG:26943"));
    for (const CrsInfo* e : ca3) {
        std::string hay = e->name + " " + e->area_name;
        std::transform(hay.begin(), hay.end(), hay.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        REQUIRE(hay.find("nad83") != std::string::npos);
        REQUIRE(hay.find("california") != std::string::npos);
        REQUIRE(hay.find("zone") != std::string::npos);
        REQUIRE(hay.find("3") != std::string::npos);
    }

    // Search by EPSG code text.
    const auto code_hits = cat.search("32633");
    REQUIRE_FALSE(code_hits.empty());
    REQUIRE(code_hits.front()->id() == "EPSG:32633");

    // Category filter restricts results.
    const auto polar = cat.search("polar", CrsCategory::Polar);
    REQUIRE_FALSE(polar.empty());
    for (const CrsInfo* e : polar) REQUIRE(e->category == CrsCategory::Polar);

    // Empty query + limit returns catalog order slice.
    const auto first10 = cat.search("", std::nullopt, 10);
    REQUIRE(first10.size() == 10);
    REQUIRE(first10.front() == &cat.all().front());
    const auto all = cat.search("");
    REQUIRE(all.size() == cat.size());

    // Nonsense query.
    REQUIRE(cat.search("zzzz-no-such-crs-qqqq").empty());

    // Search by area name.
    const auto texas = cat.search("Texas", CrsCategory::StatePlane);
    REQUIRE(texas.size() >= 4);
}

TEST_CASE("T-016 favorites add/remove/persist", "[t016][catalog]") {
    CrsCatalog cat;
    REQUIRE(cat.category_count(CrsCategory::Favorites) == 0);
    REQUIRE(cat.favorites().empty());
    REQUIRE_FALSE(cat.is_favorite("EPSG:4326"));

    // Add by different key forms.
    REQUIRE(cat.add_favorite("EPSG:4326"));
    REQUIRE(cat.add_favorite("32633"));
    REQUIRE(cat.add_favorite("WGS 84 / World Mercator"));
    REQUIRE_FALSE(cat.add_favorite("EPSG:99999999"));
    REQUIRE_FALSE(cat.add_favorite(""));

    // Adding the same favorite twice is idempotent and keeps insertion order.
    REQUIRE(cat.add_favorite("4326"));
    REQUIRE(cat.category_count(CrsCategory::Favorites) == 3);
    REQUIRE(cat.is_favorite("EPSG:4326"));
    REQUIRE(cat.is_favorite("EPSG:32633"));
    REQUIRE(cat.is_favorite("EPSG:3395"));
    REQUIRE_FALSE(cat.is_favorite("EPSG:4269"));

    const auto favs = cat.favorites();
    REQUIRE(favs.size() == 3);
    REQUIRE(favs[0]->id() == "EPSG:4326");
    REQUIRE(favs[1]->id() == "EPSG:32633");
    REQUIRE(favs[2]->id() == "EPSG:3395");
    REQUIRE(favs[0]->favorite);
    REQUIRE(cat.find_epsg(4326)->favorite);

    // Favorites listing via category & search.
    REQUIRE(cat.by_category(CrsCategory::Favorites).size() == 3);
    REQUIRE(cat.search("utm", CrsCategory::Favorites).size() == 1);

    // Persisted ids round-trip.
    const std::vector<std::string> ids = cat.favorite_ids();
    REQUIRE(ids == std::vector<std::string>{"EPSG:4326", "EPSG:32633", "EPSG:3395"});

    cat.clear_favorites();
    REQUIRE(cat.favorites().empty());
    REQUIRE_FALSE(cat.find_epsg(4326)->favorite);

    // set_favorite_ids ignores unknown ids and de-duplicates.
    const std::vector<std::string> restored = {"EPSG:4269", "EPSG:99999999", "EPSG:4269",
                                               "EPSG:3031"};
    cat.set_favorite_ids(restored);
    REQUIRE(cat.favorite_ids() == std::vector<std::string>{"EPSG:4269", "EPSG:3031"});

    // Remove.
    REQUIRE(cat.remove_favorite("EPSG:4269"));
    REQUIRE_FALSE(cat.remove_favorite("EPSG:4269"));
    REQUIRE(cat.favorite_ids() == std::vector<std::string>{"EPSG:3031"});
    REQUIRE_FALSE(cat.find_epsg(4269)->favorite);
}

TEST_CASE("T-016 WKT export and category name parsing", "[t016][catalog]") {
    const CrsCatalog& cat = default_crs_catalog();

    const CrsInfo* wgs84 = cat.find_epsg(4326);
    REQUIRE(wgs84 != nullptr);
    const std::string wkt_compact = cat.wkt(*wgs84, false);
    REQUIRE_FALSE(wkt_compact.empty());
    REQUIRE(wkt_compact.find("GEOGCRS") != std::string::npos);
    REQUIRE(wkt_compact.find("4326") != std::string::npos);

    const std::string wkt_pretty = cat.wkt(*wgs84, true);
    REQUIRE(wkt_pretty.find('\n') != std::string::npos);

    const CrsInfo* utm = cat.find_epsg(32633);
    const std::string utm_wkt = cat.wkt(*utm, false);
    REQUIRE(utm_wkt.find("PROJCRS") != std::string::npos);
    REQUIRE(utm_wkt.find("UTM zone 33N") != std::string::npos);

    // Local system has no WKT.
    REQUIRE(cat.wkt(*cat.by_category(CrsCategory::Local)[0], false).empty());

    // Category parsing.
    REQUIRE(parse_crs_category("Local System") == CrsCategory::Local);
    REQUIRE(parse_crs_category("Geographic (lat/lon)") == CrsCategory::Geographic);
    REQUIRE(parse_crs_category("Polar/Arctic/Antarctic") == CrsCategory::Polar);
    REQUIRE(parse_crs_category("Regional/National") == CrsCategory::Regional);
    REQUIRE(parse_crs_category("State Plane") == CrsCategory::StatePlane);
    REQUIRE(parse_crs_category("utm") == CrsCategory::Utm);
    REQUIRE(parse_crs_category("World") == CrsCategory::World);
    REQUIRE(parse_crs_category("Favorites") == CrsCategory::Favorites);
    REQUIRE(parse_crs_category("bogus") == std::nullopt);
    REQUIRE(parse_crs_category("") == std::nullopt);

    // Invalid explicit database path throws.
    REQUIRE_THROWS(CrsCatalog("C:/definitely/not/a/proj.db"));
}
