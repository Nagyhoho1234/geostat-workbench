// =============================================================================
//  tests/unit/test_t-018.cpp — Spatial reference sidecar I/O: lossless
//  round-trip across WKT2, ESRI .prj, .aux.xml and JSON/INI .gsr2
//  (Task T-018, Spec Ch. 27, Doc 04 §4).
// =============================================================================

#include "sidecars.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <cstddef>
#include <system_error>

using namespace gs::crs;
using gs::core::ErrorCode;

namespace {

namespace fs = std::filesystem;

fs::path make_temp_dir() {
    static int counter = 0;
    const fs::path p = fs::temp_directory_path() / ("gs_t018_" + std::to_string(++counter) + "_" +
                                                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(p);
    return p;
}

void write_text(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << s;
}

// Minimal JSON string escaper for building test documents that embed WKT.
std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c == '\n') { out += "\\n"; continue; }
        if (c == '\r') { out += "\\r"; continue; }
        out.push_back(c);
    }
    return out;
}

const char* kEsriPrjWkt1 =
    "PROJCS[\"WGS_1984_UTM_Zone_13N\",GEOGCS[\"GCS_WGS_1984\","
    "DATUM[\"D_WGS_1984\",SPHEROID[\"WGS_1984\",6378137.0,298.257223563]],"
    "PRIMEM[\"Greenwich\",0.0],UNIT[\"Degree\",0.0174532925199433]],"
    "PROJECTION[\"Transverse_Mercator\"],PARAMETER[\"False_Easting\",500000.0],"
    "PARAMETER[\"False_Northing\",0.0],PARAMETER[\"Central_Meridian\",-105.0],"
    "PARAMETER[\"Scale_Factor\",0.9996],PARAMETER[\"Latitude_Of_Origin\",0.0],"
    "UNIT[\"Meter\",1.0]]";

const char* kCustomEsriPrj =
    "PROJCS[\"MyLocalGrid\",GEOGCS[\"GCS_WGS_1984\",DATUM[\"D_WGS_1984\","
    "SPHEROID[\"WGS_1984\",6378137.0,298.257223563]],PRIMEM[\"Greenwich\",0.0],"
    "UNIT[\"Degree\",0.0174532925199433]],PROJECTION[\"Transverse_Mercator\"],"
    "PARAMETER[\"False_Easting\",12345.0],PARAMETER[\"False_Northing\",678.0],"
    "PARAMETER[\"Central_Meridian\",-105.123],PARAMETER[\"Scale_Factor\",0.9997],"
    "PARAMETER[\"Latitude_Of_Origin\",40.5],UNIT[\"Foot_US\",0.304800609601219]]";

}  // namespace

TEST_CASE("T-018 format names, parsing and path extension mapping", "[t018][sidecars]") {
    REQUIRE(std::string(sidecar_format_name(SidecarFormat::Wkt)) == "wkt");
    REQUIRE(std::string(sidecar_format_name(SidecarFormat::EsriPrj)) == "prj");
    REQUIRE(std::string(sidecar_format_name(SidecarFormat::AuxXml)) == "aux.xml");
    REQUIRE(std::string(sidecar_format_name(SidecarFormat::Gsr2Json)) == "gsr2");
    REQUIRE(std::string(sidecar_format_name(SidecarFormat::GsrLegacyIni)) == "gsr");

    REQUIRE(parse_sidecar_format("WKT2") == SidecarFormat::Wkt);
    REQUIRE(parse_sidecar_format("iso-wkt") == SidecarFormat::Wkt);
    REQUIRE(parse_sidecar_format("ESRI PRJ") == SidecarFormat::EsriPrj);
    REQUIRE(parse_sidecar_format(".aux.xml") == SidecarFormat::AuxXml);
    REQUIRE(parse_sidecar_format("pam") == SidecarFormat::AuxXml);
    REQUIRE(parse_sidecar_format("GSR2") == SidecarFormat::Gsr2Json);
    REQUIRE(parse_sidecar_format("ini") == SidecarFormat::GsrLegacyIni);
    REQUIRE_FALSE(parse_sidecar_format("bogus").has_value());

    REQUIRE(sidecar_format_from_path("a/b/scan.wkt") == SidecarFormat::Wkt);
    REQUIRE(sidecar_format_from_path("grid.PRJ") == SidecarFormat::EsriPrj);
    REQUIRE(sidecar_format_from_path("grid.tif.aux.xml") == SidecarFormat::AuxXml);
    REQUIRE(sidecar_format_from_path("x.xml") == SidecarFormat::AuxXml);
    REQUIRE(sidecar_format_from_path("grid.gsr2") == SidecarFormat::Gsr2Json);
    REQUIRE(sidecar_format_from_path("grid.GSR") == SidecarFormat::GsrLegacyIni);
    REQUIRE_FALSE(sidecar_format_from_path("grid.tif").has_value());
    REQUIRE_FALSE(sidecar_format_from_path("grid").has_value());
}

