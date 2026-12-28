// gw/model/project.hpp — the session: object store, undo stack, batched
// events, staleness, seeds, run log (contract C2). Persistence (open/save)
// is in project_io.cpp.
#include "gw/model/project.hpp"

#include "project_impl.hpp"
#include "run_log_io.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace gw {

namespace {

Error reentrant_error() {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.project.reentrant",
                         "Project::execute/undo/redo called from a listener or a running command");
}

}  // namespace

// ---- Impl / ProjectAccess ------------------------------------------------------------
void Project::Impl::record(ChangeEvent ev) { batch.push_back(ev); }

Revision ProjectAccess::next_revision(Project& p, const ObjectId& id) {
    auto& hi = impl(p).rev_high[id];
    return ++hi;
}

Result<void> ProjectAccess::insert(Project& p, Entry e, std::size_t pos) {
    auto& m = impl(p);
    if (e.id.is_null())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.null_id", "object id is null");
    if (m.objects.contains(e.id))
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.duplicate_id",
                             "an object with id " + e.id.to_string() + " already exists");
    if (!e.value)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.no_value", "object has no value");
    e.kind = kind_of(*e.value);
    auto& hi = m.rev_high[e.id];
    hi = std::max(hi, e.rev);
    const ChangeEvent ev{e.id, e.kind, ChangeKind::Added, e.rev};
    const ObjectId id = e.id;
    m.objects.emplace(id, std::move(e));
    pos = std::min(pos, m.order.size());
    m.order.insert(m.order.begin() + static_cast<std::ptrdiff_t>(pos), id);
    emit(p, ev);
    return {};
}

Result<std::pair<Entry, std::size_t>> ProjectAccess::erase(Project& p, const ObjectId& id) {
    auto& m = impl(p);
    auto it = m.objects.find(id);
    if (it == m.objects.end())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.unknown_object",
                             "no object with id " + id.to_string());
    Entry e = std::move(it->second);
    m.objects.erase(it);
    auto oit = std::find(m.order.begin(), m.order.end(), id);
    const auto pos = static_cast<std::size_t>(oit - m.order.begin());
    if (oit != m.order.end()) m.order.erase(oit);
    if (e.kind == ObjectKind::GridStack) m.removed_stacks.insert(id);
    emit(p, ChangeEvent{id, e.kind, ChangeKind::Removed, 0});
    return std::pair<Entry, std::size_t>{std::move(e), pos};
}

Result<Entry> ProjectAccess::update(Project& p, Entry e, ChangeKind change) {
    auto& m = impl(p);
    auto it = m.objects.find(e.id);
    if (it == m.objects.end())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.unknown_object",
                             "no object with id " + e.id.to_string());
    if (!e.value || kind_of(*e.value) != it->second.kind)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.kind_mismatch",
                             "replacement value has another kind");
    e.kind = it->second.kind;
    auto& hi = m.rev_high[e.id];
    hi = std::max(hi, e.rev);
    const ChangeEvent ev{e.id, e.kind, change, e.rev};
    Entry old = std::exchange(it->second, std::move(e));
    emit(p, ev);
    return old;
}

void ProjectAccess::emit(Project& p, ChangeEvent ev) {
    auto& m = impl(p);
    if (m.executing) {
        m.record(ev);
        return;
    }
    // Outside a command (set_active, run log): deliver as a batch of one.
    m.dirty = true;
    const std::vector<ChangeEvent> one{ev};
    auto listeners = m.listeners;   // listeners may (un)subscribe while called
    const bool was = m.delivering;
    m.delivering = true;
    for (auto& [tok, fn] : listeners)
        if (fn && m.listeners.contains(tok)) fn(std::span<const ChangeEvent>(one));
    m.delivering = was;
}

// ---- Project: lifetime and identity -----------------------------------------------------
Project::Project() : impl_(std::make_unique<Impl>()) {}
Project::~Project() = default;
Project::Project(Project&&) noexcept = default;
Project& Project::operator=(Project&&) noexcept = default;

