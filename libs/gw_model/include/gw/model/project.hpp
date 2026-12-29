#pragma once
// =============================================================================
//  gw/model/project.hpp — contract C2: the session (one project, many views)
// =============================================================================
//  gw::Project replaces VarioWin's Project, WinGslib's MainWindow state and
//  Gridding Studio's session idea. No component keeps a private copy of
//  shared state (docs/plan.md §2.1, §2.3).
//
//  * Objects are values of a closed set of types (ObjectValue; index = ObjectKind),
//    each with an id, a name, a revision and a dependency list.
//  * Writes go only through commands (gs::core::ICommand), so every edit is
//    undoable. The generic commands at the end of this header cover all edits;
//    make_macro_command groups several into one undo entry.
//  * Events are batched per command: one execute()/undo()/redo() delivers ONE
//    span of ChangeEvents after the whole command has been applied. Listeners
//    never observe half-applied state and must not call execute() re-entrantly
//    (it fails with InvalidArgument, detail "gw.project.reentrant").
//    contracts-v3: events are delivered AFTER the undo/redo stacks have been
//    updated, so a listener sees can_undo()/undo_label() of the new state.
//  * Staleness: when an object's revision bumps (or it is removed), every
//    object whose dependency list names it is reported with StalenessChanged.
//    The same event is sent when an object becomes fresh again (undo, or its
//    dependency list is updated); listeners read is_stale(). Nothing is
//    recomputed automatically.
//  * Rename: rename_object emits Modified but does NOT bump the revision
//    (names are not inputs of anything), so it never makes dependents stale.
//    Revisions are never reused, also after undo (contracts-v2, E30/E32).
//  * Run log: begin_run/finish_run are append-only and outside undo.
//  * Threading: a Project is mutated on one thread (the UI thread). Jobs take
//    immutable snapshots (snapshot<T>()) and post results back as commands.
//    Snapshots stay valid after the object is replaced or removed.
//  * Persistence: the .gwproj directory format, docs/gwproj-v1.md.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/ids.hpp"
#include "gw/model/results.hpp"
#include "gw/model/run_record.hpp"
#include "gw/model/settings.hpp"
#include "gw/model/variogram.hpp"

#include "gs/core/command.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace gw {

// ---- object values -----------------------------------------------------------------
// Alternative index == static_cast<std::size_t>(ObjectKind). Adding a kind is a
// contract change (append only; persistence uses names, not indices).
using ObjectValue = std::variant<Dataset,                 // ObjectKind::Dataset
                                 VariogramModel,          // VariogramModel
                                 IndicatorModelSet,       // IndicatorModelSet
                                 CoregionalizationModel,  // CoregionalizationModel
                                 ExperimentalVariogram,   // ExperimentalVariogram
                                 VariogramMap,            // VariogramMap
                                 GridDef,                 // GridDef
                                 Grid,                    // Grid
                                 GridStack,               // GridStack
                                 TransformTable,          // TransformTable
                                 DeclusterResult,         // DeclusterResult
                                 CrossValidation,         // CrossValidation
                                 ReproductionCheck,       // ReproductionCheck
                                 ParameterSet,            // ParameterSet
                                 RunRecord>;              // RunRecord
static_assert(std::variant_size_v<ObjectValue> ==
              static_cast<std::size_t>(ObjectKind::RunRecord) + 1);

namespace detail {
template <class T, class V> struct variant_index;
template <class T, class... Ts>
struct variant_index<T, std::variant<Ts...>> {
    static constexpr std::size_t value = [] {
        constexpr bool same[] = {std::is_same_v<T, Ts>...};
        for (std::size_t i = 0; i < sizeof...(Ts); ++i) if (same[i]) return i;
        return sizeof...(Ts);
    }();
};
}  // namespace detail

// ObjectKind of a value type, e.g. object_kind_v<Grid> == ObjectKind::Grid.
template <class T>
inline constexpr ObjectKind object_kind_v =
    static_cast<ObjectKind>(detail::variant_index<T, ObjectValue>::value);

[[nodiscard]] inline ObjectKind kind_of(const ObjectValue& v) noexcept {
    return static_cast<ObjectKind>(v.index());
}

// ---- metadata, selection, events ---------------------------------------------------
struct ObjectInfo {
    ObjectId id;
    ObjectKind kind = ObjectKind::Dataset;
    std::string name;
    Revision rev = 0;
    std::vector<Dependency> dependencies;   // inputs it was built from (authoritative)
    bool stale = false;                     // some dependency's revision moved on / was removed
    // contracts-v5: revision at which each part last changed (Dataset only; see
    // Dependency). Persisted with the object.
    std::map<std::string, Revision> part_revisions;
};