TEST_CASE("T-018 EPSG CRS normalisation (projected, geographic, feet, PROJ string)", "[t018][sidecars]") {
    SECTION("UTM 13N projected") {
        auto s = sidecar_from_epsg(32613);
        REQUIRE(s.has_value());
        const auto& sc = s.value();
        REQUIRE(sc.epsg == 32613);
        REQUIRE(sc.authority == "EPSG");
        REQUIRE_FALSE(sc.geographic);
        REQUIRE(sc.linear_units == "meter");
        REQUIRE(sc.linear_unit_to_meter == 1.0);
        REQUIRE(sc.proj_unit_name == "metre");
        REQUIRE(sc.name == "WGS 84 / UTM zone 13N");
        REQUIRE(sc.crs_wkt2.rfind("PROJCRS[", 0) == 0);
        REQUIRE(sc.crs_wkt1_esri.find("WGS_1984_UTM_Zone_13N") != std::string::npos);
        REQUIRE(sc.crs_wkt1_esri.find("False_Easting") != std::string::npos);
        REQUIRE(crs_equivalent(sc.crs_wkt2, kEsriPrjWkt1));
    }

    SECTION("Geographic WGS 84") {
        auto s = sidecar_from_epsg(4326);
        REQUIRE(s.has_value());
        const auto& sc = s.value();
        REQUIRE(sc.epsg == 4326);
        REQUIRE(sc.geographic);
        REQUIRE(sc.linear_units == "degree");
        REQUIRE(sc.crs_wkt2.rfind("GEOGCRS[", 0) == 0);
        REQUIRE(sc.crs_wkt1_esri.rfind("GEOGCS[", 0) == 0);
    }

    SECTION("US survey feet state plane zone") {
        auto s = sidecar_from_epsg(2229);
        REQUIRE(s.has_value());
        const auto& sc = s.value();
        REQUIRE(sc.epsg == 2229);
        REQUIRE_FALSE(sc.geographic);
        REQUIRE(sc.linear_units == "US survey foot");
        REQUIRE(std::fabs(sc.linear_unit_to_meter - 0.304800609601219) < 1e-12);
    }

    SECTION("PROJ string with foot units") {
        auto s = sidecar_from_proj_string("+proj=utm +zone=13 +datum=WGS84 +units=us-ft");
        REQUIRE(s.has_value());
        REQUIRE(s.value().linear_units == "US survey foot");
        REQUIRE(s.value().crs_wkt2.rfind("PROJCRS[", 0) == 0);
        auto again = sidecar_from_proj_string("+proj=utm +zone=13 +datum=WGS84 +units=us-ft +type=crs");
        REQUIRE(again.has_value());
        REQUIRE(again.value().crs_wkt2 == s.value().crs_wkt2);
    }

    SECTION("errors") {
        REQUIRE_FALSE(sidecar_from_epsg(0).has_value());
        REQUIRE(sidecar_from_epsg(0).error().code == ErrorCode::InvalidArgument);
        REQUIRE_FALSE(sidecar_from_epsg(9999999).has_value());
        REQUIRE(sidecar_from_epsg(9999999).error().code == ErrorCode::ParseError);
        REQUIRE_FALSE(sidecar_from_proj_string("   ").has_value());
        REQUIRE(sidecar_from_proj_string("").error().code == ErrorCode::InvalidArgument);
        REQUIRE(sidecar_from_proj_string("utm zone 13").error().code == ErrorCode::InvalidArgument);
        REQUIRE(sidecar_from_proj_string("+proj=notaprojection").error().code == ErrorCode::ParseError);
    }
}

TEST_CASE("T-018 parse_wkt accepts WKT1/WKT2/EPSG/PROJ and normalises", "[t018][sidecars]") {
    SECTION("ESRI WKT1 snaps to EPSG:32613 canonical definition") {
        auto s = parse_wkt(kEsriPrjWkt1);
        REQUIRE(s.has_value());
        const auto via_epsg = sidecar_from_epsg(32613);
        REQUIRE(via_epsg.has_value());
        REQUIRE(s.value().crs_wkt2 == via_epsg.value().crs_wkt2);
        REQUIRE(s.value().epsg == 32613);
        REQUIRE(s.value().name == via_epsg.value().name);
        REQUIRE(s.value().linear_units == "meter");
    }

    SECTION("WKT2 round-trips identically") {
        auto base = sidecar_from_epsg(32633);
        REQUIRE(base.has_value());
        auto parsed = parse_wkt(base.value().crs_wkt2);
        REQUIRE(parsed.has_value());
        REQUIRE(parsed.value().crs_wkt2 == base.value().crs_wkt2);
        REQUIRE(parsed.value().epsg == 32633);
    }

    SECTION("GDAL WKT1 with AUTHORITY keeps EPSG identity") {
        const std::string wkt1 =
            "PROJCS[\"WGS 84 / UTM zone 13N\",GEOGCS[\"WGS 84\",DATUM[\"WGS_1984\","
            "SPHEROID[\"WGS 84\",6378137,298.257223563,AUTHORITY[\"EPSG\",\"7030\"]],"
            "AUTHORITY[\"EPSG\",\"6326\"]],PRIMEM[\"Greenwich\",0,AUTHORITY[\"EPSG\",\"8901\"]],"
            "UNIT[\"degree\",0.0174532925199433,AUTHORITY[\"EPSG\",\"9122\"]],"
            "AUTHORITY[\"EPSG\",\"4326\"]],PROJECTION[\"Transverse_Mercator\"],"
            "PARAMETER[\"latitude_of_origin\",0],PARAMETER[\"central_meridian\",-105],"
            "PARAMETER[\"scale_factor\",0.9996],PARAMETER[\"false_easting\",500000],"
            "PARAMETER[\"false_northing\",0],UNIT[\"metre\",1,AUTHORITY[\"EPSG\",\"9001\"]],"
            "AXIS[\"Easting\",EAST],AXIS[\"Northing\",NORTH],AUTHORITY[\"EPSG\",\"32613\"]]";
        auto s = parse_wkt(wkt1);
        REQUIRE(s.has_value());
        REQUIRE(s.value().epsg == 32613);
        auto base = sidecar_from_epsg(32613);
        REQUIRE(base.has_value());
        REQUIRE(s.value().crs_wkt2 == base.value().crs_wkt2);
    }

    SECTION("Authority identifier spellings") {
        auto a = parse_wkt("EPSG:4326");
        auto b = parse_wkt("epsg::4326");
        auto c = parse_wkt("urn:ogc:def:crs:EPSG::4326");
        auto d = parse_wkt("4326");
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        REQUIRE(c.has_value());
        REQUIRE(d.has_value());
        REQUIRE(a.value().crs_wkt2 == b.value().crs_wkt2);
        REQUIRE(a.value().crs_wkt2 == c.value().crs_wkt2);
        REQUIRE(a.value().crs_wkt2 == d.value().crs_wkt2);
    }

    SECTION("Custom non-EPSG CRS keeps its identity and parameters") {
        auto s = parse_wkt(kCustomEsriPrj);
        REQUIRE(s.has_value());
        const auto& sc = s.value();
        REQUIRE_FALSE(sc.epsg.has_value());
        REQUIRE(sc.authority.empty());
        REQUIRE(sc.name == "MyLocalGrid");
        REQUIRE_FALSE(sc.geographic);
        REQUIRE(sc.linear_units == "US survey foot");
        REQUIRE(sc.crs_wkt2.find("MyLocalGrid") != std::string::npos);
        REQUIRE(sc.crs_wkt2.find("12345") != std::string::npos);
        REQUIRE(sc.crs_wkt1_esri.find("MyLocalGrid") != std::string::npos);
        REQUIRE(sc.crs_wkt1_esri.find("40.5") != std::string::npos);
    }

    SECTION("Rejections") {
        REQUIRE(parse_wkt("").error().code == ErrorCode::InvalidArgument);
        REQUIRE(parse_wkt("   \n\t ").error().code == ErrorCode::InvalidArgument);
        REQUIRE(parse_wkt("not a wkt at all").error().code == ErrorCode::ParseError);
        REQUIRE(parse_wkt("{ \"a\": 1 }").error().code == ErrorCode::ParseError);
        REQUIRE(parse_wkt("PROJCS[\"broken\"").error().code == ErrorCode::ParseError);
        REQUIRE(parse_wkt("+proj=nope").error().code == ErrorCode::ParseError);
        REQUIRE(parse_wkt("EPSG:9999999").error().code == ErrorCode::ParseError);
    }
}

