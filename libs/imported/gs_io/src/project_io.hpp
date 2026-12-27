#pragma once
// =============================================================================
//  gs_io/project_io.hpp — Native .gproj atomic ZIP+SQLite project container,
//  .bak backup & auto-recovery WAL (Task T-032, WS-03, Milestone M1).
//
//  Spec: Doc 04 §1, Ch. 1 & 33; Doc 02 §3 (`gs_io`).
//
//  Physical container (standard ZIP archive):
//
//      project.gproj (ZIP)
//      ├── manifest.json            schema_version ("1.0"), app_version,
//      │                            created_utc, modified_utc, units ("in"|"cm")
//      ├── preview.png              512×512 PNG thumbnail (stored verbatim)
//      ├── scene.json               complete canonical Document/Plot/MapFrame/
//      │                            Layer/Axis/Decoration/3DView tree (JSON)
//      ├── assets/
//      │   ├── grids/<uuid>.grd7    Surfer 7 binary (float64 + fault traces)
//      │   │   └── <uuid>.meta.json grid CRS WKT sidecar (written when non-empty)
//      │   ├── tables/<uuid>.sqlite embedded worksheet/post/drillhole tables
//      │   ├── rasters/<uuid>.tif   embedded raster base maps (bytes verbatim)
//      │   └── styles/<uuid>.clr    custom colormaps / patterns
//      ├── external_refs.json       external links (LAS/LAZ point clouds:
//      │                            abs_path, rel_path, filter_config, crs_wkt)
//      └── recovery_wal.json        auto-recovery journal (optional)
//
//  Compression policy: Store (uncompressed) for pre-compressed payloads
//  (grids .grd7, rasters .tif, preview.png); Deflate for JSON, SQLite tables
//  and styles. Entry order is canonical (sorted by archive path) so identical
//  documents serialise to identical byte streams.
//
//  Atomicity: save_project() writes the archive to a temporary file in the
//  destination directory, closes it, then atomically replaces the destination
//  (MoveFileExW(MOVEFILE_REPLACE_EXISTING) on Windows, rename() elsewhere).
//  When ProjectSaveOptions::backup_before_save is set and the destination
//  exists, the previous file is moved aside to "<path>.bak" first; on any
//  failure the backup is restored and the temporary file is removed.
//
//  Auto-recovery WAL: the recovery journal may be persisted both inside the
//  container (recovery_wal.json) and as a crash-safe sidecar next to the
//  project ("<path>.wal.json"). load_project_with_recovery() transparently
//  falls back to "<path>.bak" when the primary file is missing or corrupt and
//  applies a matching sidecar journal (base_modified_utc == manifest
//  modified_utc) on top of the loaded document.
//
//  Invariants:
//    * All floating-point values round-trip bit-exactly (Surfer 7 float64 for
//      grids; IEEE-754 REAL columns for SQLite tables; nlohmann::json shortest
//      round-trip for JSON).
//    * All timestamps are ISO-8601 UTC ("YYYY-MM-DDTHH:MM:SSZ").
//    * All parsing/formatting is locale-invariant (never touches std::locale).
//    * Embedded asset ids are validated against path traversal.
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

