#include "gw/ui/shell/project_events.hpp"

namespace gw::ui {

ProjectEvents::ProjectEvents(QObject* parent) : QObject(parent) { registerMetaTypes(); }

ProjectEvents::~ProjectEvents() { attach(nullptr); }

void ProjectEvents::attach(Project* project) {
    if (project_ && token_ >= 0) project_->unsubscribe(token_);
    project_ = project;
    token_ = -1;
    if (project_)
        token_ = project_->subscribe([this](std::span<const ChangeEvent> events) { deliver(events); });
}

void ProjectEvents::deliver(std::span<const ChangeEvent> events) {
    ++batches_;
    QList<ChangeEvent> batch(events.begin(), events.end());
    emit changed(batch);
    for (const ChangeEvent& e : events) {
        switch (e.change) {
            case ChangeKind::Added: emit objectAdded(e.id, e.kind); break;
            case ChangeKind::Modified: emit objectModified(e.id, e.kind); break;
            case ChangeKind::Removed: emit objectRemoved(e.id, e.kind); break;
            case ChangeKind::StalenessChanged:
                emit stalenessChanged(e.id, project_ ? project_->is_stale(e.id) : false);
                break;
            case ChangeKind::RunStateChanged: emit runStateChanged(e.id); break;
            case ChangeKind::ActiveChanged: emit activeChanged(); break;
            case ChangeKind::SettingsChanged: emit settingsChanged(); break;
        }
    }
}

}  // namespace gw::ui