TEST_CASE("T-018 lossless round-trip across WKT2, PRJ, AUX.XML and JSON gsr2", "[t018][sidecars]") {
    for (int code : {32613, 32633, 4326, 2229, 27700}) {
        INFO("EPSG:" << code);
        auto base_r = sidecar_from_epsg(code);
        REQUIRE(base_r.has_value());
        const SpatialReferenceSidecar& base = base_r.value();

        // --- .wkt ---
        auto wkt_text = serialize_wkt(base);
        REQUIRE(wkt_text.has_value());
        auto from_wkt = parse_wkt(wkt_text.value());
        REQUIRE(from_wkt.has_value());
        REQUIRE(from_wkt.value().crs_wkt2 == base.crs_wkt2);
        REQUIRE(from_wkt.value().epsg == base.epsg);

        // --- .prj (ESRI WKT1) ---
        auto prj_text = serialize_prj(base);
        REQUIRE(prj_text.has_value());
        const char* expected_prefix = base.geographic ? "GEOGCS[" : "PROJCS[";
        REQUIRE(prj_text.value().rfind(expected_prefix, 0) == 0);
        REQUIRE(prj_text.value().find('\n') == prj_text.value().size() - 1);
        auto from_prj = parse_prj(prj_text.value());
        REQUIRE(from_prj.has_value());
        REQUIRE(from_prj.value().crs_wkt2 == base.crs_wkt2);
        REQUIRE(from_prj.value().epsg == base.epsg);
        REQUIRE(from_prj.value().linear_units == base.linear_units);
        REQUIRE(from_prj.value().geographic == base.geographic);

        // Second generation: re-serialise and compare byte-for-byte.
        auto prj_text2 = serialize_prj(from_prj.value());
        REQUIRE(prj_text2.has_value());
        REQUIRE(prj_text2.value() == prj_text.value());

        // --- .aux.xml ---
        auto xml_text = serialize_aux_xml(base);
        REQUIRE(xml_text.has_value());
        REQUIRE(xml_text.value().find("<PAMDataset>") != std::string::npos);
        REQUIRE(xml_text.value().find("<SRS") != std::string::npos);
        auto from_xml = parse_aux_xml(xml_text.value());
        REQUIRE(from_xml.has_value());
        REQUIRE(from_xml.value().crs_wkt2 == base.crs_wkt2);
        REQUIRE(from_xml.value().epsg == base.epsg);
        auto xml_text2 = serialize_aux_xml(from_xml.value());
        REQUIRE(xml_text2.has_value());
        REQUIRE(xml_text2.value() == xml_text.value());

        // --- .gsr2 JSON ---
        auto json_text = serialize_gsr2_json(base);
        REQUIRE(json_text.has_value());
        REQUIRE(json_text.value().find("\"format\": \"gsr2\"") != std::string::npos);
        REQUIRE(json_text.value().find("\"version\": 2") != std::string::npos);
        REQUIRE(json_text.value().find("\"crs_wkt2\"") != std::string::npos);
        REQUIRE(json_text.value().find("\"linear_units\"") != std::string::npos);
        auto from_json = parse_gsr2_json(json_text.value());
        REQUIRE(from_json.has_value());
        REQUIRE(from_json.value().crs_wkt2 == base.crs_wkt2);
        REQUIRE(from_json.value().epsg == base.epsg);
        REQUIRE(from_json.value().authority == base.authority);
        REQUIRE(from_json.value().name == base.name);
        REQUIRE(from_json.value().geographic == base.geographic);
        REQUIRE(from_json.value().linear_units == base.linear_units);
        REQUIRE(from_json.value().linear_unit_to_meter == base.linear_unit_to_meter);
        REQUIRE(from_json.value().proj_unit_name == base.proj_unit_name);
        auto json_text2 = serialize_gsr2_json(from_json.value());
        REQUIRE(json_text2.has_value());
        REQUIRE(json_text2.value() == json_text.value());

        // --- .gsr legacy INI ---
        auto ini_text = serialize_gsr_ini(base);
        REQUIRE(ini_text.has_value());
        REQUIRE(ini_text.value().find("[Coordinate System]") != std::string::npos);
        REQUIRE(ini_text.value().find("WKT=") != std::string::npos);
        auto from_ini = parse_gsr_ini(ini_text.value());
        REQUIRE(from_ini.has_value());
        REQUIRE(from_ini.value().epsg == base.epsg);
        // INI stores ESRI WKT1; the CRS must be equivalent and snap back to the
        // same canonical definition.
        REQUIRE(from_ini.value().crs_wkt2 == base.crs_wkt2);
        auto ini_text2 = serialize_gsr_ini(from_ini.value());
        REQUIRE(ini_text2.has_value());
        REQUIRE(ini_text2.value() == ini_text.value());
    }
}

