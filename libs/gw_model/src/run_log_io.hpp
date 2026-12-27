#pragma once
// run_log_io.hpp — internal: writes runs/<id>/run.json (docs/gwproj-v1.md §3, §7).
#include "gw/model/run_record.hpp"

#include <filesystem>

namespace gw::detail {

// Writes <root>/runs/<id>/run.json atomically (creating the directory).
[[nodiscard]] Result<void> write_run_json(const std::filesystem::path& root, const ObjectId& id, const RunRecord&);

}  // namespace gw::detail
