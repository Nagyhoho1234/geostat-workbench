#pragma once
// persistence_internal.hpp — internal helpers shared by persistence.cpp,
// project_io.cpp and grid.cpp (not part of contract C6).
#include "gw/model/persistence.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <span>
#include <utility>
#include <vector>

namespace gw::persistence::detail {

// .gwcol with extra header keys merged in (additive, docs/gwproj-v1.md §2 rule).
// Project::save stores "revision" and "meta" (the dataset payload) there, so a
// crash between the sidecar rename and the object-file rename stays consistent.
[[nodiscard]] Result<void> write_gwcol_ex(const std::filesystem::path&, std::span<const Column>,
                                          const nlohmann::json& extra);
struct GwcolContent {
    std::vector<Column> columns;
    nlohmann::json header;
};
[[nodiscard]] Result<GwcolContent> read_gwcol_ex(const std::filesystem::path&);

[[nodiscard]] Result<void> write_gwgrid_ex(const std::filesystem::path&, const Grid&, const nlohmann::json& extra);
struct GwgridContent {
    Grid grid;
    nlohmann::json header;
};
[[nodiscard]] Result<GwgridContent> read_gwgrid_ex(const std::filesystem::path&);

// .gwgrid header for a float32 realization stack.
[[nodiscard]] nlohmann::json stack_header(const GridDef&, std::int64_t nreal);
// Review data D-12: a parameter set written by the .vwproj importer before
// parameter_set schema 2 (VarioWin field names, CCW-from-east directions,
// numLags = nlags + 1, "native.*" operation ids) → the Workbench vocabulary
// (registered service ids, snake_case keys of the run-record images, GSLIB
// azimuths). Sets not marked "_source": "vwproj", or already converted, are
// left unchanged (returns false). Used by import_vwproj and by migrate_payload.
bool upgrade_vwproj_parameter_set(std::string& operation, nlohmann::json& values);

inline constexpr std::size_t kGwcolAlign = 8;
inline constexpr std::size_t kGwgridAlign = 64;

}  // namespace gw::persistence::detail
