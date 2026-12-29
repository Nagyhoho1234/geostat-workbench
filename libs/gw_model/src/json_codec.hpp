#pragma once
// =============================================================================
//  json_codec.hpp — internal: JSON image of every object value
//  (docs/gwproj-v1.md §3). Field names are the C++ member names; enums are
//  lower-case names; NaN (and ±inf) is written as null and read back as NaN.
//  Bulk data (Dataset columns, Grid bands, GridStack) is NOT handled here.
// =============================================================================

#include "gw/model/project.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace gw::codec {

using nlohmann::json;

// Thrown by the decoders on malformed input; converted to gw.persist.corrupt.
struct DecodeError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ---- scalars ----------------------------------------------------------------------
[[nodiscard]] json num(double v);
[[nodiscard]] double get_num(const json& j);                          // null -> NaN
[[nodiscard]] double get_num(const json& obj, std::string_view key, double fallback);
[[nodiscard]] json id_json(const ObjectId& id);                       // null id -> null
[[nodiscard]] ObjectId get_id(const json& j);                         // null -> null id
[[nodiscard]] std::optional<ObjectId> get_opt_id(const json& j);
[[nodiscard]] const json& at(const json& obj, std::string_view key);  // throws DecodeError

// ---- enums ------------------------------------------------------------------------
[[nodiscard]] std::string_view column_role_name(ColumnRole);
[[nodiscard]] ColumnRole column_role_from(std::string_view);
[[nodiscard]] std::string_view estimator_name(Estimator);
[[nodiscard]] Estimator estimator_from(std::string_view);
[[nodiscard]] RunRecord::State run_state_from(std::string_view);
[[nodiscard]] RunRecord::Backend backend_from(std::string_view);

// ---- composite values ---------------------------------------------------------------
[[nodiscard]] json encode_griddef(const GridDef&);
[[nodiscard]] GridDef decode_griddef(const json&);
[[nodiscard]] json encode_variogram_model(const VariogramModel&);
[[nodiscard]] VariogramModel decode_variogram_model(const json&);
// coregionalization_model payload, schema 2 (LMC matrices); the decoder also
// reads the version-1 layout. migrate_coregionalization_v1: schema 1 -> 2.
[[nodiscard]] json encode_coregionalization(const CoregionalizationModel&);
[[nodiscard]] CoregionalizationModel decode_coregionalization(const json&);
[[nodiscard]] json migrate_coregionalization_v1(const json&);
[[nodiscard]] json encode_run_record(const RunRecord&);
[[nodiscard]] RunRecord decode_run_record(const json&);
// D47: {"name", "epsg", "wkt"} or null for an empty CRS; decode accepts null / absent.
[[nodiscard]] json encode_crs(const Crs&);
[[nodiscard]] Crs decode_crs(const json&);
[[nodiscard]] json encode_dataset_meta(const Dataset&);   // everything except column values
// Applies the metadata to 'ds' (whose columns are already filled).
void decode_dataset_meta(const json&, Dataset& ds);
[[nodiscard]] json encode_active(const ActiveSelection&);
[[nodiscard]] ActiveSelection decode_active(const json&);

// Payload of one object (docs/gwproj-v1.md §3). 'id' names the sidecar files.
[[nodiscard]] json encode_payload(const ObjectId& id, const ObjectValue&);
// Decodes payloads of kinds without sidecar files (all but Dataset, Grid, GridStack).
[[nodiscard]] ObjectValue decode_inline_payload(ObjectKind, const json&);

// ---- time ---------------------------------------------------------------------------
// ISO 8601 UTC with the clock's full sub-second precision ("…T10:00:00.1234567Z").
[[nodiscard]] std::string format_time(std::chrono::system_clock::time_point);
[[nodiscard]] std::chrono::system_clock::time_point parse_time(std::string_view);

}  // namespace gw::codec