// What the user has "active"; the default sources for role binding
// (gw::gslib::BindingContext is built from it). Persisted in project.json.
struct ActiveSelection {
    std::optional<Ref<Dataset>> dataset;
    std::vector<std::string> variables;
    std::optional<std::string> weight_set;
    std::optional<Ref<VariogramModel>> model;
    std::optional<Ref<IndicatorModelSet>> indicator_models;
    std::optional<Ref<CoregionalizationModel>> coregionalization;
    std::optional<Ref<GridDef>> grid;
    std::optional<Ref<TransformTable>> transform;
    friend bool operator==(const ActiveSelection&, const ActiveSelection&) = default;
};

enum class ChangeKind : std::uint8_t {
    Added,
    Modified,          // value, name or dependencies changed; rev bumped
    Removed,
    StalenessChanged,  // is_stale() flipped (either way); the object itself is unchanged.
                       // contracts-v2: replaces BecameStale (same enumerator value).
    RunStateChanged,   // a RunRecord's state moved (begin_run/finish_run)
    ActiveChanged,     // ActiveSelection changed (id is null)
    SettingsChanged,   // ModellingSettings changed (id is null; fix round B)
};

struct ChangeEvent {
    ObjectId id;
    ObjectKind kind = ObjectKind::Dataset;
    ChangeKind change = ChangeKind::Modified;
    Revision rev = 0;   // revision after the change (0 for Removed)
};

// ---- Project -------------------------------------------------------------------------
class Project {
public:
    Project();                               // new, empty, unsaved project
    ~Project();
    Project(Project&&) noexcept;
    Project& operator=(Project&&) noexcept;
    Project(const Project&) = delete;
    Project& operator=(const Project&) = delete;

    // -- identity --
    [[nodiscard]] const std::string& name() const noexcept;
    void set_name(std::string);                         // not undoable; marks dirty
    // Project directory (.gwproj); empty until saved or opened.
    [[nodiscard]] const std::filesystem::path& location() const noexcept;
    // Directory holding runs/<id>/ work directories (contracts-v2, E32):
    //   saved/opened project: location() / "runs";
    //   unsaved project:      <system temp>/geostat-workbench/unsaved-<session id>/runs,
    //                         a per-Project scratch root (not created until a run needs it).
    // The first save_as() moves the scratch runs/ into the project and deletes the
    // scratch root. RunRecord::workdir ("runs/<id>") resolves against
    // runs_root().parent_path().
    [[nodiscard]] std::filesystem::path runs_root() const;
    [[nodiscard]] bool is_dirty() const noexcept;       // unsaved changes exist

    // -- read --
    [[nodiscard]] bool contains(ObjectId) const noexcept;
    [[nodiscard]] std::optional<ObjectInfo> info(ObjectId) const;
    [[nodiscard]] const ObjectValue* find(ObjectId) const noexcept;
    [[nodiscard]] std::shared_ptr<const ObjectValue> snapshot(ObjectId) const;
    [[nodiscard]] std::vector<ObjectId> list(ObjectKind) const;   // in insertion order
    [[nodiscard]] std::vector<ObjectId> list_all() const;
    [[nodiscard]] std::string name_of(ObjectId) const;            // "" if unknown
    [[nodiscard]] Revision revision_of(ObjectId) const noexcept;  // 0 if unknown
    [[nodiscard]] std::vector<Dependency> dependencies_of(ObjectId) const;
    [[nodiscard]] std::vector<ObjectId> dependents_of(ObjectId) const;  // direct dependents
    [[nodiscard]] bool is_stale(ObjectId) const noexcept;
    // contracts-v5: revision at which `part` of the object last changed;
    // nullopt when the object or the part does not exist.
    [[nodiscard]] std::optional<Revision> part_revision(ObjectId, std::string_view part) const;
    // True when this one dependency makes its dependent stale (the rule of is_stale).
    [[nodiscard]] bool is_dependency_stale(const Dependency&) const noexcept;

    // Typed access: nullptr / empty when the id is unknown or of another kind.
    template <class T>
    [[nodiscard]] const T* get(Ref<T> r) const noexcept {
        const ObjectValue* v = find(r.id);
        return v ? std::get_if<T>(v) : nullptr;
    }
    template <class T>
    [[nodiscard]] std::shared_ptr<const T> snapshot(Ref<T> r) const {
        auto v = snapshot(r.id);
        if (!v) return {};
        const T* p = std::get_if<T>(v.get());
        return p ? std::shared_ptr<const T>(std::move(v), p) : std::shared_ptr<const T>{};
    }

