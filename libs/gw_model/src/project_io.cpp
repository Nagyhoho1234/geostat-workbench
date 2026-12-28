// project_io.cpp — Project::open / save / save_as (docs/gwproj-v1.md §6).
//
// Save order: sidecars (data/, grids/) → objects/ → project.json last, every
// file atomically. Only objects whose revision or name changed since the last
// save are rewritten. Files of removed objects (and crash leftovers) are
// deleted after project.json has been written.
#include "gw/model/persistence.hpp"
#include "gw/model/project.hpp"
#include "gw/model/utf8_path.hpp"

#include "file_io.hpp"
#include "json_codec.hpp"
#include "persistence_internal.hpp"
#include "project_impl.hpp"
#include "run_log_io.hpp"

#include <system_error>
#include <utility>

namespace gw {

namespace {

namespace pd = persistence::detail;
using persistence::Layout;

std::string default_name(const std::filesystem::path& dir) {
    const auto stem = dir.filename().empty() ? dir.parent_path().filename() : dir.filename();
    const auto u8 = stem.u8string();
    std::string s(u8.begin(), u8.end());
    const std::string ext = ".gwproj";
    if (s.size() > ext.size() && s.compare(s.size() - ext.size(), ext.size(), ext) == 0) s.resize(s.size() - ext.size());
    return s;
}

bool same_file(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec;
    if (!std::filesystem::exists(a, ec) || !std::filesystem::exists(b, ec)) return false;
    return std::filesystem::equivalent(a, b, ec);
}

// Deletes <dir>/<uuid><ext> files whose uuid is not in 'keep', plus *.tmp leftovers.
void sweep(const std::filesystem::path& dir, std::string_view ext, const std::unordered_set<ObjectId>& keep) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return;
    for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
        if (!de.is_regular_file(ec)) continue;
        const std::string fn = utf8_of(de.path().filename());
        if (fn.size() > 4 && fn.compare(fn.size() - 4, 4, ".tmp") == 0) {
            std::filesystem::remove(de.path(), ec);
            continue;
        }
        if (fn.size() != 36 + ext.size() || fn.compare(36, ext.size(), ext) != 0) continue;
        auto id = ObjectId::parse(std::string_view(fn).substr(0, 36));
        if (id && !keep.contains(*id)) std::filesystem::remove(de.path(), ec);
    }
}

Result<void> ensure_dir(const std::filesystem::path& d) {
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    if (ec) return pd::io_error(d, "cannot create directory: " + ec.message());
    return {};
}

}  // namespace

// Implementation shared by save() and save_as(); a friend through ProjectAccess.
struct ProjectSaver {
    static Result<void> save_to(Project& p, const std::filesystem::path& root, bool full) {
        auto& m = ProjectAccess::impl(p);
        const Layout layout{root};
        for (const auto& d : {layout.root, layout.objects_dir(), layout.data_dir(), layout.grids_dir(), layout.runs_dir()})
            if (auto r = ensure_dir(d); !r) return r;

        std::vector<std::pair<ObjectId, std::shared_ptr<const ObjectValue>>> repoint;
        for (const auto& id : m.order) {
            const Entry& e = m.objects.at(id);
            const auto sr = m.saved_revs.find(id);
            const auto sn = m.saved_names.find(id);
            const bool rev_changed = full || m.force_write.contains(id) || sr == m.saved_revs.end() || sr->second != e.rev;
            const bool name_changed = sn == m.saved_names.end() || sn->second != e.name;

            // N-16: the sidecar also carries the part revisions, so a sidecar that
            // wins on load (crash between the two renames) brings its own.
            auto part_revs_json = [&e] {
                nlohmann::json parts = nlohmann::json::object();
                for (const auto& [part, rev] : e.part_revs) parts[part] = rev;
                return parts;
            };
            if (const auto* ds = std::get_if<Dataset>(e.value.get()); ds && rev_changed) {
                const nlohmann::json extra{{"revision", e.rev},
                                           {"part_revisions", part_revs_json()},
                                           {"meta", codec::encode_dataset_meta(*ds)}};
                if (auto r = pd::write_gwcol_ex(layout.column_file(id), ds->columns, extra); !r) return r;
            } else if (const auto* g = std::get_if<Grid>(e.value.get()); g && rev_changed) {
                const nlohmann::json extra{{"revision", e.rev}, {"part_revisions", part_revs_json()}};
                if (auto r = pd::write_gwgrid_ex(layout.grid_file(id), *g, extra); !r) return r;
            } else if (const auto* gs = std::get_if<GridStack>(e.value.get())) {
                const auto target = layout.grid_file(id);
                if (!same_file(gs->storage(), target)) {
                    if (gs->storage().empty())
                        return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.no_storage",
                                             "grid stack '" + e.name + "' has no storage file");
                    std::error_code xec;
                    // Review UI H2 guard: a storage file that is gone but already
                    // saved as grids/<id>.gwgrid is repointed instead of failing.
                    const bool gone = !std::filesystem::exists(gs->storage(), xec);
                    if (!(gone && std::filesystem::exists(target, xec)))
                        if (auto r = pd::copy_file_atomic(gs->storage(), target); !r) return r;
                    auto opened = GridStack::open(target);
                    if (!opened) return opened.error();
                    m.moved_stack_files[stack_key(gs->storage())] = target;
                    repoint.emplace_back(id, std::make_shared<const ObjectValue>(std::move(*opened)));
                }
            }
            if (rev_changed || name_changed) {
                const ObjectInfo info{e.id, e.kind, e.name, e.rev, e.deps, false, e.part_revs};
                if (auto r = persistence::write_json_atomic(layout.object_json(id), persistence::encode_object(info, *e.value));
                    !r)
                    return r;
                if (const auto* rr = std::get_if<RunRecord>(e.value.get()))
                    if (auto r = detail::write_run_json(root, id, *rr); !r) return r;
            }
        }

