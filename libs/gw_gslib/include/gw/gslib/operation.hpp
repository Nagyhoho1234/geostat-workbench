#pragma once
// =============================================================================
//  gw/gslib/operation.hpp — a loaded operation schema (WinGslib grammar +
//  parsed "bindings" block) and helpers for its form values
// =============================================================================
//  Form values are handled as nlohmann::json, the JSON image of WinGslib's
//  QVariantMap (docs/schema-grammar.md §3): scalars by field name, counted
//  lists as arrays, repeat groups as arrays of objects. to_variant_map /
//  from_variant_map convert at the Qt boundary.
//
//  write_par_text() walks the schema sequence exactly like WinGslib's
//  writeParFile(), but prints Float values with 9 significant digits (float32
//  round trip) instead of writeParFile's 6, so converted ranges and shifted
//  coordinates reach GSLIB unchanged.
// =============================================================================

#include "gw/gslib/roles.hpp"

#include "core/ProgramSchema.h"

#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gw::gslib {

// Detail codes (gw::detail_code).
inline constexpr std::string_view kBadSchema = "gw.gslib.bad_schema";          // schema file unreadable
inline constexpr std::string_view kUnknownProgram = "gw.gslib.unknown_program";  // no schema for the name
inline constexpr std::string_view kUnknownField = "gw.gslib.unknown_field";      // binding names a missing field
inline constexpr std::string_view kBadValues = "gw.gslib.bad_values";            // form values malformed

struct Operation {
    ProgramSchema schema;
    OperationBindings bindings;
    Backend backend = Backend::Gslib;
    std::filesystem::path path;   // schema file

    [[nodiscard]] std::string program() const;   // "kt3d", "declus.cell"
    [[nodiscard]] std::string id() const;        // "gslib.kt3d", "native.declus.cell"
    // Top-level lookups ("" / nullptr when absent).
    [[nodiscard]] const ParameterField* field(std::string_view name) const;
    [[nodiscard]] const SequenceEntry* repeat_group(std::string_view name) const;
    [[nodiscard]] const SequenceEntry* counted_list(std::string_view name) const;
    // Any top-level scalar field, counted list or repeat group.
    [[nodiscard]] bool has_name(std::string_view name) const;
    // Every FilePath field of the top level, in sequence order.
    [[nodiscard]] std::vector<std::string> file_fields() const;
};

// Loads a schema and parses its bindings. Every field named by the bindings is
// checked against the schema (detail gw.gslib.unknown_field).
[[nodiscard]] Result<Operation> load_operation(const std::filesystem::path& schema_json);
// "kt3d" / "gslib.kt3d" → <dir>/gslib/kt3d.json; "native.x" → <dir>/native/x.json.
[[nodiscard]] Result<Operation> find_operation(const std::filesystem::path& schemas_dir, std::string_view name);
// Every program schema under <dir>/gslib and <dir>/native (fragments excluded), sorted.
[[nodiscard]] std::vector<std::filesystem::path> list_operation_files(const std::filesystem::path& schemas_dir);

// Schemas directory: $GW_SCHEMAS_DIR, else <application dir>/schemas, else the
// source tree's schemas/ (compiled in).
[[nodiscard]] std::filesystem::path default_schemas_dir();
// GSLIB executables: $GW_GSLIB_BIN_DIR, else the GSLIB toolbox setting
// (ConfigManager::resolvedGslibPath, i.e. <application dir>/gslib by default).
[[nodiscard]] std::filesystem::path default_gslib_bin_dir();
// N-76: executable programs in a GSLIB directory (Windows: *.exe; elsewhere:
// regular files with an execute permission bit). 0 when the directory is missing.
[[nodiscard]] std::size_t count_gslib_programs(const std::filesystem::path& dir);

// Schema defaults; repeat groups and counted lists sized by their count field's default.
[[nodiscard]] nlohmann::json default_values(const Operation&);
// Fills missing scalars with defaults and resizes every counted list / repeat
// group to the value of its count field (padding with the last item, or the
// item defaults), recursively. Values must be an object.
[[nodiscard]] Result<nlohmann::json> complete_values(const Operation&, nlohmann::json values);

[[nodiscard]] QVariantMap to_variant_map(const nlohmann::json& values);
[[nodiscard]] nlohmann::json from_variant_map(const QVariantMap& values);

// The .par text for completed values (see header comment). "_title" in values
// replaces the default title line "Parameters for <TITLE>".
[[nodiscard]] Result<std::string> write_par_text(const Operation&, const nlohmann::json& values,
                                                 bool comments = true);

// Numeric value of a top-level field (Int/Float, also numeric strings); nullopt if absent.
[[nodiscard]] std::optional<double> number_value(const nlohmann::json& values, std::string_view field);

}  // namespace gw::gslib
