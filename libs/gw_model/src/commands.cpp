// Generic project commands (contract C2): add, replace (merging), rename,
// remove, binding override, macro. Built on the ProjectAccess primitives.
#include "gw/model/project.hpp"

#include "project_impl.hpp"

#include <optional>
#include <utility>

namespace gw {
namespace {

using gs::core::ICommand;

Error unknown_object(const ObjectId& id) {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.project.unknown_object",
                         "no object with id " + id.to_string());
}
Error run_log_error() {
    return make_gw_error(ErrorCode::InvalidArgument, "gw.project.run_log_append_only",
                         "run records are managed by begin_run/finish_run only");
}

// Clears every entry of the active selection that names `id` (a cleared dataset
// takes its variables and weight set along). Review UI L3.
void drop_from_active(ActiveSelection& a, const ObjectId& id) {
    auto clear = [&](auto& field) {
        if (field && field->id == id) field.reset();
    };
    if (a.dataset && a.dataset->id == id) {
        a.dataset.reset();
        a.variables.clear();
        a.weight_set.reset();
    }
    clear(a.model);
    clear(a.indicator_models);
    clear(a.coregionalization);
    clear(a.grid);
    clear(a.transform);
}

// ---- add ------------------------------------------------------------------------------
class AddObject final : public ICommand {
public:
    AddObject(Project& p, ObjectId id, ObjectValue v, std::string name, std::vector<Dependency> deps)
        : p_(p), id_(id), name_(std::move(name)), deps_(std::move(deps)),
          value_(std::make_shared<const ObjectValue>(std::move(v))) {}

    std::string label() const override { return "Add " + name_; }

    Result<void> execute() override {
        if (kind_of(*value_) == ObjectKind::RunRecord) return run_log_error();
        if (rev_ == 0) rev_ = ProjectAccess::next_revision(p_, id_);   // redo keeps the revision
        Entry e;
        e.id = id_;
        e.name = name_;
        e.rev = rev_;
        e.deps = deps_;
        e.value = value_;
        e.part_revs = part_revisions(*value_, rev_);
        const std::size_t pos = pos_.value_or(ProjectAccess::impl(p_).order.size());
        auto r = ProjectAccess::insert(p_, std::move(e), pos);
        if (!r) {
            if (!pos_) rev_ = 0;
            return r;
        }
        return {};
    }
    Result<void> undo() override {
        auto r = ProjectAccess::erase(p_, id_);
        if (!r) return r.error();
        // Keep the latest state (a later rename/replace may have been undone already,
        // so this is the state as added).
        pos_ = r->second;
        return {};
    }

private:
    Project& p_;
    ObjectId id_;
    std::string name_;
    std::vector<Dependency> deps_;
    std::shared_ptr<const ObjectValue> value_;
    Revision rev_ = 0;
    std::optional<std::size_t> pos_;
};

// ---- replace (merging) ----------------------------------------------------------------------
class ReplaceObject final : public ICommand {
public:
    ReplaceObject(Project& p, ObjectId id, ObjectValue v, std::optional<std::vector<Dependency>> deps,
                  std::string label)
        : p_(p), id_(id), value_(std::make_shared<const ObjectValue>(std::move(v))), deps_(std::move(deps)),
          label_(std::move(label)) {}

    std::string label() const override {
        if (!label_.empty()) return label_;
        return "Edit " + (old_ ? old_->name : p_.name_of(id_));
    }

    Result<void> execute() override {
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        if (cur->kind == ObjectKind::RunRecord) return run_log_error();
        if (kind_of(*value_) != cur->kind)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.project.kind_mismatch",
                                 "replacement value has another kind than the object");
        Entry e = *cur;
        if (!new_) {   // first execution: fresh revision; redo reuses it
            new_ = e;
            new_->value = value_;
            if (deps_) new_->deps = *deps_;
            new_->rev = ProjectAccess::next_revision(p_, id_);
            new_->part_revs = part_revisions(*value_, new_->rev, cur->value.get(), &cur->part_revs);
        }
        new_->name = cur->name;   // names are owned by rename_object
        auto r = ProjectAccess::update(p_, *new_);
        if (!r) return r.error();
        old_ = std::move(*r);
        return {};
    }
    Result<void> undo() override {
        if (!old_) return unknown_object(id_);
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        Entry back = *old_;
        back.name = cur->name;
        auto r = ProjectAccess::update(p_, std::move(back));
        if (!r) return r.error();
        return {};
    }
    bool can_merge_with(const ICommand& next) const override {
        const auto* n = dynamic_cast<const ReplaceObject*>(&next);
        return n && n->id_ == id_ && &n->p_ == &p_ && old_ && n->new_ && n->label_ == label_;
    }
    void merge_from(ICommand& next) override {
        auto& n = static_cast<ReplaceObject&>(next);
        new_ = n.new_;
        value_ = n.value_;
        deps_ = n.deps_;
    }

private:
    Project& p_;
    ObjectId id_;
    std::shared_ptr<const ObjectValue> value_;
    std::optional<std::vector<Dependency>> deps_;
    std::optional<Entry> old_;   // state before the (first) execution
    std::optional<Entry> new_;   // state after
    std::string label_;
};

