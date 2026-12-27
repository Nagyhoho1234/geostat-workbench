#pragma once
// =============================================================================
//  gs_crs/sidecars.hpp — Spatial reference sidecar I/O (Task T-018,
//  Spec Ch. 27, Doc 04 §4).
//
//  Reads and writes the five spatial-reference sidecar flavours:
//
//    * `.wkt`      — ISO WKT2:2019 (canonical form, exported via PROJ 9)
//    * `.prj`      — ESRI WKT1 (exported via PROJ 9 / PJ_WKT1_ESRI)
//    * `.aux.xml`  — GDAL PAM sidecar ( <PAMDataset><SRS ...>WKT</SRS> )
//    * `.gsr2`     — versioned JSON sidecar (format "gsr2", version 2)
//    * `.gsr`/.gsr2 — legacy Golden Software INI-style text sidecar
//                    (`[Coordinate System]` / `WKT=...`, `EPSG=...`)
//
//  All CRS parsing, normalisation and serialisation is delegated to the PROJ
//  9 C API (`proj_create_from_wkt`, `proj_as_wkt`, `proj_identify`,
//  `proj_is_equivalent_to`). The canonical representation of a CRS in this
//  module is PROJ's ISO WKT2:2019 export (`SpatialReferenceSidecar::crs_wkt2`),
//  which is deterministic for a given CRS and therefore round-trips losslessly
//  through every sidecar format.
//
//  Normalisation rules
//  -------------------
//    * A CRS parsed from text without an embedded authority identifier (e.g.
//      an ESRI WKT1 `.prj`) is identified against the EPSG registry. When
//      PROJ reports a high-confidence (>= 90) equivalent EPSG candidate the
//      CRS is snapped to the canonical EPSG definition so that geographic
//      axis order and names are restored identically. Custom (non-EPSG) CRSs
//      are never snapped and keep their original name and parameters.
//    * `epsg` is populated only when the CRS carries an EPSG authority id.
//    * `linear_units` is the canonical unit label derived from the CRS
//      horizontal coordinate system: "meter", "foot", "US survey foot",
//      "kilometer", "statute mile", or the PROJ unit name otherwise.
//      Geographic CRSs report "degree" (with linear_unit_to_meter == 1.0).
//      `proj_unit_name` preserves PROJ's own unit spelling ("metre", ...).
//
//  `.gsr2` JSON schema (Doc 04 §4)
//  -------------------------------
//    {
//      "format": "gsr2",
//      "version": 2,
//      "crs_wkt2": "PROJCRS[...]",
//      "epsg": 32613,
//      "linear_units": "meter",
//      "warp": {
//        "method": "Affine",
//        "control_points": [
//          { "id": "GCP1", "src_x": 0.0, "src_y": 0.0,
//            "dst_x": 500000.0, "dst_y": 4400000.0 }
//        ]
//      }
//    }
//  "epsg" is omitted when the CRS has no EPSG identity. Unknown keys are
//  ignored on read. "crs_wkt2" falls back to "crs_wkt" / "wkt"; "epsg" may be
//  a number, a numeric string, or "EPSG:<code>".
//
//  Legacy INI schema
//  -----------------
//    [Coordinate System]
//    Name=WGS 84 / UTM zone 13N
//    EPSG=32613
//    LinearUnits=meter
//    WKT=PROJCRS[...]            ; single-line WKT (WKT1 or WKT2) or PROJ=

