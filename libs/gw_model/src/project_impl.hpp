#pragma once
// =============================================================================
//  project_impl.hpp — internal: Project::Impl and the ProjectAccess mutation
//  primitives used by the generic commands (commands.cpp) and persistence.
//  Not installed; not part of any contract.
// =============================================================================

#include "gw/model/project.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gw {

// One stored object. The value is immutable once stored; edits swap the pointer,
// so snapshots handed to jobs stay valid.
struct Entry {
    ObjectId id;
    ObjectKind kind = ObjectKind::Dataset;
    std::string name;
    Revision rev = 0;
    std::vector<Dependency> deps;
    std::shared_ptr<const ObjectValue> value;
    std::map<std::string, Revision> part_revs;   // contracts-v5 (Dependency::part)
};

// Part revisions of `value` stored at revision `rev`: parts equal to those of
// `previous` (same name and content) keep their revision from `previous_revs`,
// the others get `rev`. Empty for kinds without parts.
[[nodiscard]] std::map<std::string, Revision> part_revisions(const ObjectValue& value, Revision rev,
                                                             const ObjectValue* previous = nullptr,
                                                             const std::map<std::string, Revision>* previous_revs = nullptr);

inline constexpr std::int64_t kFirstSeed = 69069;

// Staging directories of jobs not yet recorded: runs/<kStagingDirName>/<uuid>/
// (Project::create_staging_dir). sweep_staging removes those not in `live`.
inline constexpr const char* kStagingDirName = ".staging";
void sweep_staging(const std::filesystem::path& runs_dir, const std::set<std::filesystem::path>& live);

// Key of a GridStack storage path in Project::Impl::moved_stack_files.
[[nodiscard]] std::string stack_key(const std::filesystem::path&);

struct Project::Impl {
    std::string name;
    std::filesystem::path location;
    ObjectId session = ObjectId::generate();   // names the scratch root of an unsaved project
    [[nodiscard]] std::filesystem::path scratch_root() const {
        std::error_code ec;
        auto tmp = std::filesystem::temp_directory_path(ec);
        if (ec) tmp = std::filesystem::current_path(ec);
        return tmp / "geostat-workbench" / ("unsaved-" + session.to_string());
    }
    ActiveSelection active;
    std::int64_t next_seed = kFirstSeed;
    ModellingSettings settings;
    bool dirty = false;

    std::unordered_map<ObjectId, Entry> objects;
    std::vector<ObjectId> order;                       // insertion order
    std::unordered_map<ObjectId, Revision> rev_high;   // highest revision ever used per id

    std::vector<std::unique_ptr<gs::core::ICommand>> undo_stack;
    std::vector<std::unique_ptr<gs::core::ICommand>> redo_stack;
    bool merge_allowed = false;   // only an execute directly after an execute may merge

    std::map<int, Listener> listeners;
    int next_token = 1;

    bool executing = false;    // a command is being applied; events go to 'batch'
    bool delivering = false;   // listeners are being called
    std::vector<ChangeEvent> batch;
    std::unordered_set<ObjectId> stale_before;

    // Persistence bookkeeping: what is on disk at 'location'.
    std::unordered_map<ObjectId, Revision> saved_revs;
    std::unordered_map<ObjectId, std::string> saved_names;
    std::vector<ObjectId> saved_ids;
    std::unordered_set<ObjectId> removed_stacks;   // GridStacks removed this session (files kept for undo)
    std::unordered_set<ObjectId> force_write;   // e.g. Running → Interrupted on open
    // Review UI H2: where GridStack storage files went when a save copied them
    // into the project (file → file) or moved a scratch root (dir → dir). Values
    // held by undo/redo commands keep their old path; ProjectAccess::insert and
    // update repoint them to the moved file when the old one is gone.
    std::map<std::string, std::filesystem::path> moved_stack_files;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moved_roots;
    void relocate_stack(Entry& e) const;
    // Staging directories held by running jobs (Project::create_staging_dir), and
    // a scratch root whose removal waits for them (save_as of an unsaved project).
    std::set<std::filesystem::path> live_staging;
    std::filesystem::path pending_scratch_removal;
    void drop_pending_scratch();

    [[nodiscard]] const Entry* entry(const ObjectId& id) const noexcept {
        auto it = objects.find(id);
        return it == objects.end() ? nullptr : &it->second;
    }
    [[nodiscard]] bool stale(const Entry& e) const noexcept {
        for (const auto& d : e.deps)
            if (stale_dependency(d)) return true;
        return false;
    }
    [[nodiscard]] bool stale_dependency(const Dependency& d) const noexcept {
        const Entry* src = entry(d.id);
        if (!src) return true;
        if (d.part.empty() || src->part_revs.empty()) return src->rev != d.rev;
        if (d.rev > src->rev) return true;   // the input was rolled back below the recorded revision
        const auto it = src->part_revs.find(d.part);
        return it == src->part_revs.end() || it->second > d.rev;
    }
    [[nodiscard]] std::unordered_set<ObjectId> stale_set() const {
        std::unordered_set<ObjectId> s;
        for (const auto& [id, e] : objects)
            if (stale(e)) s.insert(id);
        return s;
    }
    void record(ChangeEvent ev);
};

// Non-undoable mutation primitives. Each records its event into the current
// batch (or delivers it at once when no command is running).
struct ProjectAccess {
    static Project::Impl& impl(Project& p) noexcept { return *p.impl_; }
    static const Project::Impl& impl(const Project& p) noexcept { return *p.impl_; }

    // Next fresh revision for an object (monotonic per id, never reused, so a
    // dependent built against an undone revision is never mistaken for fresh).
    static Revision next_revision(Project&, const ObjectId&);
    // Inserts at position 'pos' of the insertion order (clamped). Emits Added.
    static Result<void> insert(Project&, Entry, std::size_t pos);
    // Removes; returns the entry and its position. Emits Removed.
    static Result<std::pair<Entry, std::size_t>> erase(Project&, const ObjectId&);
    // Replaces the entry with the same id; returns the previous one. Emits
    // 'change' (Modified or RunStateChanged).
    static Result<Entry> update(Project&, Entry, ChangeKind change = ChangeKind::Modified);
    // Delivers or batches a single event (used outside commands).
    static void emit(Project&, ChangeEvent);
};

}  // namespace gw
