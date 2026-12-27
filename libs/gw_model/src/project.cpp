// gw/model/project.hpp — stub implementation (contract C2). WS6 replaces the
// bodies; the Impl layout here is a placeholder, not part of the contract.
#include "gw/model/project.hpp"

#include <utility>

namespace gw {

struct Project::Impl {
    std::string name;
    std::filesystem::path location;
    ActiveSelection active;
    std::int64_t next_seed = 69069;
    bool dirty = false;
};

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
bool Project::is_dirty() const noexcept { return impl_->dirty; }

bool Project::contains(ObjectId) const noexcept { return false; }
std::optional<ObjectInfo> Project::info(ObjectId) const { return std::nullopt; }
const ObjectValue* Project::find(ObjectId) const noexcept { return nullptr; }
std::shared_ptr<const ObjectValue> Project::snapshot(ObjectId) const { return {}; }
std::vector<ObjectId> Project::list(ObjectKind) const { return {}; }
std::vector<ObjectId> Project::list_all() const { return {}; }
std::string Project::name_of(ObjectId) const { return {}; }
Revision Project::revision_of(ObjectId) const noexcept { return 0; }
std::vector<Dependency> Project::dependencies_of(ObjectId) const { return {}; }
std::vector<ObjectId> Project::dependents_of(ObjectId) const { return {}; }
bool Project::is_stale(ObjectId) const noexcept { return false; }

const ActiveSelection& Project::active() const noexcept { return impl_->active; }
void Project::set_active(ActiveSelection a) { impl_->active = std::move(a); }

std::int64_t Project::next_seed() {
    const std::int64_t s = impl_->next_seed;
    impl_->next_seed += 2;   // stays odd
    return s;
}

Result<void> Project::execute(std::unique_ptr<gs::core::ICommand>) { return not_implemented("Project::execute"); }
Result<void> Project::undo() { return not_implemented("Project::undo"); }
Result<void> Project::redo() { return not_implemented("Project::redo"); }
bool Project::can_undo() const noexcept { return false; }
bool Project::can_redo() const noexcept { return false; }
std::string Project::undo_label() const { return {}; }
std::string Project::redo_label() const { return {}; }
void Project::clear_undo_stack() {}

int Project::subscribe(Listener) { return 0; }
void Project::unsubscribe(int) {}

ObjectId Project::begin_run(RunRecord) { return {}; }
Result<void> Project::finish_run(ObjectId, RunRecord::State, std::vector<ObjectId>, std::string) {
    return not_implemented("Project::finish_run");
}

Result<Project> Project::open(const std::filesystem::path&) { return not_implemented("Project::open"); }
Result<void> Project::save() { return not_implemented("Project::save"); }
Result<void> Project::save_as(const std::filesystem::path&) { return not_implemented("Project::save_as"); }

}  // namespace gw