//    [Warp]
//    Method=Affine
//    ControlPoint=GCP1,0,0,500000,4400000
//
//  Read tolerance: `WKT`/`CRS_WKT`/`CRS_WKT2` (WKT or `+proj=...` string),
//  `PROJ`/`PROJ4` (PROJ string, `+type=crs` appended when missing), `EPSG`
//  ("32613", "EPSG:32613", "urn:ogc:def:crs:EPSG::32613"). The CRS definition
//  in the file always wins over the informational Name/LinearUnits keys.
//
//  Error policy
//  ------------
//    * malformed WKT/JSON/XML/INI or a text that is not a CRS -> ParseError
//    * unknown "format" tag or an unsupported "version"        -> UnsupportedFormat
//    * CRS that cannot be expressed as ESRI WKT1 (on write)    -> UnsupportedFormat
//    * empty sidecar CRS on write, non-finite GCP coordinates  -> InvalidArgument
//    * missing file on read                                    -> FileNotFound
//    * unwritable target path on write                         -> InvalidArgument
// =============================================================================

#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gs::crs {

// --- Sidecar formats ---------------------------------------------------------
enum class SidecarFormat : std::uint8_t {
    Wkt = 0,          // .wkt      ISO WKT2:2019
    EsriPrj = 1,      // .prj      ESRI WKT1
    AuxXml = 2,       // .aux.xml  GDAL PAM sidecar
    Gsr2Json = 3,     // .gsr2     versioned JSON
    GsrLegacyIni = 4  // .gsr/.gsr2 legacy INI text
};

// Canonical names: "wkt", "prj", "aux.xml", "gsr2", "gsr".
[[nodiscard]] const char* sidecar_format_name(SidecarFormat format) noexcept;

// Lenient parser for format names ("WKT2", "ESRI PRJ", ".aux.xml", "INI", ...).
[[nodiscard]] std::optional<SidecarFormat> parse_sidecar_format(std::string_view name) noexcept;

// Extension mapping: ".wkt" -> Wkt, ".prj" -> EsriPrj, ".aux.xml"/".xml" ->
// AuxXml, ".gsr2" -> Gsr2Json, ".gsr" -> GsrLegacyIni. Case-insensitive.
// Returns nullopt for any other extension. Note that a ".gsr2"/".gsr" file
// may still contain legacy INI text; reading autodetects JSON vs INI.
[[nodiscard]] std::optional<SidecarFormat>
sidecar_format_from_path(const std::filesystem::path& path) noexcept;

// --- Georeference warp information carried by `.gsr2` / INI ------------------
struct SidecarControlPoint {
    std::string id;
    double src_x{0.0};
    double src_y{0.0};
    double dst_x{0.0};
    double dst_y{0.0};
};

struct SidecarWarp {
    std::string method{"Affine"};
    std::vector<SidecarControlPoint> control_points;
};

// --- Parsed / normalised spatial reference sidecar ---------------------------
struct SpatialReferenceSidecar {
    std::string crs_wkt2;        // canonical ISO WKT2:2019 (lossless round-trip)
    std::string crs_wkt1_esri;   // ESRI WKT1 export (empty if not representable)
    std::string name;            // CRS name as reported by PROJ
    std::string authority{"EPSG"};  // "EPSG" or another authority; empty if none
    std::optional<std::int32_t> epsg;  // EPSG code when the CRS has one
    bool geographic{false};      // true for geographic 2D/3D CRSs
    std::string linear_units{"meter"};       // canonical unit label
    double linear_unit_to_meter{1.0};        // PROJ axis unit conversion factor
    std::string proj_unit_name;  // PROJ unit name as reported ("metre", ...)
    SidecarWarp warp;            // warp section (JSON / INI only)

    [[nodiscard]] bool has_crs() const noexcept {
        return !crs_wkt2.empty() || !crs_wkt1_esri.empty();
    }
};

// --- CRS parsing / normalisation ---------------------------------------------

// Parses WKT2 (ISO 2019/2015), GDAL/ESRI WKT1, an authority id ("EPSG:4326"),
// or a PROJ string ("+proj=...", "+type=crs" appended when absent) into a
// normalised sidecar (no warp). Errors: ParseError, InvalidArgument (empty).
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_wkt(std::string_view wkt);

// Builds a sidecar from an EPSG code (e.g. 32613, 4326) via the PROJ database.
[[nodiscard]] core::Result<SpatialReferenceSidecar> sidecar_from_epsg(int code);