    // -- active selection (not undoable; emits ActiveChanged) --
    [[nodiscard]] const ActiveSelection& active() const noexcept;
    void set_active(ActiveSelection);

    // -- seeds: odd, distinct per call, persisted so a reopened project continues --
    [[nodiscard]] std::int64_t next_seed();
    // The seed of a new simulation: settings().fixed_seed when set, else next_seed().
    [[nodiscard]] std::int64_t draw_seed();

    // -- modelling settings (gw/model/settings.hpp; not undoable; emits SettingsChanged) --
    [[nodiscard]] const ModellingSettings& settings() const noexcept;
    void set_settings(ModellingSettings);

    // -- write: only through commands --
    // Executes and pushes onto the undo stack (merging with the top entry when
    // ICommand::can_merge_with says so). On failure nothing changes, no events.
    Result<void> execute(std::unique_ptr<gs::core::ICommand>);
    Result<void> undo();
    Result<void> redo();
    [[nodiscard]] bool can_undo() const noexcept;
    [[nodiscard]] bool can_redo() const noexcept;
    [[nodiscard]] std::string undo_label() const;
    [[nodiscard]] std::string redo_label() const;
    void clear_undo_stack();

    // -- notification (Qt-free; gw_ui adapts it to a QObject signal) --
    using Listener = std::function<void(std::span<const ChangeEvent>)>;
    [[nodiscard]] int subscribe(Listener);
    void unsubscribe(int token);

    // -- run log (append-only, outside undo) --
    // Adds the record with state Running and started = now; returns its id.
    // The record's workdir is runs/<id>/ (created by the caller/orchestrator).
    [[nodiscard]] ObjectId begin_run(RunRecord);
    // Sets the final state (Succeeded/Failed/Cancelled), finished = now, outputs.
    Result<void> finish_run(ObjectId run, RunRecord::State final_state,
                            std::vector<ObjectId> outputs, std::string log_tail = {});
    // contracts-v3: the same, plus the process exit code (GSLIB; informative)
    // and run notes produced while running (estimator conventions, importer
    // remarks), appended to RunRecord::notes after the binding notes.
    struct RunCompletion {
        RunRecord::State state = RunRecord::State::Succeeded;
        std::vector<ObjectId> outputs;
        std::string log_tail;
        std::optional<int> exit_code;          // nullopt = keep RunRecord::exit_code
        std::vector<std::string> notes;        // appended to RunRecord::notes
        // Fix round B: a service that ran an external program (gslib.kt3d,
        // gslib.sgsim, gslib.sisim behind IEstimator / ISimulator) reports
        // the .par text and the program's final values; stored in
        // RunRecord::par_text and RunRecord::parameters["gslib"].
        std::optional<std::string> par_text;
        nlohmann::json backend_values;         // null = none
        std::optional<std::string> backend_version;
    };
    Result<void> finish_run(ObjectId run, RunCompletion completion);
    [[nodiscard]] std::vector<ObjectId> runs() const { return list(ObjectKind::RunRecord); }

    // -- staged run directories (fix/leftovers: simulations are recorded only on success) --
    // A job that writes files before its outcome is known writes them into a
    // staging directory runs_root()/.staging/<uuid>/ (same volume as runs/<id>/),
    // while no RunRecord exists. begin_staged_run moves the directory to
    // runs/<id>/ (a rename; copy + delete across volumes) and begins the record
    // in one step; on error nothing is recorded and the staging directory stays
    // for release_staging_dir. release_staging_dir removes a directory that is
    // not committed (failed, cancelled or abandoned job). Staging directories
    // this Project does not hold (crash leftovers) are removed by open() and
    // save(); save_as() does not copy staging directories.
    [[nodiscard]] Result<std::filesystem::path> create_staging_dir();
    void release_staging_dir(const std::filesystem::path& dir);
    [[nodiscard]] Result<ObjectId> begin_staged_run(RunRecord, const std::filesystem::path& staging_dir);

    // -- persistence (docs/gwproj-v1.md) --
    [[nodiscard]] static Result<Project> open(const std::filesystem::path& gwproj_dir);
    Result<void> save();                                    // to location(); fails if empty
    Result<void> save_as(const std::filesystem::path& gwproj_dir);

