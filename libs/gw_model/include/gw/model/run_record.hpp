#pragma once
// =============================================================================
//  gw/model/run_record.hpp — contract C2: provenance of every operation run
//  (native or GSLIB) and the persisted parameter sets of operation forms
// =============================================================================
//  Every run — a native service called through IOperation or a GSLIB program
//  started by the RunOrchestrator — writes a RunRecord. The run log is
//  append-only and is NOT part of undo (docs/plan.md §2.3): undoing "add
//  result" removes the result object, never the record or its run directory.
//
//  A run is recorded as Running before it starts; when a project is reopened,
//  a record still in Running becomes Interrupted (docs/gwproj-v1.md).
// =============================================================================

#include "gw/model/ids.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw {

struct RunRecord {
    enum class Backend : std::uint8_t { Native, Gslib };
    enum class State : std::uint8_t { Pending, Running, Succeeded, Failed, Cancelled, Interrupted };

    std::string operation;            // "gslib.sgsim", "native.declus.cell", "native.krige3d"
    Backend backend = Backend::Native;
    std::string backend_version;      // e.g. "gslib-reborn 7a2f144 / ifx 2025.3.0 20251010 /O2"
    std::optional<ObjectId> parameter_set;  // the ParameterSet the run was started from
    nlohmann::json parameters = nlohmann::json::object();  // final values after binding
    std::string par_text;             // the .par file exactly as written (GSLIB only)
    // field -> {"role", "source" (ObjectId string), "rev", "overridden", "notes"[]}
    nlohmann::json bindings = nlohmann::json::object();
    std::vector<std::string> notes;   // conversion notes and accepted approximations
    std::vector<std::int64_t> seeds;  // every random seed used (from Project::next_seed)
    std::filesystem::path workdir;    // runs/<id>/, relative to the project root
    State state = State::Pending;
    int exit_code = 0;                // informative only; success = declared outputs parse
    std::vector<ObjectId> outputs;    // objects created by importers / the service
    std::string log_tail;             // last lines of console output or the error message
    std::chrono::system_clock::time_point started{}, finished{};

    [[nodiscard]] bool is_terminal() const noexcept {
        return state == State::Succeeded || state == State::Failed ||
               state == State::Cancelled || state == State::Interrupted;
    }
};

[[nodiscard]] std::string_view run_state_name(RunRecord::State) noexcept;   // "running", …
[[nodiscard]] std::string_view backend_name(RunRecord::Backend) noexcept;   // "native", "gslib"

// Persisted content of one operation form (GSLIB program or native operation).
// Values use the schema's field names; repeat groups are arrays of objects,
// counted lists are arrays — the JSON image of WinGslib's QVariantMap.
struct ParameterSet {
    std::string operation;            // schema id, e.g. "gslib.kt3d", "native.declus.cell"
    nlohmann::json values = nlohmann::json::object();      // current form content
    // Fields the user pinned (typed into a bound field): field -> pinned value.
    // A pinned field is not re-bound when its source object changes; "Relink"
    // removes the entry (set_binding_override with std::nullopt).
    std::map<std::string, nlohmann::json> overrides;
    std::optional<ObjectId> last_run;  // most recent RunRecord started from this set
};

}  // namespace gw