// Builds a sidecar from a PROJ string (e.g. "+proj=utm +zone=13 +datum=WGS84
// +units=m").
[[nodiscard]] core::Result<SpatialReferenceSidecar>
sidecar_from_proj_string(std::string_view proj_string);

// Canonical ISO WKT2:2019 text of the sidecar's CRS.
[[nodiscard]] core::Result<std::string> to_wkt2(const SpatialReferenceSidecar& sidecar);

// ESRI WKT1 text of the sidecar's CRS (UnsupportedFormat if PROJ cannot
// express the CRS in WKT1_ESRI).
[[nodiscard]] core::Result<std::string> to_esri_wkt(const SpatialReferenceSidecar& sidecar);

// True when both texts parse to CRSs that PROJ considers equivalent (axis
// order of geographic CRSs ignored). False if either text fails to parse.
[[nodiscard]] bool crs_equivalent(std::string_view wkt_a, std::string_view wkt_b);

// --- Format-specific serializers ---------------------------------------------
// All serializers derive the CRS text from the canonical PROJ object, so the
// output is deterministic and identical across repeated calls.

[[nodiscard]] core::Result<std::string> serialize_wkt(const SpatialReferenceSidecar& sidecar);
[[nodiscard]] core::Result<std::string> serialize_prj(const SpatialReferenceSidecar& sidecar);
[[nodiscard]] core::Result<std::string> serialize_aux_xml(const SpatialReferenceSidecar& sidecar);
[[nodiscard]] core::Result<std::string> serialize_gsr2_json(const SpatialReferenceSidecar& sidecar);
[[nodiscard]] core::Result<std::string> serialize_gsr_ini(const SpatialReferenceSidecar& sidecar);

// Generic serializer / parser dispatch.
[[nodiscard]] core::Result<std::string>
serialize_sidecar(const SpatialReferenceSidecar& sidecar, SidecarFormat format);
[[nodiscard]] core::Result<SpatialReferenceSidecar>
parse_sidecar_text(std::string_view text, SidecarFormat format);

// --- Format-specific parsers -------------------------------------------------

// `.prj` / `.wkt` (WKT1 or WKT2; strict — no JSON/INI fallback).
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_prj(std::string_view text);
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_wkt_file_text(std::string_view text);

// GDAL PAM `.aux.xml`: first <SRS ...>...</SRS> element (XML entities decoded).
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_aux_xml(std::string_view xml);

// Strict `.gsr2` JSON parser (fails with ParseError on non-JSON text).
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_gsr2_json(std::string_view json_text);

// Legacy INI parser (`[Coordinate System]` / `WKT=...` / `EPSG=...`).
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_gsr_ini(std::string_view ini_text);

// Autodetect JSON (first non-space char '{') vs INI for `.gsr` / `.gsr2` text.
[[nodiscard]] core::Result<SpatialReferenceSidecar> parse_gsr(std::string_view text);

// --- File I/O ----------------------------------------------------------------

// Reads a sidecar file. Format selection: by extension when recognised
// (.wkt, .prj, .aux.xml/.xml, .gsr2, .gsr), otherwise autodetected from
// content ('{' JSON, '<' XML, else WKT/INI). Errors: FileNotFound, ParseError,
// UnsupportedFormat, InvalidArgument.
[[nodiscard]] core::Result<SpatialReferenceSidecar>
read_sidecar(const std::filesystem::path& path);

// Writes the sidecar in the format chosen by the path extension (.wkt, .prj,
// .aux.xml/.xml, .gsr2, .gsr). Unknown extension -> UnsupportedFormat.
// Errors: UnsupportedFormat, InvalidArgument (empty CRS / unwritable target),
// ParseError (unparseable CRS), UnsupportedFormat (no ESRI WKT1 form).
[[nodiscard]] core::Result<void>
write_sidecar(const std::filesystem::path& path, const SpatialReferenceSidecar& sidecar);

}  // namespace gs::crs