const std::string& Project::name() const noexcept { return impl_->name; }
void Project::set_name(std::string n) {
    impl_->name = std::move(n);
    impl_->dirty = true;
}
const std::filesystem::path& Project::location() const noexcept { return impl_->location; }
std::filesystem::path Project::runs_root() const {
    return (impl_->location.empty() ? impl_->scratch_root() : impl_->location) / "runs";
}
bool Project::is_dirty() const noexcept { return impl_->dirty; }

// ---- read ---------------------------------------------------------------------------------
bool Project::contains(ObjectId id) const noexcept { return impl_->objects.contains(id); }

std::optional<ObjectInfo> Project::info(ObjectId id) const {
    const Entry* e = impl_->entry(id);
    if (!e) return std::nullopt;
    return ObjectInfo{e->id, e->kind, e->name, e->rev, e->deps, impl_->stale(*e)};
}

const ObjectValue* Project::find(ObjectId id) const noexcept {
    const Entry* e = impl_->entry(id);
    return e ? e->value.get() : nullptr;
}

std::shared_ptr<const ObjectValue> Project::snapshot(ObjectId id) const {
    const Entry* e = impl_->entry(id);
    return e ? e->value : nullptr;
}

std::vector<ObjectId> Project::list(ObjectKind k) const {
    std::vector<ObjectId> out;
    for (const auto& id : impl_->order)
        if (impl_->objects.at(id).kind == k) out.push_back(id);
    return out;
}

std::vector<ObjectId> Project::list_all() const { return impl_->order; }

std::string Project::name_of(ObjectId id) const {
    const Entry* e = impl_->entry(id);
    return e ? e->name : std::string{};
}

Revision Project::revision_of(ObjectId id) const noexcept {
    const Entry* e = impl_->entry(id);
    return e ? e->rev : 0;
}

std::vector<Dependency> Project::dependencies_of(ObjectId id) const {
    const Entry* e = impl_->entry(id);
    return e ? e->deps : std::vector<Dependency>{};
}

std::vector<ObjectId> Project::dependents_of(ObjectId id) const {
    std::vector<ObjectId> out;
    for (const auto& oid : impl_->order) {
        const auto& e = impl_->objects.at(oid);
        for (const auto& d : e.deps)
            if (d.id == id) {
                out.push_back(oid);
                break;
            }
    }
    return out;
}

bool Project::is_stale(ObjectId id) const noexcept {
    const Entry* e = impl_->entry(id);
    return e && impl_->stale(*e);
}

// ---- active selection, seeds ----------------------------------------------------------------
const ActiveSelection& Project::active() const noexcept { return impl_->active; }

void Project::set_active(ActiveSelection a) {
    if (a == impl_->active) return;
    impl_->active = std::move(a);
    impl_->dirty = true;
    ProjectAccess::emit(*this, ChangeEvent{ObjectId{}, ObjectKind::Dataset, ChangeKind::ActiveChanged, 0});
}

std::int64_t Project::next_seed() {
    std::int64_t s = impl_->next_seed;
    if (s % 2 == 0) ++s;   // always odd (also repairs a hand-edited project.json)
    impl_->next_seed = s + 2;
    impl_->dirty = true;
    return s;
}

std::int64_t Project::draw_seed() {
    if (impl_->settings.fixed_seed) return *impl_->settings.fixed_seed;
    return next_seed();
}

const ModellingSettings& Project::settings() const noexcept { return impl_->settings; }

void Project::set_settings(ModellingSettings s) {
    if (s == impl_->settings) return;
    impl_->settings = std::move(s);
    impl_->dirty = true;
    ProjectAccess::emit(*this, ChangeEvent{ObjectId{}, ObjectKind::Dataset, ChangeKind::SettingsChanged, 0});
}

std::string_view sill_policy_name(SillPolicy s) noexcept {
    switch (s) {
        case SillPolicy::Require: return "require";
        case SillPolicy::Rescale: return "rescale";
        case SillPolicy::AsIs: return "as-is";
    }
    return "require";
}

