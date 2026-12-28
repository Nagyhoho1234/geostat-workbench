#pragma once
// =============================================================================
//  gw/model/persistence.hpp — contract C6: the .gwproj project format, v1
// =============================================================================
//  Layout, file headers and versioning are specified in docs/gwproj-v1.md;
//  this header is the code-level surface. Project::open/save/save_as are built
//  on these functions.
//
//  Rules (docs/plan.md §2.6):
//    * every file is written atomically: <name>.tmp, flush, rename;
//      project.json is written last, so a crash leaves the previous project;
//    * each object carries its own schema_version; migration functions upgrade
//      older payloads on load (never downgrade);
//    * undo history is not persisted;
//    * RunRecords still in Running on load become Interrupted.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/ids.hpp"
#include "gw/model/project.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gw::persistence {

inline constexpr std::string_view kFormatName = "gwproj";
inline constexpr int kFormatVersion = 1;

// Binary file magics (8 bytes each, see docs/gwproj-v1.md §4–5).
inline constexpr std::string_view kGwcolMagic{"GWCOL\x00\x01\x00", 8};
inline constexpr std::string_view kGwgridMagic{"GWGRD\x00\x01\x00", 8};

// Detail codes (gw::detail_code(error)).
inline constexpr std::string_view kNotAProject      = "gw.persist.not_a_project";
inline constexpr std::string_view kNewerFormat      = "gw.persist.newer_format";
inline constexpr std::string_view kNewerObject      = "gw.persist.newer_object_schema";
inline constexpr std::string_view kCorruptFile      = "gw.persist.corrupt";
inline constexpr std::string_view kMissingFile      = "gw.persist.missing_file";

// ---- layout --------------------------------------------------------------------------
struct Layout {
    std::filesystem::path root;   // MyStudy.gwproj/

    [[nodiscard]] std::filesystem::path project_json() const { return root / "project.json"; }
    [[nodiscard]] std::filesystem::path objects_dir() const { return root / "objects"; }
    [[nodiscard]] std::filesystem::path data_dir() const { return root / "data"; }
    [[nodiscard]] std::filesystem::path grids_dir() const { return root / "grids"; }
    [[nodiscard]] std::filesystem::path runs_dir() const { return root / "runs"; }
    [[nodiscard]] std::filesystem::path object_json(const ObjectId& id) const {
        return objects_dir() / (id.to_string() + ".json");
    }
    [[nodiscard]] std::filesystem::path column_file(const ObjectId& id) const {
        return data_dir() / (id.to_string() + ".gwcol");
    }
    [[nodiscard]] std::filesystem::path grid_file(const ObjectId& id) const {
        return grids_dir() / (id.to_string() + ".gwgrid");
    }
    [[nodiscard]] std::filesystem::path run_dir(const ObjectId& id) const {
        return runs_dir() / id.to_string();
    }
};

// project.json, top level (docs/gwproj-v1.md §2).
struct ProjectHeader {
    std::string format{kFormatName};
    int version = kFormatVersion;
    std::string app_version;                 // writer, e.g. "0.1.0"
    std::string name;
    std::vector<ObjectId> objects;           // in insertion order
    ActiveSelection active;
    std::int64_t next_seed = 0;              // seed sequence state
    // Fix round B (additive key "settings"; absent in older files = defaults).
    ModellingSettings settings;
};
[[nodiscard]] nlohmann::json encode_header(const ProjectHeader&);
[[nodiscard]] Result<ProjectHeader> decode_header(const nlohmann::json&);

// ---- objects/<uuid>.json -----------------------------------------------------------------
// Current payload schema version per kind (starts at 1 for every kind in v1).
[[nodiscard]] int current_schema_version(ObjectKind) noexcept;

// Whole object file: {"id","kind","name","schema_version","revision","dependencies","payload"}.
// Bulk data (Dataset columns, Grid bands, GridStack) is referenced, not inlined:
// the payload names the sidecar file (data/<uuid>.gwcol, grids/<uuid>.gwgrid).
[[nodiscard]] nlohmann::json encode_object(const ObjectInfo&, const ObjectValue&);
// Decodes, migrating the payload first if schema_version < current. Sidecar files
// are read relative to 'layout'.
[[nodiscard]] Result<std::pair<ObjectInfo, ObjectValue>> decode_object(const nlohmann::json&,
                                                                       const Layout& layout);
// Upgrades a payload from 'from_version' to current_schema_version(kind).
[[nodiscard]] Result<nlohmann::json> migrate_payload(ObjectKind, nlohmann::json payload, int from_version);

// ---- binary sidecars ---------------------------------------------------------------------
// .gwcol: magic, u64 header length, JSON header, padding to 8, little-endian
// float64 columns (column-major). Used for Dataset columns.
[[nodiscard]] Result<void> write_gwcol(const std::filesystem::path&, std::span<const Column>);
[[nodiscard]] Result<std::vector<Column>> read_gwcol(const std::filesystem::path&);

// .gwgrid: magic, u64 header length, JSON header (GridDef, band names, dtype,
// nreal), padding to 64, data. Grid = float64 bands; GridStack = float32,
// realization-major, memory-mappable (GridStack::create/open use this format).
[[nodiscard]] Result<void> write_gwgrid(const std::filesystem::path&, const Grid&);
[[nodiscard]] Result<Grid> read_gwgrid(const std::filesystem::path&);

// ---- utilities -----------------------------------------------------------------------------
// Writes <path>.tmp, flushes, renames over <path>.
[[nodiscard]] Result<void> write_file_atomic(const std::filesystem::path&, std::span<const std::byte>);
[[nodiscard]] Result<void> write_json_atomic(const std::filesystem::path&, const nlohmann::json&);

// Single-file sharing: .gwpz = zip of the .gwproj directory (runs/ optional).
[[nodiscard]] Result<void> pack_gwpz(const std::filesystem::path& gwproj_dir,
                                     const std::filesystem::path& gwpz_file, bool include_runs = true);
[[nodiscard]] Result<std::filesystem::path> unpack_gwpz(const std::filesystem::path& gwpz_file,
                                                        const std::filesystem::path& target_dir);

// One-way import of a VarioWin .vwproj into a project (one undoable macro command).
// Returns the ids of the created objects.
[[nodiscard]] Result<std::vector<ObjectId>> import_vwproj(Project&, const std::filesystem::path& vwproj);

}  // namespace gw::persistence