// ---- rename -----------------------------------------------------------------------------------
// Names are not inputs of anything: a rename emits Modified but keeps the revision,
// so it never makes dependents stale.
class RenameObject final : public ICommand {
public:
    RenameObject(Project& p, ObjectId id, std::string name) : p_(p), id_(id), name_(std::move(name)) {}
    std::string label() const override { return "Rename to " + name_; }
    Result<void> execute() override { return apply(name_, true); }
    Result<void> undo() override { return apply(old_name_, false); }

private:
    Result<void> apply(const std::string& n, bool remember) {
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        Entry e = *cur;
        if (remember) old_name_ = e.name;
        e.name = n;
        auto r = ProjectAccess::update(p_, std::move(e));
        if (!r) return r.error();
        return {};
    }
    Project& p_;
    ObjectId id_;
    std::string name_, old_name_;
};

// ---- accept dependencies (review UI L6) ------------------------------------------------------------
// Records every existing input at its current revision; value and revision stay,
// so the object stops being stale and its own dependents are not touched.
class AcceptDependencies final : public ICommand {
public:
    AcceptDependencies(Project& p, ObjectId id, std::string label) : p_(p), id_(id), label_(std::move(label)) {}
    std::string label() const override { return label_.empty() ? "Accept " + p_.name_of(id_) : label_; }
    Result<void> execute() override {
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        if (cur->kind == ObjectKind::RunRecord) return run_log_error();
        old_deps_ = cur->deps;
        Entry e = *cur;
        for (Dependency& d : e.deps)
            if (const Entry* src = ProjectAccess::impl(p_).entry(d.id)) d.rev = src->rev;
        auto r = ProjectAccess::update(p_, std::move(e));
        if (!r) return r.error();
        return {};
    }
    Result<void> undo() override {
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        Entry e = *cur;
        e.deps = old_deps_;
        auto r = ProjectAccess::update(p_, std::move(e));
        if (!r) return r.error();
        return {};
    }

private:
    Project& p_;
    ObjectId id_;
    std::string label_;
    std::vector<Dependency> old_deps_;
};

// ---- remove -----------------------------------------------------------------------------------
class RemoveObject final : public ICommand {
public:
    RemoveObject(Project& p, ObjectId id) : p_(p), id_(id) {}
    std::string label() const override { return "Remove " + (removed_ ? removed_->name : p_.name_of(id_)); }
    Result<void> execute() override {
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        if (cur->kind == ObjectKind::RunRecord) return run_log_error();
        auto r = ProjectAccess::erase(p_, id_);
        if (!r) return r.error();
        removed_ = std::move(r->first);
        pos_ = r->second;
        // Review UI L3: the active selection does not keep the id of a removed object.
        auto& active = ProjectAccess::impl(p_).active;
        const ActiveSelection before = active;
        drop_from_active(active, id_);
        if (!(active == before)) {
            active_before_ = before;
            ProjectAccess::emit(p_, ChangeEvent{ObjectId{}, ObjectKind::Dataset, ChangeKind::ActiveChanged, 0});
        } else {
            active_before_.reset();
        }
        return {};
    }
    Result<void> undo() override {
        if (!removed_) return unknown_object(id_);
        if (auto r = ProjectAccess::insert(p_, *removed_, pos_); !r) return r;
        if (active_before_) {   // give the restored object its active role back, where still free
            // N-70: only the roles the removal cleared, i.e. those naming id_;
            // a role cleared later by set_active (not undoable) stays cleared.
            auto& a = ProjectAccess::impl(p_).active;
            const ActiveSelection before = a;
            const ActiveSelection& b = *active_before_;
            auto restore = [this](auto& field, const auto& old) {
                if (!field && old && old->id == id_) field = old;
            };
            const bool had_dataset = a.dataset.has_value();
            restore(a.dataset, b.dataset);
            if (!had_dataset && a.dataset && b.dataset && b.dataset->id == id_) {
                a.variables = b.variables;
                a.weight_set = b.weight_set;
            }
            restore(a.model, b.model);
            restore(a.indicator_models, b.indicator_models);
            restore(a.coregionalization, b.coregionalization);
            restore(a.grid, b.grid);
            restore(a.transform, b.transform);
            if (!(a == before))
                ProjectAccess::emit(p_, ChangeEvent{ObjectId{}, ObjectKind::Dataset, ChangeKind::ActiveChanged, 0});
        }
        return {};
    }

private:
    Project& p_;
    ObjectId id_;
    std::optional<Entry> removed_;
    std::size_t pos_ = 0;
    std::optional<ActiveSelection> active_before_;
};