namespace gs::io {

// --- Format constants ---------------------------------------------------------
inline constexpr std::string_view kGprojSchemaVersion = "1.0";
inline constexpr std::string_view kGprojManifestEntry = "manifest.json";
inline constexpr std::string_view kGprojPreviewEntry = "preview.png";
inline constexpr std::string_view kGprojSceneEntry = "scene.json";
inline constexpr std::string_view kGprojExternalRefsEntry = "external_refs.json";
inline constexpr std::string_view kGprojRecoveryWalEntry = "recovery_wal.json";

// --- Manifest -----------------------------------------------------------------
struct ProjectManifest {
    std::string schema_version{std::string(kGprojSchemaVersion)};
    std::string app_version;
    std::string created_utc;   // ISO-8601 UTC, "YYYY-MM-DDTHH:MM:SSZ"
    std::string modified_utc;  // ISO-8601 UTC, "YYYY-MM-DDTHH:MM:SSZ"
    std::string units{"in"};   // "in" | "cm"
};

// --- External references (external_refs.json) ---------------------------------
struct ExternalRef {
    std::string id;
    std::string type;                       // e.g. "LAS", "LAZ", "GeoTIFF"
    std::string abs_path;
    std::string rel_path;
    nlohmann::json filter_config{nlohmann::json::object()};
    std::string crs_wkt;
};

// --- Embedded assets ------------------------------------------------------------
struct EmbeddedGrid {
    std::string id;        // archive name: assets/grids/<id>.grd7
    core::Grid2D grid;
};

struct EmbeddedRaster {
    std::string id;        // archive name: assets/rasters/<id>.tif
    std::vector<std::uint8_t> data;
};

struct EmbeddedStyle {
    std::string id;        // archive name: assets/styles/<id>.clr
    std::vector<std::uint8_t> data;
};

// --- Embedded tables (assets/tables/<id>.sqlite) --------------------------------
using CellValue = std::variant<std::monostate, double, std::int64_t, std::string,
                               std::vector<std::uint8_t>>;

enum class ColumnType : std::uint8_t { Real, Integer, Text, Blob };

struct ProjectColumn {
    std::string name;
    ColumnType type{ColumnType::Real};
};

struct ProjectTable {
    std::string id;        // archive name: assets/tables/<id>.sqlite
    std::string name;      // logical table name
    std::vector<ProjectColumn> columns;
    std::vector<std::vector<CellValue>> rows;  // rows[r].size() == columns.size()
};

// --- Auto-recovery WAL journal --------------------------------------------------
struct RecoveryGridPatch {
    std::string id;
    std::string crs_wkt;
    std::vector<std::uint8_t> grd7;   // Surfer 7 binary payload
};

struct RecoveryTablePatch {
    std::string id;
    std::vector<std::uint8_t> sqlite; // serialized SQLite database bytes
};

struct RecoveryJournal {
    std::string project_path;       // informational absolute path of the project
    std::string base_modified_utc;  // manifest.modified_utc of the base project
    std::string written_utc;        // ISO-8601 UTC
    std::optional<nlohmann::json> scene;
    std::optional<std::vector<std::uint8_t>> preview_png;
    std::vector<RecoveryGridPatch> grids;
    std::vector<RecoveryTablePatch> tables;

    [[nodiscard]] bool has_payload() const noexcept {
        return scene.has_value() || preview_png.has_value()
            || !grids.empty() || !tables.empty();
    }
};

// --- Project document -----------------------------------------------------------
struct ProjectDoc {
    ProjectManifest manifest;
    nlohmann::json scene{nlohmann::json::object()};
    std::vector<std::uint8_t> preview_png;        // empty = no thumbnail
    std::vector<EmbeddedGrid> grids;
    std::vector<ProjectTable> tables;
    std::vector<EmbeddedRaster> rasters;
    std::vector<EmbeddedStyle> styles;
    std::vector<ExternalRef> external_refs;
    std::optional<RecoveryJournal> recovery_wal;  // embedded recovery_wal.json
};

struct ProjectSaveOptions {
    bool backup_before_save{true};      // keep "<path>.bak" of the previous file
    bool clear_recovery_journal{true};  // remove sidecar WAL after a successful save
    std::uint32_t deflate_level{0};     // 0 = libzip default (1..9 allowed)
};

struct ProjectLoadOutcome {
    ProjectDoc doc;
    bool loaded_from_backup{false};
    bool recovery_journal_applied{false};
    bool stale_recovery_journal_ignored{false};
    std::optional<RecoveryJournal> pending_journal;  // journal that was applied
};

// --- Timestamp helper -----------------------------------------------------------
// Formats a time point as ISO-8601 UTC "YYYY-MM-DDTHH:MM:SSZ".
[[nodiscard]] std::string format_utc_timestamp(
    std::chrono::system_clock::time_point tp = std::chrono::system_clock::now());

// --- Path helpers ---------------------------------------------------------------
// "<path>.bak" — backup of the previous project file.
[[nodiscard]] std::filesystem::path backup_path(const std::filesystem::path& project_path);
// "<path>.wal.json" — crash-safe sidecar recovery journal.
[[nodiscard]] std::filesystem::path recovery_journal_path(const std::filesystem::path& project_path);

// --- Table SQLite codec ---------------------------------------------------------
// Serialises a ProjectTable to a canonical SQLite database image.
// Zero locale ambiguity: REAL = IEEE-754 float64, TEXT = UTF-8, BLOB = bytes.
// Validates ids, column names and cell/column type compatibility.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> serialize_project_table(
    const ProjectTable& table);