        persistence::ProjectHeader h;
        h.name = m.name.empty() ? default_name(root) : m.name;
        h.objects = m.order;
        h.active = m.active;
        h.next_seed = m.next_seed;
        h.settings = m.settings;
        if (auto r = persistence::write_json_atomic(layout.project_json(), persistence::encode_header(h)); !r) return r;

        // Committed. Clean up files of removed objects and crash leftovers. Grid
        // stack files of objects removed in this session are kept: an undo can
        // bring the object back, and it refers to its file.
        std::unordered_set<ObjectId> keep(m.order.begin(), m.order.end());
        sweep(layout.objects_dir(), ".json", keep);
        sweep(layout.data_dir(), ".gwcol", keep);
        for (const auto& id : m.removed_stacks) keep.insert(id);
        sweep(layout.grids_dir(), ".gwgrid", keep);
        sweep_staging(layout.runs_dir(), m.live_staging);   // crash leftovers (fix/leftovers)
        std::error_code ec;
        auto tmp_json = layout.project_json();   // N-49: no string() round trip
        tmp_json += ".tmp";
        std::filesystem::remove(tmp_json, ec);

        for (auto& [id, v] : repoint) m.objects.at(id).value = std::move(v);
        m.saved_revs.clear();
        m.saved_names.clear();
        for (const auto& id : m.order) {
            const Entry& e = m.objects.at(id);
            m.saved_revs[id] = e.rev;
            m.saved_names[id] = e.name;
        }
        m.saved_ids = m.order;
        m.force_write.clear();
        m.dirty = false;
        return {};
    }
};

Result<Project> Project::open(const std::filesystem::path& dir) {
    const Layout layout{dir};
    std::error_code ec;
    if (!std::filesystem::is_regular_file(layout.project_json(), ec))
        return make_gw_error(ErrorCode::FileNotFound, persistence::kNotAProject,
                             generic_utf8_of(dir) + " has no project.json");
    auto hj = pd::read_json(layout.project_json());
    if (!hj) return hj.error();
    auto header = persistence::decode_header(*hj);
    if (!header) return header.error();

    Project p;
    auto& m = *p.impl_;
    for (const auto& id : header->objects) {
        const auto file = layout.object_json(id);
        if (!std::filesystem::is_regular_file(file, ec))
            return make_gw_error(ErrorCode::FileNotFound, persistence::kMissingFile,
                                 "listed object " + id.to_string() + " has no file");
        auto oj = pd::read_json(file);
        if (!oj) return oj.error();
        auto decoded = persistence::decode_object(*oj, layout);
        if (!decoded) return decoded.error();
        auto& [info, value] = *decoded;
        if (info.id != id) return pd::corrupt(file, "object id does not match its file name");
        if (m.objects.contains(id)) return pd::corrupt(layout.project_json(), "object listed twice");
        if (auto* rr = std::get_if<RunRecord>(&value); rr && rr->state == RunRecord::State::Running) {
            rr->state = RunRecord::State::Interrupted;
            m.force_write.insert(id);
        }
        Entry e;
        e.id = id;
        e.kind = info.kind;
        e.name = info.name;
        e.rev = info.rev;
        e.deps = std::move(info.dependencies);
        e.value = std::make_shared<const ObjectValue>(std::move(value));
        // Files written before contracts-v5 carry no part revisions: every part
        // counts as changed at the stored revision.
        e.part_revs = info.part_revisions.empty() ? part_revisions(*e.value, e.rev) : std::move(info.part_revisions);
        m.rev_high[id] = e.rev;
        m.saved_revs[id] = e.rev;
        m.saved_names[id] = e.name;
        m.order.push_back(id);
        m.objects.emplace(id, std::move(e));
    }
    m.name = header->name.empty() ? default_name(dir) : header->name;
    m.location = dir;
    m.active = header->active;
    // Review UI L3: drop ids of objects that are not in the project (files of older versions).
    {
        auto& a = m.active;
        auto gone = [&](const auto& field) { return field && !m.objects.contains(field->id); };
        if (gone(a.dataset)) {
            a.dataset.reset();
            a.variables.clear();
            a.weight_set.reset();
        }
        if (gone(a.model)) a.model.reset();
        if (gone(a.indicator_models)) a.indicator_models.reset();
        if (gone(a.coregionalization)) a.coregionalization.reset();
        if (gone(a.grid)) a.grid.reset();
        if (gone(a.transform)) a.transform.reset();
    }
    m.next_seed = header->next_seed > 0 ? header->next_seed : kFirstSeed;
    m.settings = header->settings;
    m.saved_ids = header->objects;
    m.dirty = !m.force_write.empty();
    sweep_staging(layout.runs_dir(), {});   // fix/leftovers: staging of jobs that never committed
    return p;
}