// ---- binding override ---------------------------------------------------------------------------
class SetBindingOverride final : public ICommand {
public:
    SetBindingOverride(Project& p, ObjectId id, std::string field, std::optional<nlohmann::json> v)
        : p_(p), id_(id), field_(std::move(field)), value_(std::move(v)) {}
    std::string label() const override { return (value_ ? "Pin " : "Relink ") + field_; }
    Result<void> execute() override {
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        if (cur->kind != ObjectKind::ParameterSet)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.project.kind_mismatch",
                                 "binding overrides apply to parameter sets only");
        if (!new_) {
            ParameterSet ps = std::get<ParameterSet>(*cur->value);
            if (value_) ps.overrides[field_] = *value_;
            else ps.overrides.erase(field_);
            new_ = *cur;
            new_->value = std::make_shared<const ObjectValue>(std::in_place_type<ParameterSet>, std::move(ps));
            new_->rev = ProjectAccess::next_revision(p_, id_);
        }
        new_->name = cur->name;
        auto r = ProjectAccess::update(p_, *new_);
        if (!r) return r.error();
        old_ = std::move(*r);
        return {};
    }
    Result<void> undo() override {
        if (!old_) return unknown_object(id_);
        const Entry* cur = ProjectAccess::impl(p_).entry(id_);
        if (!cur) return unknown_object(id_);
        Entry back = *old_;
        back.name = cur->name;
        auto r = ProjectAccess::update(p_, std::move(back));
        if (!r) return r.error();
        return {};
    }

private:
    Project& p_;
    ObjectId id_;
    std::string field_;
    std::optional<nlohmann::json> value_;
    std::optional<Entry> old_, new_;
};

// ---- macro ----------------------------------------------------------------------------------------
class MacroCommand final : public ICommand {
public:
    MacroCommand(std::string label, std::vector<std::unique_ptr<ICommand>> cmds)
        : label_(std::move(label)), cmds_(std::move(cmds)) {}
    std::string label() const override { return label_; }
    Result<void> execute() override {
        for (std::size_t i = 0; i < cmds_.size(); ++i) {
            if (!cmds_[i]) continue;
            auto r = cmds_[i]->execute();
            if (!r) {
                for (std::size_t k = i; k-- > 0;)
                    if (cmds_[k]) (void)cmds_[k]->undo();
                return r;
            }
        }
        return {};
    }
    Result<void> undo() override {
        for (std::size_t k = cmds_.size(); k-- > 0;) {
            if (!cmds_[k]) continue;
            auto r = cmds_[k]->undo();
            if (!r) {   // restore the ones already undone, so state stays consistent
                for (std::size_t j = k + 1; j < cmds_.size(); ++j)
                    if (cmds_[j]) (void)cmds_[j]->execute();
                return r;
            }
        }
        return {};
    }

private:
    std::string label_;
    std::vector<std::unique_ptr<ICommand>> cmds_;
};

}  // namespace

namespace {
// D47: a Dataset or Grid without a CRS of its own takes its inputs' CRS.
void inherit_crs(const Project& p, ObjectValue& v, const std::vector<Dependency>& deps) {
    Crs* c = nullptr;
    if (auto* d = std::get_if<Dataset>(&v)) c = &d->crs;
    else if (auto* g = std::get_if<Grid>(&v)) c = &g->crs;
    if (!c || !c->empty() || deps.empty()) return;
    *c = inputs_crs(p, deps).crs;
}
}  // namespace

std::unique_ptr<gs::core::ICommand> add_object(Project& p, ObjectId id, ObjectValue value, std::string name,
                                               std::vector<Dependency> dependencies) {
    inherit_crs(p, value, dependencies);
    return std::make_unique<AddObject>(p, id, std::move(value), std::move(name), std::move(dependencies));
}
std::unique_ptr<gs::core::ICommand> replace_object(Project& p, ObjectId id, ObjectValue new_value,
                                                   std::optional<std::vector<Dependency>> new_dependencies,
                                                   std::string label) {
    if (new_dependencies) inherit_crs(p, new_value, *new_dependencies);   // a re-run; an edit keeps its value
    return std::make_unique<ReplaceObject>(p, id, std::move(new_value), std::move(new_dependencies), std::move(label));
}
std::unique_ptr<gs::core::ICommand> rename_object(Project& p, ObjectId id, std::string new_name) {
    return std::make_unique<RenameObject>(p, id, std::move(new_name));
}
std::unique_ptr<gs::core::ICommand> accept_dependencies(Project& p, ObjectId id, std::string label) {
    return std::make_unique<AcceptDependencies>(p, id, std::move(label));
}
std::unique_ptr<gs::core::ICommand> remove_object(Project& p, ObjectId id) {
    return std::make_unique<RemoveObject>(p, id);
}
std::unique_ptr<gs::core::ICommand> set_binding_override(Project& p, ObjectId parameter_set, std::string field,
                                                         std::optional<nlohmann::json> value) {
    return std::make_unique<SetBindingOverride>(p, parameter_set, std::move(field), std::move(value));
}
std::unique_ptr<gs::core::ICommand> make_macro_command(std::string label,
                                                       std::vector<std::unique_ptr<gs::core::ICommand>> commands) {
    return std::make_unique<MacroCommand>(std::move(label), std::move(commands));
}

}  // namespace gw