TEST_CASE("T-018 custom non-EPSG CRS lossless across all formats", "[t018][sidecars]") {
    auto base_r = parse_wkt(kCustomEsriPrj);
    REQUIRE(base_r.has_value());
    const SpatialReferenceSidecar base = base_r.value();
    REQUIRE_FALSE(base.epsg.has_value());

    // WKT2
    auto from_wkt = parse_wkt(serialize_wkt(base).value());
    REQUIRE(from_wkt.has_value());
    REQUIRE(from_wkt.value().crs_wkt2 == base.crs_wkt2);
    REQUIRE_FALSE(from_wkt.value().epsg.has_value());
    REQUIRE(from_wkt.value().name == "MyLocalGrid");

    // PRJ (ESRI WKT1 does not carry EPSG unit authority tags, so verify semantic
    // equivalence and byte-for-byte 2nd-generation PRJ stability)
    auto prj = serialize_prj(base);
    REQUIRE(prj.has_value());
    auto from_prj = parse_prj(prj.value());
    REQUIRE(from_prj.has_value());
    REQUIRE(crs_equivalent(from_prj.value().crs_wkt2, base.crs_wkt2));
    REQUIRE(from_prj.value().name == base.name);
    REQUIRE(from_prj.value().linear_units == base.linear_units);
    REQUIRE(serialize_prj(from_prj.value()).value() == prj.value());

    // AUX.XML
    auto xml = serialize_aux_xml(base);
    REQUIRE(xml.has_value());
    auto from_xml = parse_aux_xml(xml.value());
    REQUIRE(from_xml.has_value());
    REQUIRE(from_xml.value().crs_wkt2 == base.crs_wkt2);

    // JSON gsr2
    auto json = serialize_gsr2_json(base);
    REQUIRE(json.has_value());
    REQUIRE(json.value().find("\"epsg\"") == std::string::npos);  // omitted for custom CRS
    auto from_json = parse_gsr2_json(json.value());
    REQUIRE(from_json.has_value());
    REQUIRE(from_json.value().crs_wkt2 == base.crs_wkt2);
    REQUIRE(from_json.value().linear_units == "US survey foot");
    REQUIRE(serialize_gsr2_json(from_json.value()).value() == json.value());

    // INI (legacy INI embeds ESRI WKT1, so check semantic equivalence and
    // 2nd-generation byte stability)
    auto ini = serialize_gsr_ini(base);
    REQUIRE(ini.has_value());
    REQUIRE(ini.value().find("EPSG=") == std::string::npos);
    auto from_ini = parse_gsr_ini(ini.value());
    REQUIRE(from_ini.has_value());
    REQUIRE(crs_equivalent(from_ini.value().crs_wkt2, base.crs_wkt2));
    REQUIRE(from_ini.value().name == base.name);
    REQUIRE(from_ini.value().linear_units == "US survey foot");
    REQUIRE(serialize_gsr_ini(from_ini.value()).value() == ini.value());
}

