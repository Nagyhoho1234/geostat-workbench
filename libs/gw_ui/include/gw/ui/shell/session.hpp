#pragma once
// =============================================================================
//  gw/ui/shell/session.hpp — the GUI's single session (one project, many views)
// =============================================================================
//  Owns the gw::Project, the ProjectEvents adapter and the ServiceRegistry with
//  every engine service registered (gw_engines, and gw_estim when built). Views never keep private copies of
//  session state: they read the project and write through commands
//  (execute()), which land on the project's undo stack.
//
//  Replacing the project (newProject / open) emits projectReplaced(); views
//  reload completely. Undo/redo state changes are reported by
//  undoStateChanged() after every write made through this class (and, from the
//  project listener, after any write made directly on the project).
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"
#include "gw/ui/shell/project_events.hpp"

#include <QObject>
#include <QString>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gw::ui {

class Session : public QObject {
    Q_OBJECT

public:
    explicit Session(QObject* parent = nullptr);
    ~Session() override;

    [[nodiscard]] Project& project() noexcept { return *project_; }
    [[nodiscard]] const Project& project() const noexcept { return *project_; }
    [[nodiscard]] ProjectEvents* events() const noexcept { return events_; }
    [[nodiscard]] const engines::ServiceRegistry& services() const noexcept { return *services_; }

    // ---- writes (undoable) ----
    // Executes a command on the project's undo stack. On failure returns false,
    // sets lastError() and emits errorOccurred().
    bool execute(std::unique_ptr<gs::core::ICommand> command);
    // Convenience: wraps the commands in one macro (one undo entry that never
    // merges with neighbouring edits).
    bool executeMacro(const QString& label, std::vector<std::unique_ptr<gs::core::ICommand>> commands);
    // Adds an object; returns its id (nullopt on failure).
    std::optional<ObjectId> addObject(ObjectValue value, const QString& name,
                                      std::vector<Dependency> dependencies = {});

    [[nodiscard]] bool canUndo() const noexcept;
    [[nodiscard]] bool canRedo() const noexcept;
    [[nodiscard]] QString undoText() const;
    [[nodiscard]] QString redoText() const;

    // Current-revision dependency on an object of the project.
    [[nodiscard]] Dependency dependencyOn(ObjectId id) const;

    // ---- non-undoable session state ----
    void setActive(ActiveSelection selection);

    // ---- lifecycle ----
    void newProject();
    bool open(const QString& gwprojDir);
    bool save();
    bool saveAs(const QString& gwprojDir);
    [[nodiscard]] QString location() const;
    [[nodiscard]] bool isDirty() const noexcept;
    [[nodiscard]] QString displayName() const;

    [[nodiscard]] QString lastError() const { return lastError_; }
    // Records an error (also used by views for service failures).
    void reportError(const QString& context, const gs::core::Error& error);
    void reportMessage(const QString& text);

public slots:
    bool undo();
    bool redo();

signals:
    // I2: emitted while the old project still exists, just before it is
    // destroyed and replaced; views holding a Project& drop it here.
    void projectAboutToBeReplaced();
    void projectReplaced();     // new or opened project; every view reloads
    void undoStateChanged();
    void documentStateChanged();  // location or dirty flag may have changed
    void message(const QString& text);
    void errorOccurred(const QString& text);

private:
    void installProject(std::unique_ptr<Project> project);
    void afterWrite();

    std::unique_ptr<Project> project_;
    std::unique_ptr<engines::ServiceRegistry> services_;
    ProjectEvents* events_ = nullptr;
    QString lastError_;
};

// Formats an error for display: "message (detail)".
[[nodiscard]] QString formatError(const gs::core::Error& error);

}  // namespace gw::ui
