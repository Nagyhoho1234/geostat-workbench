#include "gw/ui/shell/session.hpp"

#if defined(GW_UI_HAVE_APP)
#include "gw/app/services.hpp"
#elif defined(GW_UI_HAVE_ESTIM)
#include "gw/estim/krige3d.hpp"
#endif

#include <QDir>
#include <QFileInfo>

#include <filesystem>

namespace gw::ui {

namespace {
std::filesystem::path toPath(const QString& s) {
    return std::filesystem::path(QDir::toNativeSeparators(s).toStdWString());
}
}  // namespace

QString formatError(const gs::core::Error& error) {
    QString text = qstr(error.message);
    if (!error.detail.empty()) {
        const QString detail = qstr(error.detail);
        if (text.isEmpty()) text = detail;
        else if (!text.contains(detail)) text += QStringLiteral(" (%1)").arg(detail);
    }
    if (text.isEmpty()) text = QStringLiteral("unknown error");
    return text;
}

Session::Session(QObject* parent)
    : QObject(parent), services_(std::make_unique<engines::ServiceRegistry>()) {
    registerMetaTypes();
#if defined(GW_UI_HAVE_APP)
    // contracts-v3: one app-level registration (gw_engines + gw_estim + gw_gslib).
    app::register_all_services(*services_);
#else
    engines::register_engine_services(*services_);
#if defined(GW_UI_HAVE_ESTIM)
    estim::register_estim_services(*services_);
#endif
#endif
    events_ = new ProjectEvents(this);
    // Writes made directly on the project (not through this class) still
    // refresh undo/redo actions. contracts-v3: the project delivers events
    // after updating its undo stack, so the refresh is immediate (E-WS9-7).
    connect(events_, &ProjectEvents::changed, this, [this] {
        emit undoStateChanged();
        emit documentStateChanged();
    });
    installProject(std::make_unique<Project>());
}

Session::~Session() {
    events_->attach(nullptr);
}

void Session::installProject(std::unique_ptr<Project> project) {
    if (project_) emit projectAboutToBeReplaced();
    events_->attach(nullptr);
    project_ = std::move(project);
    events_->attach(project_.get());
    emit projectReplaced();
    emit undoStateChanged();
    emit documentStateChanged();
}

void Session::afterWrite() {
    emit undoStateChanged();
    emit documentStateChanged();
}

bool Session::execute(std::unique_ptr<gs::core::ICommand> command) {
    auto r = project_->execute(std::move(command));
    if (!r) {
        reportError(QStringLiteral("Edit failed"), r.error());
        return false;
    }
    afterWrite();
    return true;
}

bool Session::executeMacro(const QString& label, std::vector<std::unique_ptr<gs::core::ICommand>> commands) {
    return execute(make_macro_command(stdstr(label), std::move(commands)));
}

std::optional<ObjectId> Session::addObject(ObjectValue value, const QString& name,
                                           std::vector<Dependency> dependencies) {
    const ObjectId id = ObjectId::generate();
    if (!execute(add_object(*project_, id, std::move(value), stdstr(name), std::move(dependencies))))
        return std::nullopt;
    return id;
}

bool Session::undo() {
    if (!project_->can_undo()) return false;
    auto r = project_->undo();
    if (!r) {
        reportError(QStringLiteral("Undo failed"), r.error());
        return false;
    }
    afterWrite();
    return true;
}

bool Session::redo() {
    if (!project_->can_redo()) return false;
    auto r = project_->redo();
    if (!r) {
        reportError(QStringLiteral("Redo failed"), r.error());
        return false;
    }
    afterWrite();
    return true;
}

bool Session::canUndo() const noexcept { return project_->can_undo(); }
bool Session::canRedo() const noexcept { return project_->can_redo(); }
QString Session::undoText() const { return qstr(project_->undo_label()); }
QString Session::redoText() const { return qstr(project_->redo_label()); }

Dependency Session::dependencyOn(ObjectId id) const { return Dependency{id, project_->revision_of(id)}; }

void Session::setActive(ActiveSelection selection) {
    if (selection == project_->active()) return;
    project_->set_active(std::move(selection));
    emit documentStateChanged();
}

void Session::newProject() {
    installProject(std::make_unique<Project>());
    reportMessage(QStringLiteral("New project"));
}

bool Session::open(const QString& gwprojDir) {
    auto r = Project::open(toPath(gwprojDir));
    if (!r) {
        reportError(QStringLiteral("Cannot open %1").arg(QDir::toNativeSeparators(gwprojDir)), r.error());
        return false;
    }
    installProject(std::make_unique<Project>(std::move(*r)));
    reportMessage(QStringLiteral("Opened %1").arg(QDir::toNativeSeparators(gwprojDir)));
    return true;
}

bool Session::save() {
    if (project_->location().empty()) {
        lastError_ = QStringLiteral("The project has no location yet; use Save As.");
        emit errorOccurred(lastError_);
        return false;
    }
    auto r = project_->save();
    if (!r) {
        reportError(QStringLiteral("Save failed"), r.error());
        return false;
    }
    emit documentStateChanged();
    reportMessage(QStringLiteral("Saved %1").arg(location()));
    return true;
}

bool Session::saveAs(const QString& gwprojDir) {
    auto r = project_->save_as(toPath(gwprojDir));
    if (!r) {
        reportError(QStringLiteral("Save failed"), r.error());
        return false;
    }
    emit documentStateChanged();
    reportMessage(QStringLiteral("Saved %1").arg(location()));
    return true;
}

QString Session::location() const {
    const auto& p = project_->location();
    return p.empty() ? QString() : QDir::toNativeSeparators(QString::fromStdWString(p.wstring()));
}

bool Session::isDirty() const noexcept { return project_->is_dirty(); }

QString Session::displayName() const {
    const QString loc = location();
    if (!loc.isEmpty()) return QFileInfo(loc).completeBaseName();
    const QString n = qstr(project_->name());
    return n.isEmpty() ? QStringLiteral("Untitled") : n;
}

void Session::reportError(const QString& context, const gs::core::Error& error) {
    lastError_ = context.isEmpty() ? formatError(error) : QStringLiteral("%1: %2").arg(context, formatError(error));
    emit errorOccurred(lastError_);
}

void Session::reportMessage(const QString& text) { emit message(text); }

}  // namespace gw::ui