std::optional<SillPolicy> sill_policy_from_name(std::string_view n) noexcept {
    if (n == "require") return SillPolicy::Require;
    if (n == "rescale") return SillPolicy::Rescale;
    if (n == "as-is" || n == "asis" || n == "as_is") return SillPolicy::AsIs;
    return std::nullopt;
}

// ---- commands, undo ---------------------------------------------------------------------------
namespace {

// Runs 'apply' as one batch: events are collected, staleness flips added, and
// the whole batch delivered once after the command has been fully applied.
// contracts-v3: 'on_applied' runs after a successful apply and BEFORE the
// events are delivered (undo/redo stack bookkeeping), so listeners observe
// the final undo state.
template <class Fn, class After>
Result<void> run_batch(Project& p, Fn&& apply, After&& on_applied) {
    auto& m = ProjectAccess::impl(p);
    if (m.executing || m.delivering) return reentrant_error();
    m.executing = true;
    m.batch.clear();
    m.stale_before = m.stale_set();
    Result<void> r = apply();
    if (!r) {
        m.batch.clear();
        m.executing = false;
        return r;
    }
    // Staleness: report every object whose stale flag flipped (not those that
    // were themselves added or removed in this batch).
    std::unordered_set<ObjectId> touched;
    for (const auto& ev : m.batch)
        if (ev.change == ChangeKind::Added || ev.change == ChangeKind::Removed) touched.insert(ev.id);
    const auto after = m.stale_set();
    for (const auto& id : m.order) {
        if (touched.contains(id)) continue;
        const bool was = m.stale_before.contains(id);
        const bool now = after.contains(id);
        if (was != now) {
            const Entry& e = m.objects.at(id);
            m.batch.push_back(ChangeEvent{id, e.kind, ChangeKind::StalenessChanged, e.rev});
        }
    }
    m.dirty = true;
    std::vector<ChangeEvent> events = std::move(m.batch);
    m.batch.clear();
    m.executing = false;
    on_applied();
    if (!events.empty()) {
        m.delivering = true;
        auto listeners = m.listeners;
        for (auto& [tok, fn] : listeners)
            if (fn && m.listeners.contains(tok)) fn(std::span<const ChangeEvent>(events));
        m.delivering = false;
    }
    return {};
}

}  // namespace

Result<void> Project::execute(std::unique_ptr<gs::core::ICommand> cmd) {
    if (!cmd)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.null_command", "command is null");
    gs::core::ICommand* raw = cmd.get();
    auto& m = *impl_;
    return run_batch(*this, [&] { return raw->execute(); }, [&] {
        if (m.merge_allowed && !m.undo_stack.empty() && m.undo_stack.back()->can_merge_with(*cmd))
            m.undo_stack.back()->merge_from(*cmd);
        else
            m.undo_stack.push_back(std::move(cmd));
        m.redo_stack.clear();
        m.merge_allowed = true;
    });
}

Result<void> Project::undo() {
    auto& m = *impl_;
    if (m.executing || m.delivering) return reentrant_error();
    if (m.undo_stack.empty())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.nothing_to_undo", "nothing to undo");
    gs::core::ICommand* raw = m.undo_stack.back().get();
    return run_batch(*this, [&] { return raw->undo(); }, [&] {
        m.redo_stack.push_back(std::move(m.undo_stack.back()));
        m.undo_stack.pop_back();
        m.merge_allowed = false;
    });
}

Result<void> Project::redo() {
    auto& m = *impl_;
    if (m.executing || m.delivering) return reentrant_error();
    if (m.redo_stack.empty())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.nothing_to_redo", "nothing to redo");
    gs::core::ICommand* raw = m.redo_stack.back().get();
    return run_batch(*this, [&] { return raw->execute(); }, [&] {
        m.undo_stack.push_back(std::move(m.redo_stack.back()));
        m.redo_stack.pop_back();
        m.merge_allowed = false;
    });
}

