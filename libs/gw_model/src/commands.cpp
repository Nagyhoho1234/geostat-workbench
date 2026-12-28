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
    ReplaceObject(Project& p, ObjectId id, ObjectValue v, std::optional<std::vector<Dependency>> deps)
        : p_(p), id_(id), value_(std::make_shared<const ObjectValue>(std::move(v))), deps_(std::move(deps)) {}

    std::string label() const override {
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
        return n && n->id_ == id_ && &n->p_ == &p_ && old_ && n->new_;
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
        return {};
    }
    Result<void> undo() override {
        if (!removed_) return unknown_object(id_);
        return ProjectAccess::insert(p_, *removed_, pos_);
    }

private:
    Project& p_;
    ObjectId id_;
    std::optional<Entry> removed_;
    std::size_t pos_ = 0;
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

std::unique_ptr<gs::core::ICommand> add_object(Project& p, ObjectId id, ObjectValue value, std::string name,
                                               std::vector<Dependency> dependencies) {
    return std::make_unique<AddObject>(p, id, std::move(value), std::move(name), std::move(dependencies));
}
std::unique_ptr<gs::core::ICommand> replace_object(Project& p, ObjectId id, ObjectValue new_value,
                                                   std::optional<std::vector<Dependency>> new_dependencies) {
    return std::make_unique<ReplaceObject>(p, id, std::move(new_value), std::move(new_dependencies));
}
std::unique_ptr<gs::core::ICommand> rename_object(Project& p, ObjectId id, std::string new_name) {
    return std::make_unique<RenameObject>(p, id, std::move(new_name));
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
