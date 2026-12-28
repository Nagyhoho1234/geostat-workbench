#pragma once
// =============================================================================
//  gw/ui/shell/project_events.hpp — Qt adapter for gw::Project notifications
// =============================================================================
//  gw::Project delivers one span of ChangeEvents per executed / undone / redone
//  command (docs/plan.md §2.3). ProjectEvents subscribes to a Project and turns
//  every batch into
//    * one changed(batch) signal (views that rebuild wholesale use this), then
//    * one fine-grained signal per event (objectAdded, objectModified, …).
//  All signals are emitted synchronously from inside the Project's delivery,
//  so the project is fully consistent when a slot runs. Slots must NOT call
//  Project::execute/undo/redo (the Project rejects re-entrant writes with
//  "gw.project.reentrant"); defer such work with a queued call.
// =============================================================================

#include "gw/ui/shell/qt_types.hpp"

#include <QList>
#include <QObject>

#include <span>

namespace gw::ui {

class ProjectEvents : public QObject {
    Q_OBJECT

public:
    explicit ProjectEvents(QObject* parent = nullptr);
    ~ProjectEvents() override;

    // Subscribes to `project` (nullptr detaches). The project must outlive the
    // attachment; call attach(nullptr) before destroying it.
    void attach(Project* project);
    [[nodiscard]] Project* project() const noexcept { return project_; }

    // Number of batches delivered since construction (diagnostics, tests).
    [[nodiscard]] int batchCount() const noexcept { return batches_; }

signals:
    void changed(const QList<gw::ChangeEvent>& batch);
    void objectAdded(gw::ObjectId id, gw::ObjectKind kind);
    void objectModified(gw::ObjectId id, gw::ObjectKind kind);
    void objectRemoved(gw::ObjectId id, gw::ObjectKind kind);
    void stalenessChanged(gw::ObjectId id, bool stale);
    void runStateChanged(gw::ObjectId id);
    void activeChanged();
    // Fix round B: Project::settings() changed (sill policy, std-dev convention, …).
    void settingsChanged();

private:
    void deliver(std::span<const ChangeEvent> events);

    Project* project_ = nullptr;
    int token_ = -1;
    int batches_ = 0;
};

}  // namespace gw::ui
