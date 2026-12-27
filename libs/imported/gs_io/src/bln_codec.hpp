#pragma once
// =============================================================================
//  gs_io/bln_codec.hpp — Surfer ASCII .BLN blanking / breakline / fault codec
//  (Task T-027; Doc 04 §3, Spec Ch. 4 & 7).
//
//  File syntax (ASCII, "C" locale):
//      <vertex_count>,<flag> ["<optional_name>"]
//      <x_0>,<y_0>[,<z_0>]
//      ...
//      <x_{n-1}>,<y_{n-1}>[,<z_{n-1}>]
//
//  * flag: 1 = NoData inside the polygon, 0 = NoData outside the polygon.
//    Ignored for faults/breaklines, where the flag may also be omitted.
//  * Geometry inference: n == 1 -> Point;
//    n > 1 && p_0 == p_{n-1} -> Closed Polygon; otherwise -> Polyline.
//  * An optional Z column marks a 3D Breakline (Z is required for breaklines).
//  * Complex polygons with islands / lakes: one object holds the closed outer
//    ring followed by sub-rings (each closed back onto its own start vertex),
//    returning to the outer start vertex after every sub-ring, e.g.
//      13,0
//      <outer ring, 7 points, first == last>
//      <island ring, 5 points, first == last>
//      <outer start vertex>
//
//  Reader tolerances (all Surfer-accepted variants):
//    * '<n>,<flag>', '<n> <flag>', '<n>', '<n>,' and '<n>, "<name>"'
//    * optional UTF-8 BOM, CRLF or LF line endings, blank lines between objects
//    * comma and/or whitespace separated coordinates ("1,2", "1, 2", "1 2")
//    * quoted names with doubled quotes ("A ""quoted"" name")
//
//  Writer output is canonical: '<n>,<flag>[ "<name>"]' followed by one vertex
//  per line, numbers in shortest round-trip form with '.' decimal point, so
//  parsing the output reproduces the input model exactly.
// =============================================================================

#include <gs/core/grid2d.hpp>   // gs::core::FaultTrace
#include <gs/core/types.hpp>    // gs::core::Result, gs::core::Point3D, gs::core::ErrorCode

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gs::io {

// --- Geometry classification inferred from the vertex list --------------------
enum class BlnGeometryType : uint8_t {
    Point,     // 1 vertex
    Polyline,  // > 1 vertices, first != last (faults, breaklines, profile traces)
    Polygon    // > 1 vertices, first == last (blanking region, possibly multi-ring)
};

// --- A single .BLN object (header + vertex block) -----------------------------
struct BlnObject {
    BlnGeometryType type{BlnGeometryType::Point};
    int flag{1};                       // 0 = NoData outside, 1 = NoData inside
    bool flag_present{true};           // false when the source omitted the flag
    std::string name;                  // optional primary ID ("Pname")
    bool has_z{false};                 // true => 3D vertex rows (x,y,z)
    // Point: exactly one vertex.
    // Polyline: open vertex list (>= 2 vertices, first != last).
    // Polygon: the closed outer ring (>= 2 vertices, first == last).
    std::vector<gs::core::Point3D> vertices;
    // Polygon only: closed island / lake rings; each ring has first == last and
    // does not start at the outer ring's start vertex.
    std::vector<std::vector<gs::core::Point3D>> inner_rings;
};

// --- A whole .BLN file: an ordered sequence of objects -----------------------
struct BlnFile {
    std::vector<BlnObject> objects;
};

// --- Semantic helpers ---------------------------------------------------------
// Role hint for a polygon's blanking flag.
[[nodiscard]] inline bool is_nodata_inside(const BlnObject& object) noexcept {
    return object.flag == 1;
}

// File-level role inferred from the content:
//   any Z column -> Breakline; else any polygon -> Blanking; else Fault
//   (an empty file is reported as Blanking).
enum class BlnKind : uint8_t { Blanking, Breakline, Fault };
[[nodiscard]] BlnKind classify_bln(const BlnFile& file) noexcept;

// --- Codec entry points --------------------------------------------------------
// Parses BLN text. `source_name` is only used to label error details.
[[nodiscard]] gs::core::Result<BlnFile> parse_bln(std::string_view text,
                                                  std::string_view source_name = {});

// Serializes a model to canonical BLN text. Fails with ErrorCode::InvalidArgument
// when an object is structurally inconsistent (so a written file always reads
// back to the same geometry).
[[nodiscard]] gs::core::Result<std::string> write_bln(const BlnFile& file);

// Reads a .bln file from disk (FileNotFound when the path cannot be opened).
[[nodiscard]] gs::core::Result<BlnFile> load_bln(const std::filesystem::path& path);

// Writes a canonical .bln file to disk.
[[nodiscard]] gs::core::Result<void> save_bln(const BlnFile& file,
                                              const std::filesystem::path& path);

// Converts Polyline/Polygon objects (single-ring) to gs_core::FaultTrace.
// Point objects and multi-ring polygons are rejected.
[[nodiscard]] gs::core::Result<std::vector<gs::core::FaultTrace>> to_fault_traces(
    const BlnFile& file);

}  // namespace gs::io