    struct Impl;   // defined by the implementation (WS6); also used by the generic commands

private:
    ObjectId insert_run(ObjectId id, RunRecord rec);   // begin_run / begin_staged_run
    std::unique_ptr<Impl> impl_;
    friend struct ProjectAccess;
};

// Low-level, non-undoable mutation primitives used by the generic commands
// below. Each call records events into the batch of the command currently
// executing. Defined with the implementation; not for use outside gw_model.
struct ProjectAccess;

// contracts-v5 (review UI H1): dependencies on the parts of a dataset that an
// operation reads: the listed columns, the X/Y/Z coordinate columns (when
// `coordinates`) and the weight set, each at the dataset's current revision.
// Unknown names are kept (a later column of that name counts as a change).
[[nodiscard]] std::vector<Dependency> dataset_dependencies(const Project&, ObjectId dataset,
                                                           const std::vector<std::string>& columns,
                                                           const std::optional<std::string>& weight_set = std::nullopt,
                                                           bool coordinates = true);

// ---- generic commands ------------------------------------------------------------------
// Factories return the command; pass it to Project::execute(). The Project&
// must outlive the command. Kinds are checked at execute() time (InvalidArgument,
// detail "gw.project.kind_mismatch" / "gw.project.unknown_object").

// Adds a new object under a caller-chosen id (ObjectId::generate()), so the
// caller knows the id before executing.
// D47: coordinate reference systems. The CRS of an object: its own (Dataset,
// Grid) when set, else the CRS its inputs give (GridStack, ...; through the
// dependencies, a few levels deep). inputs_crs: the CRS a result of these inputs
// takes (the first input with a CRS) and one warning per input whose CRS
// differs (nothing is reprojected). add_object / replace_object give a Dataset
// or Grid without a CRS the inputs' CRS (replace_object only with new
// dependencies, i.e. a re-run; an edit such as "set CRS: none" is kept).
[[nodiscard]] Crs effective_crs(const Project&, ObjectId);
struct InputCrs {
    Crs crs;
    std::vector<std::string> warnings;
};
[[nodiscard]] InputCrs inputs_crs(const Project&, const std::vector<Dependency>&);

[[nodiscard]] std::unique_ptr<gs::core::ICommand> add_object(Project&, ObjectId id, ObjectValue value,
                                                             std::string name,
                                                             std::vector<Dependency> dependencies = {});
// Replaces the value (same kind) and bumps the revision. Consecutive replaces of
// the same object merge into one undo entry (slider drags).
// new_dependencies: std::nullopt keeps the current list.
// label: undo text ("" = "Edit <name>"); replaces merge only with the same label
// (review UI L6: spin-box steps of one field are one undo entry).
[[nodiscard]] std::unique_ptr<gs::core::ICommand> replace_object(
    Project&, ObjectId, ObjectValue new_value,
    std::optional<std::vector<Dependency>> new_dependencies = std::nullopt, std::string label = {});
// Emits Modified; the revision is unchanged, so dependents do not become stale.
[[nodiscard]] std::unique_ptr<gs::core::ICommand> rename_object(Project&, ObjectId, std::string new_name);
// Review UI L6: the user accepts a stale object as it is. Every dependency
// whose input still exists is recorded at the input's current revision, so
// the object is no longer stale. The value and the revision are unchanged
// (like rename_object), so objects built from it do not become stale.
// Dependencies on removed objects are kept. Undo restores the old list.
[[nodiscard]] std::unique_ptr<gs::core::ICommand> accept_dependencies(Project&, ObjectId,
                                                                      std::string label = {});
// Removes the object; dependents become stale (their dependency lists are kept).
// Review UI L3: entries of the active selection naming it are cleared (and
// restored by undo).
// RunRecords cannot be removed (the run log is append-only): detail
// "gw.project.run_log_append_only".
[[nodiscard]] std::unique_ptr<gs::core::ICommand> remove_object(Project&, ObjectId);
// Pins (value) or relinks (std::nullopt) one field of a ParameterSet.
[[nodiscard]] std::unique_ptr<gs::core::ICommand> set_binding_override(
    Project&, ObjectId parameter_set, std::string field, std::optional<nlohmann::json> value);
// Groups commands into one undo entry and one event batch; executed in order,
// undone in reverse. If one fails, the already executed ones are undone.
[[nodiscard]] std::unique_ptr<gs::core::ICommand> make_macro_command(
    std::string label, std::vector<std::unique_ptr<gs::core::ICommand>> commands);

}  // namespace gw
