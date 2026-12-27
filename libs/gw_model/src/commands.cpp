// Generic project commands (contract C2) — stubs: every command fails with
// gw.not_implemented on execute. WS6 replaces this file.
#include "gw/model/project.hpp"

#include <utility>

namespace gw {
namespace {

class StubCommand final : public gs::core::ICommand {
public:
    explicit StubCommand(std::string label) : label_(std::move(label)) {}
    [[nodiscard]] std::string label() const override { return label_; }
    Result<void> execute() override { return not_implemented(label_); }
    Result<void> undo() override { return not_implemented(label_); }

private:
    std::string label_;
};

}  // namespace

std::unique_ptr<gs::core::ICommand> add_object(Project&, ObjectId, ObjectValue, std::string,
                                               std::vector<Dependency>) {
    return std::make_unique<StubCommand>("add_object");
}
std::unique_ptr<gs::core::ICommand> replace_object(Project&, ObjectId, ObjectValue,
                                                   std::optional<std::vector<Dependency>>) {
    return std::make_unique<StubCommand>("replace_object");
}
std::unique_ptr<gs::core::ICommand> rename_object(Project&, ObjectId, std::string) {
    return std::make_unique<StubCommand>("rename_object");
}
std::unique_ptr<gs::core::ICommand> remove_object(Project&, ObjectId) {
    return std::make_unique<StubCommand>("remove_object");
}
std::unique_ptr<gs::core::ICommand> set_binding_override(Project&, ObjectId, std::string,
                                                         std::optional<nlohmann::json>) {
    return std::make_unique<StubCommand>("set_binding_override");
}
std::unique_ptr<gs::core::ICommand> make_macro_command(std::string label,
                                                       std::vector<std::unique_ptr<gs::core::ICommand>>) {
    return std::make_unique<StubCommand>(std::move(label));
}

}  // namespace gw