// Parses a SQLite database image produced by serialize_project_table().
// `id` is the embedded asset id (archive file stem).
[[nodiscard]] core::Result<ProjectTable> parse_project_table(
    std::string_view id, std::span<const std::uint8_t> sqlite_bytes);

// --- Recovery journal codec -----------------------------------------------------
// Canonical JSON serialisation of a recovery journal (base64 for binary blobs).
[[nodiscard]] std::string serialize_recovery_journal(const RecoveryJournal& journal);
[[nodiscard]] core::Result<RecoveryJournal> parse_recovery_journal(std::string_view json_text);

// Writes/reads/removes the sidecar journal "<path>.wal.json" atomically.
// write_recovery_journal stamps written_utc when empty and refuses a journal
// that carries no payload (InvalidArgument).
[[nodiscard]] core::Result<void> write_recovery_journal(
    const std::filesystem::path& project_path, const RecoveryJournal& journal);

[[nodiscard]] core::Result<std::optional<RecoveryJournal>> read_recovery_journal(
    const std::filesystem::path& project_path);

// Removes the sidecar journal; succeeds when no journal exists.
[[nodiscard]] core::Result<void> clear_recovery_journal(
    const std::filesystem::path& project_path);

// Applies a journal onto a loaded document (scene / preview / grids / tables).
// Rejects a journal whose base_modified_utc is set and differs from
// doc.manifest.modified_utc with ErrorCode::ParseError.
[[nodiscard]] core::Result<void> apply_recovery_journal(ProjectDoc& doc,
                                                        const RecoveryJournal& journal);

// --- Project load/save ----------------------------------------------------------
// Saves the complete document atomically (temp file + replace, optional .bak).
// Returns InvalidArgument when the document is structurally invalid (bad ids,
// duplicate ids, non-PNG preview, malformed table, inconsistent grid).
[[nodiscard]] core::Result<void> save_project(const ProjectDoc& doc,
                                              const std::filesystem::path& path,
                                              const ProjectSaveOptions& options = {});

[[nodiscard]] core::Result<void> save_project(const ProjectDoc& doc,
                                              const std::filesystem::path& path,
                                              core::JobContext& job,
                                              const ProjectSaveOptions& options = {});

// Loads a .gproj container. Fails with FileNotFound when missing,
// UnsupportedFormat for unknown schema versions, ParseError for corrupt
// archives / entries / payloads.
[[nodiscard]] core::Result<ProjectDoc> load_project(const std::filesystem::path& path);

[[nodiscard]] core::Result<ProjectDoc> load_project(const std::filesystem::path& path,
                                                    core::JobContext& job);

// Auto-recovery load: falls back to "<path>.bak" when the primary file is
// missing or corrupt, and applies a matching sidecar journal on top.
[[nodiscard]] core::Result<ProjectLoadOutcome> load_project_with_recovery(
    const std::filesystem::path& path);

// Reads only preview.png from the container (Welcome dialog thumbnails).
// Returns an empty buffer when the container has no preview.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> read_project_preview(
    const std::filesystem::path& path);

} // namespace gs::io