bool Project::can_undo() const noexcept { return !impl_->undo_stack.empty(); }
bool Project::can_redo() const noexcept { return !impl_->redo_stack.empty(); }
std::string Project::undo_label() const {
    return impl_->undo_stack.empty() ? std::string{} : impl_->undo_stack.back()->label();
}
std::string Project::redo_label() const {
    return impl_->redo_stack.empty() ? std::string{} : impl_->redo_stack.back()->label();
}
void Project::clear_undo_stack() {
    impl_->undo_stack.clear();
    impl_->redo_stack.clear();
    impl_->merge_allowed = false;
}

// ---- listeners ------------------------------------------------------------------------------
int Project::subscribe(Listener l) {
    const int tok = impl_->next_token++;
    impl_->listeners.emplace(tok, std::move(l));
    return tok;
}
void Project::unsubscribe(int token) { impl_->listeners.erase(token); }

// ---- run log ----------------------------------------------------------------------------------
ObjectId Project::begin_run(RunRecord rec) {
    const ObjectId id = ObjectId::generate();
    rec.state = RunRecord::State::Running;
    rec.started = std::chrono::system_clock::now();
    if (rec.workdir.empty()) rec.workdir = std::filesystem::path("runs") / id.to_string();
    Entry e;
    e.id = id;
    e.kind = ObjectKind::RunRecord;
    e.name = rec.operation;
    e.rev = ProjectAccess::next_revision(*this, id);
    e.value = std::make_shared<const ObjectValue>(std::in_place_type<RunRecord>, std::move(rec));
    const auto value = e.value;
    (void)ProjectAccess::insert(*this, std::move(e), impl_->order.size());
    impl_->dirty = true;
    if (!impl_->location.empty())   // best effort: the record must exist before the run starts
        (void)detail::write_run_json(impl_->location, id, std::get<RunRecord>(*value));
    return id;
}

Result<void> Project::finish_run(ObjectId run, RunRecord::State final_state,
                                 std::vector<ObjectId> outputs, std::string log_tail) {
    RunCompletion c;
    c.state = final_state;
    c.outputs = std::move(outputs);
    c.log_tail = std::move(log_tail);
    return finish_run(run, std::move(c));
}

Result<void> Project::finish_run(ObjectId run, RunCompletion completion) {
    const RunRecord::State final_state = completion.state;
    const Entry* e = impl_->entry(run);
    if (!e || e->kind != ObjectKind::RunRecord)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.unknown_object",
                             "no run record with id " + run.to_string());
    if (final_state != RunRecord::State::Succeeded && final_state != RunRecord::State::Failed &&
        final_state != RunRecord::State::Cancelled)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.invalid_run_state",
                             "finish_run needs Succeeded, Failed or Cancelled");
    RunRecord rec = std::get<RunRecord>(*e->value);
    if (rec.is_terminal())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.project.run_finished",
                             "run " + run.to_string() + " has already finished");
    rec.state = final_state;
    rec.finished = std::chrono::system_clock::now();
    rec.outputs = std::move(completion.outputs);
    if (!completion.log_tail.empty()) rec.log_tail = std::move(completion.log_tail);
    if (completion.exit_code) rec.exit_code = *completion.exit_code;
    for (auto& n : completion.notes) rec.notes.push_back(std::move(n));
    if (completion.par_text) rec.par_text = std::move(*completion.par_text);
    if (!completion.backend_values.is_null()) {
        if (!rec.parameters.is_object()) rec.parameters = nlohmann::json::object();
        rec.parameters["gslib"] = std::move(completion.backend_values);
    }
    if (completion.backend_version) rec.backend_version = std::move(*completion.backend_version);
    Entry ne = *e;
    ne.rev = ProjectAccess::next_revision(*this, run);
    ne.value = std::make_shared<const ObjectValue>(std::in_place_type<RunRecord>, std::move(rec));
    const auto value = ne.value;
    auto r = ProjectAccess::update(*this, std::move(ne), ChangeKind::RunStateChanged);
    if (!r) return r.error();
    impl_->dirty = true;
    if (!impl_->location.empty())
        (void)detail::write_run_json(impl_->location, run, std::get<RunRecord>(*value));
    return {};
}

}  // namespace gw
