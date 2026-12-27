#pragma once
// =============================================================================
//  gs_io/surfer_grd.hpp — Native Surfer 6 (ASCII "DSAA" / Binary "DSBB") and
//  Surfer 7 (Binary TLV, float64 + "FLTI"/"FLTA" fault traces) .GRD codec.
//
//  Task T-023 (WS-03, Milestone M1). Spec: Doc 04 §2.1–2.3, Ch. 4 & 6.
//
//  Supported formats (all little-endian on disk, locale-invariant "C" parsing
//  and formatting):
//
//    * Surfer 6 ASCII  ("DSAA"): header nx/ny + xmin/xmax + ymin/ymax +
//      zmin/zmax, then ny rows of nx values, row 0 == ymin .. row ny-1 == ymax.
//      NoData sentinel: 1.70141e+038. No fault traces. nx, ny <= 32767.
//
//    * Surfer 6 Binary ("DSBB"): 56-byte header
//        [0..3]   "DSBB"
//        [4..5]   int16 nx (columns)
//        [6..7]   int16 ny (rows)
//        [8..23]  float64 xmin, xmax
//        [24..39] float64 ymin, ymax
//        [40..55] float64 zmin, zmax
//        [56..]   float32[nx*ny] row-major, bottom (ymin) to top (ymax)
//      NoData: 1.70141e+38f. No fault traces. nx, ny <= 32767.
//
//    * Surfer 7 Binary (tag-length-value sections):
//        0x42525344 "DSRB" (header,  4 bytes)  : int32 version (1 or 2)
//        0x44495247 "GRID" (72 bytes)          : int32 nRow, int32 nCol,
//                                                double xLL, yLL, xSize, ySize,
//                                                zMin, zMax, rotation, blankValue
//        0x49544C46 "FLTI" (16 bytes)          : int32 nTraces, nVertices,
//                                                dataSize, reserved
//        0x41544C46 "FLTA" (variable)          : nTraces {int32 iFirst, int32 nPts}
//                                                + nVertices {double x, double y}
//        0x41544144 "DATA" (8*nRow*nCol bytes) : float64[nRow*nCol] row-major,
//                                                bottom (yLL) to top.
//      Preserves full float64 precision and fault traces. Rotated grids
//      (rotation != 0) are rejected on load.
//
//  Fault conventions:
//    * A FaultTrace with closed == true is stored with its first vertex
//      repeated as the last vertex (if not already present); on load a trace
//      is flagged closed when it has > 2 vertices and first == last.
//    * Empty traces are preserved (nPts == 0).
//
//  Verification-gate invariants enforced by both load and save:
//    * Grids whose nodes are all NoData / non-finite are rejected with
//      ErrorCode::AllNoDataGrid.
//    * Serialising a parsed grid to Surfer 7 binary is byte-for-byte stable:
//      float64 z values, the exact kNoDataValue sentinel and fault vertices
//      round-trip bit-exactly.
//
//  Thread-safety: all functions are reentrant, hold no mutable global state
//  and honour JobContext cancellation / progress reporting.
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace gs::io {

// Surfer 6 blank value as stored in the float32 binary format.
inline constexpr float kSurfer6BlankF32 = 1.70141e+38f;

// Canonical Surfer 6 blank value text (ASCII format / DSAA header).
inline constexpr std::string_view kSurfer6BlankText = "1.70141e+38";

// Output format selector for save_surfer_grd / serialize_surfer_grd.
enum class SurferGrdFormat : std::uint8_t {
    Auto = 0,           // Save as Surfer 7 binary (float64 + faults).
    Surfer6Ascii = 1,   // "DSAA"
    Surfer6Binary = 2,  // "DSBB"
    Surfer7Binary = 3   // TLV sections, float64 + FLTI/FLTA faults.
};

// Detected on-disk variant (returned by detect_surfer_grd / inspect_surfer_grd).
enum class SurferGrdKind : std::uint8_t {
    Surfer6Ascii = 0,
    Surfer6Binary = 1,
    Surfer7Binary = 2
};

// Optional save behaviour.
struct SurferGrdSaveOptions {
    // Surfer 7 only: write FLTI/FLTA sections when grid.faults is non-empty.
    // Surfer 6 formats never store faults.
    bool write_faults{true};
    // CRS sidecar files written next to the .GRD when grid.crs_wkt is non-empty.
    bool write_gsr2{true};
    bool write_prj{true};
    bool write_aux_xml{true};
};

// Lightweight description of a .GRD file (header only, does not decode data).
struct SurferGrdInfo {
    SurferGrdKind kind{SurferGrdKind::Surfer7Binary};
    std::uint64_t rows{0};
    std::uint64_t cols{0};
    std::int32_t version{0};            // Surfer 7 header version (1 or 2); 0 for S6.
    std::uint32_t fault_count{0};       // Surfer 7 only.
    std::uint32_t fault_vertex_count{0};// Surfer 7 only.
};

// Detects the format from the leading magic bytes. Returns nullopt when the
// buffer does not start with a recognised Surfer signature.
[[nodiscard]] std::optional<SurferGrdKind> detect_surfer_grd(
    std::span<const std::uint8_t> bytes) noexcept;

// Reads only the header of a .GRD file (S6 ASCII/binary head, or S7 section
// walk without decoding the DATA section).
[[nodiscard]] core::Result<SurferGrdInfo> inspect_surfer_grd(std::string_view path,
                                                             core::JobContext& job);

// Loads a .GRD file (auto-detecting DSAA / DSBB / Surfer 7 TLV).
// Recomputes extents and rejects all-NoData grids with AllNoDataGrid.
[[nodiscard]] core::Result<core::Grid2D> load_surfer_grd(std::string_view path,
                                                         core::JobContext& job);

// Same as load_surfer_grd() but from an in-memory buffer.
[[nodiscard]] core::Result<core::Grid2D> parse_surfer_grd(
    std::span<const std::uint8_t> bytes, core::JobContext& job);

// Serialises a grid to the requested on-disk format.
// format == Auto is treated as Surfer7Binary.
// Returns AllNoDataGrid when no node holds a finite non-NoData value,
// InvalidArgument for inconsistent geometry / size-limit violations.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> serialize_surfer_grd(
    const core::Grid2D& grid, SurferGrdFormat format, core::JobContext& job,
    SurferGrdSaveOptions options = {});

// Serialises and writes a .GRD file.
[[nodiscard]] core::Result<void> save_surfer_grd(const core::Grid2D& grid,
                                                 std::string_view path,
                                                 SurferGrdFormat format,
                                                 core::JobContext& job,
                                                 SurferGrdSaveOptions options = {});

}  // namespace gs::io