Result<void> Project::save() {
    if (impl_->location.empty())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.no_location",
                             "the project has no location yet; use save_as");
    return ProjectSaver::save_to(*this, impl_->location, false);
}

Result<void> Project::save_as(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!impl_->location.empty() && same_file(impl_->location, dir)) return save();
    if (std::filesystem::exists(dir, ec)) {
        if (!std::filesystem::is_directory(dir, ec))
            return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.target_not_directory",
                                 generic_utf8_of(dir) + " exists and is not a directory");
        const bool empty = std::filesystem::is_empty(dir, ec);
        if (!empty && !std::filesystem::is_regular_file(Layout{dir}.project_json(), ec))
            return make_gw_error(ErrorCode::InvalidArgument, "gw.persist.target_not_empty",
                                 generic_utf8_of(dir) + " is neither empty nor a project");
    }
    // Run directories travel with the project. An unsaved project's runs live
    // in its scratch root (Project::runs_root) and are moved on the first save.
    const bool from_scratch = impl_->location.empty();
    {
        const auto from = from_scratch ? impl_->scratch_root() / "runs" : Layout{impl_->location}.runs_dir();
        if (std::filesystem::is_directory(from, ec)) {
            if (auto r = ensure_dir(Layout{dir}.runs_dir()); !r) return r;
            // Staging directories of running jobs stay where they are (begin_staged_run
            // moves them into the project's runs/ when the job commits).
            for (const auto& d : std::filesystem::directory_iterator(from, ec)) {
                if (d.path().filename() == kStagingDirName) continue;
                std::filesystem::copy(d.path(), Layout{dir}.runs_dir() / d.path().filename(),
                                      std::filesystem::copy_options::recursive |
                                          std::filesystem::copy_options::skip_existing,
                                      ec);
                if (ec) break;
            }
            if (ec) return pd::io_error(from, "cannot copy run directories: " + ec.message());
        }
    }
    auto r = ProjectSaver::save_to(*this, dir, true);
    if (!r) return r;
    if (from_scratch) {
        // Review UI H2: values on the undo stack still name scratch paths.
        impl_->moved_roots.emplace_back(impl_->scratch_root(), dir);
        if (impl_->live_staging.empty()) {
            std::filesystem::remove_all(impl_->scratch_root(), ec);   // best effort
        } else {
            // fix/leftovers: a running job writes into scratch runs/.staging/; the
            // rest goes now, the root when the last staging directory is released.
            std::vector<std::filesystem::path> moved;
            for (const auto& d : std::filesystem::directory_iterator(impl_->scratch_root() / "runs", ec))
                if (d.path().filename() != kStagingDirName) moved.push_back(d.path());
            for (const auto& d : moved) std::filesystem::remove_all(d, ec);
            impl_->pending_scratch_removal = impl_->scratch_root();
        }
    }
    impl_->location = dir;
    if (impl_->name.empty()) impl_->name = default_name(dir);
    impl_->removed_stacks.clear();
    return {};
}

}  // namespace gw