TEST_CASE("T-018 gsr2 JSON warp section with control points round-trips", "[t018][sidecars]") {
    auto base = sidecar_from_epsg(32613);
    REQUIRE(base.has_value());
    SpatialReferenceSidecar sc = base.value();
    sc.warp.method = "Affine";
    sc.warp.control_points = {
        {"GCP1", 0.0, 0.0, 500000.0, 4400000.0},
        {"GCP2", 100.5, -25.25, 500100.5, 4399974.75},
        {"", 1.0e-9, 3.5e9, -1234.5, 0.125},
    };

    auto json = serialize_gsr2_json(sc);
    REQUIRE(json.has_value());
    REQUIRE(json.value().find("\"method\": \"Affine\"") != std::string::npos);
    REQUIRE(json.value().find("\"GCP1\"") != std::string::npos);
    REQUIRE(json.value().find("\"src_x\"") != std::string::npos);
    REQUIRE(json.value().find("\"dst_y\": 4400000") != std::string::npos);

    auto back = parse_gsr2_json(json.value());
    REQUIRE(back.has_value());
    REQUIRE(back.value().warp.method == "Affine");
    REQUIRE(back.value().warp.control_points.size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& a = sc.warp.control_points[i];
        const auto& b = back.value().warp.control_points[i];
        REQUIRE(b.id == a.id);
        REQUIRE(b.src_x == a.src_x);
        REQUIRE(b.src_y == a.src_y);
        REQUIRE(b.dst_x == a.dst_x);
        REQUIRE(b.dst_y == a.dst_y);
    }
    // Exact JSON double round-trip (nlohmann serialises shortest round-trip).
    REQUIRE(serialize_gsr2_json(back.value()).value() == json.value());

    // INI warp round-trip
    auto ini = serialize_gsr_ini(sc);
    REQUIRE(ini.has_value());
    REQUIRE(ini.value().find("Method=Affine") != std::string::npos);
    REQUIRE(ini.value().find("ControlPoint=GCP1,") != std::string::npos);
    REQUIRE(ini.value().find("ControlPoint=GCP2,100.5,-25.25,500100.5,4399974.75") != std::string::npos);
    auto back_ini = parse_gsr_ini(ini.value());
    REQUIRE(back_ini.has_value());
    REQUIRE(back_ini.value().warp.method == "Affine");
    REQUIRE(back_ini.value().warp.control_points.size() == 3);
    const auto& cp2 = back_ini.value().warp.control_points[1];
    REQUIRE(cp2.id == "GCP2");
    REQUIRE(cp2.src_x == 100.5);
    REQUIRE(cp2.dst_y == 4399974.75);

    // Non-finite control point is rejected on serialisation
    SpatialReferenceSidecar bad = sc;
    bad.warp.control_points[0].src_x = std::nan("");
    REQUIRE(serialize_gsr2_json(bad).error().code == ErrorCode::InvalidArgument);
    REQUIRE(serialize_gsr_ini(bad).error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-018 gsr2 JSON schema handling and errors", "[t018][sidecars]") {
    const std::string minimal =
        "{\n"
        "  \"format\": \"gsr2\",\n"
        "  \"version\": 2,\n"
        "  \"crs_wkt2\": \"" + json_escape(kEsriPrjWkt1) + "\",\n"
        "  \"epsg\": 32613,\n"
        "  \"linear_units\": \"meter\"\n"
        "}";
    auto r = parse_gsr2_json(minimal);
    REQUIRE(r.has_value());
    REQUIRE(r.value().epsg == 32613);
    auto base = sidecar_from_epsg(32613);
    REQUIRE(base.has_value());
    REQUIRE(r.value().crs_wkt2 == base.value().crs_wkt2);
    REQUIRE(r.value().warp.method == "Affine");
    REQUIRE(r.value().warp.control_points.empty());

    SECTION("unknown keys ignored, version 1 accepted") {
        const std::string v1 =
            "{ \"format\": \"gsr2\", \"version\": 1, \"epsg\": \"EPSG:32613\", "
            "\"future_key\": [1,2,3], \"warp\": { \"method\": \"ThinPlateSpline\", \"extra\": true } }";
        auto s = parse_gsr2_json(v1);
        REQUIRE(s.has_value());
        REQUIRE(s.value().epsg == 32613);
        REQUIRE(s.value().warp.method == "ThinPlateSpline");
        REQUIRE(s.value().crs_wkt2 == base.value().crs_wkt2);
    }

    SECTION("epsg-only document builds the CRS") {
        auto s = parse_gsr2_json("{ \"format\": \"gsr2\", \"version\": 2, \"epsg\": 4326 }");
        REQUIRE(s.has_value());
        REQUIRE(s.value().epsg == 4326);
        auto g = sidecar_from_epsg(4326);
        REQUIRE(g.has_value());
        REQUIRE(s.value().crs_wkt2 == g.value().crs_wkt2);
    }

    SECTION("crs_wkt fallback key and mismatching declared epsg") {
        const std::string mism =
            "{ \"format\": \"gsr2\", \"version\": 2, \"crs_wkt\": \"" + json_escape(kEsriPrjWkt1) +
            "\", \"epsg\": 4326 }";
        auto s = parse_gsr2_json(mism);
        REQUIRE_FALSE(s.has_value());
        REQUIRE(s.error().code == ErrorCode::CrsMismatch);
    }

    SECTION("malformed / unsupported") {
        auto bad_json = parse_gsr2_json("{ not json");
        REQUIRE_FALSE(bad_json.has_value());
        REQUIRE(bad_json.error().code == ErrorCode::ParseError);

        auto not_object = parse_gsr2_json("[1, 2, 3]");
        REQUIRE(not_object.error().code == ErrorCode::ParseError);

        auto no_format = parse_gsr2_json("{ \"version\": 2, \"epsg\": 4326 }");
        REQUIRE(no_format.error().code == ErrorCode::ParseError);

        auto wrong_format = parse_gsr2_json("{ \"format\": \"other\", \"version\": 2, \"epsg\": 4326 }");
        REQUIRE(wrong_format.error().code == ErrorCode::UnsupportedFormat);

        auto no_version = parse_gsr2_json("{ \"format\": \"gsr2\", \"epsg\": 4326 }");
        REQUIRE(no_version.error().code == ErrorCode::ParseError);

        auto bad_version = parse_gsr2_json("{ \"format\": \"gsr2\", \"version\": 99, \"epsg\": 4326 }");
        REQUIRE(bad_version.error().code == ErrorCode::UnsupportedFormat);

        auto string_version = parse_gsr2_json("{ \"format\": \"gsr2\", \"version\": \"2\", \"epsg\": 4326 }");
        REQUIRE(string_version.error().code == ErrorCode::ParseError);

        auto no_crs = parse_gsr2_json("{ \"format\": \"gsr2\", \"version\": 2 }");
        REQUIRE(no_crs.error().code == ErrorCode::ParseError);

        auto bad_epsg = parse_gsr2_json("{ \"format\": \"gsr2\", \"version\": 2, \"epsg\": -5 }");
        REQUIRE(bad_epsg.error().code == ErrorCode::InvalidArgument);

        auto bad_warp = parse_gsr2_json(
            "{ \"format\": \"gsr2\", \"version\": 2, \"epsg\": 4326, \"warp\": [] }");
        REQUIRE(bad_warp.error().code == ErrorCode::ParseError);

        auto bad_cp = parse_gsr2_json(
            "{ \"format\": \"gsr2\", \"version\": 2, \"epsg\": 4326, "
            "\"warp\": { \"method\": \"Affine\", \"control_points\": [ { \"id\": \"A\", \"src_x\": 0 } ] } }");
        REQUIRE(bad_cp.error().code == ErrorCode::ParseError);

        auto bad_cp_type = parse_gsr2_json(
            "{ \"format\": \"gsr2\", \"version\": 2, \"epsg\": 4326, "
            "\"warp\": { \"control_points\": [ { \"id\": 7, \"src_x\": 0, \"src_y\": 0, \"dst_x\": 0, \"dst_y\": 0 } ] } }");
        REQUIRE(bad_cp_type.error().code == ErrorCode::ParseError);
    }

    SECTION("invalid CRS text inside gsr2") {
        auto bad = parse_gsr2_json("{ \"format\": \"gsr2\", \"version\": 2, \"crs_wkt2\": \"garbage\" }");
        REQUIRE(bad.error().code == ErrorCode::ParseError);
    }
}

TEST_CASE("T-018 legacy INI .gsr/.gsr2 parsing", "[t018][sidecars]") {
    SECTION("WKT= key with ESRI WKT1") {
        const std::string ini = std::string("[Coordinate System]\n") + "Name=WGS 84 / UTM zone 13N\n" +
                                "EPSG=32613\n" + "WKT=" + kEsriPrjWkt1 + "\n";
        auto s = parse_gsr_ini(ini);
        REQUIRE(s.has_value());
        auto base = sidecar_from_epsg(32613);
        REQUIRE(base.has_value());
        REQUIRE(s.value().epsg == 32613);
        REQUIRE(s.value().crs_wkt2 == base.value().crs_wkt2);
    }

    SECTION("quoted WKT and CRLF line endings and comments") {
        const std::string ini = "; Golden Software sidecar\r\n"
                                "[Coordinate System]\r\n"
                                "Name = \"WGS 84 / UTM zone 13N\"\r\n"
                                "WKT=\"" + std::string(kEsriPrjWkt1) + "\"\r\n";
        auto s = parse_gsr_ini(ini);
        REQUIRE(s.has_value());
        REQUIRE(s.value().epsg == 32613);
    }

    SECTION("EPSG-only key, PROJ= key, WKT2 key") {
        auto by_code = parse_gsr_ini("[Coordinate System]\nEPSG=4326\n");
        REQUIRE(by_code.has_value());
        REQUIRE(by_code.value().epsg == 4326);

        auto by_proj = parse_gsr_ini("[Coordinate System]\nPROJ=+proj=utm +zone=13 +datum=WGS84 +units=m\n");
        REQUIRE(by_proj.has_value());
        REQUIRE(by_proj.value().epsg == 32613);

        auto base = sidecar_from_epsg(32613);
        REQUIRE(base.has_value());
        const std::string wkt2_inline = serialize_wkt(base.value()).value();
        // multi-line WKT2 value continues until next key/section line
        const std::string ini =
            "[Coordinate System]\nCRS_WKT2=" + wkt2_inline.substr(0, wkt2_inline.size() - 1) + "\n";
        auto by_wkt2 = parse_gsr_ini(ini);
        REQUIRE(by_wkt2.has_value());
        REQUIRE(by_wkt2.value().epsg == 32613);
        REQUIRE(by_wkt2.value().crs_wkt2 == base.value().crs_wkt2);
    }

    SECTION("control point whitespace separated and defaults") {
        auto s = parse_gsr_ini("EPSG=32613\n[Warp]\nMethod=SecondOrderPolynomial\n"
                               "ControlPoint=G1 10.5 20.25 500010.5 4400020.25\n");
        REQUIRE(s.has_value());
        REQUIRE(s.value().warp.method == "SecondOrderPolynomial");
        REQUIRE(s.value().warp.control_points.size() == 1);
        REQUIRE(s.value().warp.control_points[0].id == "G1");
        REQUIRE(s.value().warp.control_points[0].dst_y == 4400020.25);
    }

    SECTION("errors") {
        REQUIRE(parse_gsr_ini("").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("[Coordinate System]\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("WKT=\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("EPSG=notanumber\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("garbage line without equals\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("[Coordinate System\nWKT=foo\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("EPSG=4326\nControlPoint=bad,1,2,3\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("EPSG=4326\nControlPoint=A,1,2,3,4,5\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("EPSG=4326\nControlPoint=A,x,2,3,4\n").error().code == ErrorCode::ParseError);
        REQUIRE(parse_gsr_ini("EPSG=9999999\n").error().code == ErrorCode::ParseError);
    }
}

TEST_CASE("T-018 parse_gsr autodetects JSON vs INI", "[t018][sidecars]") {
    auto base = sidecar_from_epsg(32613);
    REQUIRE(base.has_value());

    auto from_json_text = parse_gsr(serialize_gsr2_json(base.value()).value());
    REQUIRE(from_json_text.has_value());
    REQUIRE(from_json_text.value().epsg == 32613);

    auto from_ini_text = parse_gsr(serialize_gsr_ini(base.value()).value());
    REQUIRE(from_ini_text.has_value());
    REQUIRE(from_ini_text.value().epsg == 32613);

    REQUIRE(parse_gsr("").error().code == ErrorCode::InvalidArgument);
    REQUIRE(parse_gsr("<xml/>").error().code == ErrorCode::ParseError);
    REQUIRE(parse_gsr("{ broken").error().code == ErrorCode::ParseError);
}

TEST_CASE("T-018 aux.xml parsing edge cases (entities, attribute, no SRS)", "[t018][sidecars]") {
    SECTION("entities are decoded") {
        const std::string xml =
            "<PAMDataset>\n"
            "  <SRS dataAxisToSRSAxisMapping=\"1,2\">"
            "GEOGCS[&quot;WGS 84&quot;,DATUM[&quot;WGS_1984&quot;,"
            "SPHEROID[&quot;WGS 84&quot;,6378137,298.257223563]],"
            "PRIMEM[&quot;Greenwich&quot;,0],UNIT[&quot;degree&quot;,0.0174532925199433]]"
            "</SRS>\n"
            "</PAMDataset>\n";
        auto s = parse_aux_xml(xml);
        REQUIRE(s.has_value());
        REQUIRE(s.value().geographic);
        REQUIRE(s.value().epsg == 4326);
    }

    SECTION("uppercase tags and numeric entities") {
        const std::string xml =
            "<PAMDataset><SRS>GEOGCS[&#34;WGS 84&#34;,DATUM[&#34;WGS_1984&#34;,"
            "SPHEROID[&#34;WGS 84&#34;,6378137,298.257223563]],"
            "PRIMEM[&#34;Greenwich&#34;,0],UNIT[&#34;degree&#34;,0.0174532925199433]]</SRS></PAMDataset>";
        auto s = parse_aux_xml(xml);
        REQUIRE(s.has_value());
        REQUIRE(s.value().epsg == 4326);
    }

    SECTION("wkt2 content in <SRS>") {
        auto base = sidecar_from_epsg(32613);
        REQUIRE(base.has_value());
        auto xml = serialize_aux_xml(base.value());
        REQUIRE(xml.has_value());
        auto back = parse_aux_xml(xml.value());
        REQUIRE(back.has_value());
        REQUIRE(back.value().crs_wkt2 == base.value().crs_wkt2);
    }

    SECTION("errors") {
        REQUIRE(parse_aux_xml("not xml").error().code == ErrorCode::ParseError);
        REQUIRE(parse_aux_xml("<PAMDataset/>").error().code == ErrorCode::ParseError);
        REQUIRE(parse_aux_xml("<PAMDataset><SRS></SRS></PAMDataset>").error().code == ErrorCode::ParseError);
        REQUIRE(parse_aux_xml("<PAMDataset><SRS>garbage</SRS></PAMDataset>").error().code == ErrorCode::ParseError);
        REQUIRE(parse_aux_xml("<PAMDataset><SRS>garbage</PAMDataset>").error().code == ErrorCode::ParseError);
        REQUIRE(parse_aux_xml("<PAMDataset><SRS dataAxisToSRSAxisMapping=\"1,2\"/>").error().code == ErrorCode::ParseError);
        // <SRSFoo> must not be treated as <SRS>
        REQUIRE(parse_aux_xml("<PAMDataset><SRSFoo>GEOGCS[\"WGS 84\"]</SRSFoo></PAMDataset>").error().code ==
                ErrorCode::ParseError);
    }
}

TEST_CASE("T-018 file I/O round-trips for every extension, auto-detect and errors", "[t018][sidecars]") {
    const fs::path dir = make_temp_dir();
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } cleanup{dir};

    auto base_r = sidecar_from_epsg(32613);
    REQUIRE(base_r.has_value());
    SpatialReferenceSidecar sc = base_r.value();
    sc.warp.method = "ThinPlateSpline";
    sc.warp.control_points = {{"GCP1", 0.0, 0.0, 500000.0, 4400000.0}};

    SECTION("each extension writes and reads back losslessly") {
        for (const char* name : {"grid.wkt", "grid.prj", "grid.tif.aux.xml", "grid.gsr2", "grid.gsr"}) {
            INFO(name);
            const fs::path p = dir / name;
            auto wr = write_sidecar(p, sc);
            REQUIRE(wr.has_value());
            REQUIRE(fs::exists(p));
            auto rd = read_sidecar(p);
            REQUIRE(rd.has_value());
            REQUIRE(rd.value().crs_wkt2 == sc.crs_wkt2);
            REQUIRE(rd.value().epsg == sc.epsg);
            REQUIRE(rd.value().authority == sc.authority);
            REQUIRE(rd.value().linear_units == sc.linear_units);
            if (std::string(name) == "grid.gsr2" || std::string(name) == "grid.gsr") {
                REQUIRE(rd.value().warp.method == "ThinPlateSpline");
                REQUIRE(rd.value().warp.control_points.size() == 1);
                REQUIRE(rd.value().warp.control_points[0].dst_y == 4400000.0);
            }
        }
    }

    SECTION("legacy INI content stored under .gsr2 extension is detected") {
        const fs::path p = dir / "legacy.gsr2";
        write_text(p, "[Coordinate System]\nWKT=" + std::string(kEsriPrjWkt1) + "\n");
        auto rd = read_sidecar(p);
        REQUIRE(rd.has_value());
        REQUIRE(rd.value().epsg == 32613);
        REQUIRE(rd.value().crs_wkt2 == sc.crs_wkt2);
    }

    SECTION("JSON content stored under .gsr extension is detected") {
        const fs::path p = dir / "modern.gsr";
        auto json = serialize_gsr2_json(sc);
        REQUIRE(json.has_value());
        write_text(p, json.value());
        auto rd = read_sidecar(p);
        REQUIRE(rd.has_value());
        REQUIRE(rd.value().epsg == 32613);
        REQUIRE(rd.value().warp.control_points.size() == 1);
    }

    SECTION("BOM prefixed files are handled") {
        const fs::path p = dir / "bom.wkt";
        auto wkt = serialize_wkt(sc);
        REQUIRE(wkt.has_value());
        write_text(p, "\xEF\xBB\xBF" + wkt.value());
        auto rd = read_sidecar(p);
        REQUIRE(rd.has_value());
        REQUIRE(rd.value().crs_wkt2 == sc.crs_wkt2);

        const fs::path pj = dir / "bom.gsr2";
        auto json = serialize_gsr2_json(sc);
        REQUIRE(json.has_value());
        write_text(pj, "\xEF\xBB\xBF" + json.value());
        auto rdj = read_sidecar(pj);
        REQUIRE(rdj.has_value());
        REQUIRE(rdj.value().epsg == 32613);
    }

    SECTION("unknown extension content autodetection") {
        const fs::path pj = dir / "sidecar.dat";
        auto json = serialize_gsr2_json(sc);
        REQUIRE(json.has_value());
        write_text(pj, json.value());
        auto rd = read_sidecar(pj);
        REQUIRE(rd.has_value());
        REQUIRE(rd.value().epsg == 32613);

        const fs::path px = dir / "pam.dat";
        auto xml = serialize_aux_xml(sc);
        REQUIRE(xml.has_value());
        write_text(px, xml.value());
        auto rdx = read_sidecar(px);
        REQUIRE(rdx.has_value());
        REQUIRE(rdx.value().epsg == 32613);

        const fs::path pw = dir / "crs.dat";
        auto wkt = serialize_wkt(sc);
        REQUIRE(wkt.has_value());
        write_text(pw, wkt.value());
        auto rdw = read_sidecar(pw);
        REQUIRE(rdw.has_value());
        REQUIRE(rdw.value().crs_wkt2 == sc.crs_wkt2);

        const fs::path pi = dir / "ini.dat";
        auto ini = serialize_gsr_ini(sc);
        REQUIRE(ini.has_value());
        write_text(pi, ini.value());
        auto rdi = read_sidecar(pi);
        REQUIRE(rdi.has_value());
        REQUIRE(rdi.value().epsg == 32613);
    }

    SECTION("nested directory is created on write") {
        const fs::path p = dir / "sub" / "dir" / "crs.prj";
        auto wr = write_sidecar(p, sc);
        REQUIRE(wr.has_value());
        auto rd = read_sidecar(p);
        REQUIRE(rd.has_value());
        REQUIRE(rd.value().crs_wkt2 == sc.crs_wkt2);
    }

    SECTION("read errors") {
        auto missing = read_sidecar(dir / "does_not_exist.wkt");
        REQUIRE_FALSE(missing.has_value());
        REQUIRE(missing.error().code == ErrorCode::FileNotFound);

        auto is_dir = read_sidecar(dir);
        REQUIRE_FALSE(is_dir.has_value());
        REQUIRE(is_dir.error().code == ErrorCode::InvalidArgument);

        const fs::path bad = dir / "bad.prj";
        write_text(bad, "garbage");
        auto rb = read_sidecar(bad);
        REQUIRE(rb.error().code == ErrorCode::ParseError);

        const fs::path empty = dir / "empty.wkt";
        write_text(empty, "  \n ");
        auto re = read_sidecar(empty);
        REQUIRE(re.error().code == ErrorCode::InvalidArgument);
    }

    SECTION("write errors") {
        SpatialReferenceSidecar no_crs;
        REQUIRE(write_sidecar(dir / "x.wkt", no_crs).error().code == ErrorCode::InvalidArgument);
        REQUIRE(write_sidecar(dir / "x.tif", sc).error().code == ErrorCode::UnsupportedFormat);
        REQUIRE(write_sidecar(dir / "noext", sc).error().code == ErrorCode::UnsupportedFormat);

        SpatialReferenceSidecar bad_wkt;
        bad_wkt.crs_wkt2 = "not a crs";
        REQUIRE(write_sidecar(dir / "bad.wkt", bad_wkt).error().code == ErrorCode::ParseError);

        SpatialReferenceSidecar bad_cp = sc;
        bad_cp.warp.control_points[0].dst_x = std::nan("");
        REQUIRE(write_sidecar(dir / "badcp.gsr2", bad_cp).error().code == ErrorCode::InvalidArgument);
    }
}

TEST_CASE("T-018 generic dispatch serialize_sidecar / parse_sidecar_text", "[t018][sidecars]") {
    auto base = sidecar_from_epsg(2229);
    REQUIRE(base.has_value());

    struct Case {
        SidecarFormat fmt;
        std::string marker;
    };
    const Case cases[] = {
        {SidecarFormat::Wkt, "PROJCRS["},
        {SidecarFormat::EsriPrj, "PROJCS["},
        {SidecarFormat::AuxXml, "<PAMDataset>"},
        {SidecarFormat::Gsr2Json, "\"format\": \"gsr2\""},
        {SidecarFormat::GsrLegacyIni, "[Coordinate System]"},
    };
    for (const Case& c : cases) {
        INFO(sidecar_format_name(c.fmt));
        auto text = serialize_sidecar(base.value(), c.fmt);
        REQUIRE(text.has_value());
        REQUIRE(text.value().find(c.marker) != std::string::npos);
        auto back = parse_sidecar_text(text.value(), c.fmt);
        REQUIRE(back.has_value());
        REQUIRE(back.value().epsg == 2229);
        REQUIRE(back.value().crs_wkt2 == base.value().crs_wkt2);
        REQUIRE(back.value().linear_units == "US survey foot");
    }
}

TEST_CASE("T-018 to_wkt2 / to_esri_wkt / crs_equivalent helpers", "[t018][sidecars]") {
    auto base = sidecar_from_epsg(32613);
    REQUIRE(base.has_value());

    auto wkt2 = to_wkt2(base.value());
    REQUIRE(wkt2.has_value());
    REQUIRE(wkt2.value() == base.value().crs_wkt2 + "\n");

    auto esri = to_esri_wkt(base.value());
    REQUIRE(esri.has_value());
    REQUIRE(esri.value().rfind("PROJCS[", 0) == 0);
    REQUIRE(esri.value().find("WGS_1984_UTM_Zone_13N") != std::string::npos);

    REQUIRE(crs_equivalent(base.value().crs_wkt2, kEsriPrjWkt1));
    REQUIRE(crs_equivalent(kEsriPrjWkt1, base.value().crs_wkt2));
    REQUIRE_FALSE(crs_equivalent(kEsriPrjWkt1, kCustomEsriPrj));
    REQUIRE_FALSE(crs_equivalent("garbage", base.value().crs_wkt2));
    REQUIRE_FALSE(crs_equivalent(base.value().crs_wkt2, "garbage"));

    // Empty sidecar -> InvalidArgument
    SpatialReferenceSidecar empty;
    REQUIRE(to_wkt2(empty).error().code == ErrorCode::InvalidArgument);
    REQUIRE(to_esri_wkt(empty).error().code == ErrorCode::InvalidArgument);
    REQUIRE(serialize_wkt(empty).error().code == ErrorCode::InvalidArgument);
    REQUIRE(serialize_prj(empty).error().code == ErrorCode::InvalidArgument);
    REQUIRE(serialize_aux_xml(empty).error().code == ErrorCode::InvalidArgument);
    REQUIRE(serialize_gsr2_json(empty).error().code == ErrorCode::InvalidArgument);
    REQUIRE(serialize_gsr_ini(empty).error().code == ErrorCode::InvalidArgument);

    // Sidecar with only ESRI WKT1 still normalises (no crs_wkt2 set).
    SpatialReferenceSidecar only_prj;
    only_prj.crs_wkt1_esri = kEsriPrjWkt1;
    auto n = to_wkt2(only_prj);
    REQUIRE(n.has_value());
    REQUIRE(n.value() == base.value().crs_wkt2 + "\n");
}

TEST_CASE("T-018 multi-line and pretty-printed WKT input is accepted", "[t018][sidecars]") {
    auto base = sidecar_from_epsg(32613);
    REQUIRE(base.has_value());
    // The canonical PROJ WKT2 export is pretty-printed across several lines.
    REQUIRE(base.value().crs_wkt2.find('\n') != std::string::npos);

    auto parsed = parse_wkt("  \n" + base.value().crs_wkt2 + "\n  ");
    REQUIRE(parsed.has_value());
    REQUIRE(parsed.value().crs_wkt2 == base.value().crs_wkt2);

    auto xml = serialize_aux_xml(base.value());
    REQUIRE(xml.has_value());
    auto from_xml = parse_aux_xml("\xEF\xBB\xBF" + xml.value());
    REQUIRE(from_xml.has_value());
    REQUIRE(from_xml.value().crs_wkt2 == base.value().crs_wkt2);
}

TEST_CASE("T-018 geographic ESRI WKT1 snaps back with correct axis order", "[t018][sidecars]") {
    auto g = sidecar_from_epsg(4326);
    REQUIRE(g.has_value());
    auto prj = serialize_prj(g.value());
    REQUIRE(prj.has_value());
    auto back = parse_prj(prj.value());
    REQUIRE(back.has_value());
    // ESRI WKT1 drops the authority and swaps geographic axis order; the
    // snapper must restore the exact canonical WGS 84 definition.
    REQUIRE(back.value().epsg == 4326);
    REQUIRE(back.value().crs_wkt2 == g.value().crs_wkt2);
    REQUIRE(back.value().geographic);

    auto json = serialize_gsr2_json(g.value());
    REQUIRE(json.has_value());
    auto from_json = parse_gsr2_json(json.value());
    REQUIRE(from_json.has_value());
    REQUIRE(from_json.value().crs_wkt2 == g.value().crs_wkt2);
    REQUIRE(from_json.value().linear_units == "degree");
}
