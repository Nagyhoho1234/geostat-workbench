#pragma once
// =============================================================================
//  toolbox/bound_form_widget.hpp — WinGslib's ParameterFormWidget bound to the
//  session (docs/plan.md §2.4 "Form behaviour")
// =============================================================================
//  * Bound fields carry a marker in their label and a tooltip naming the
//    source ("Model 'Cu sph+exp' rev 7, converted: exp range ×3"):
//      🔗 linked      the value follows the session object;
//      📌 overridden  the user typed a different value; it is kept;
//      🔒 pinned      the user froze the value (it equals the source now but
//                     no longer follows it).
//    Overridden and pinned fields are both entries of ParameterSet::overrides;
//    the state is derived by comparing the kept value with the fresh binding.
//  * Typing in a bound field overrides it. "Relink" (label context menu or
//    relink()) removes the override and takes the source value again.
//  * On a project ChangeEvent for a binding source, or a change of the active
//    selection, the form re-binds; only linked fields change. Repeat groups
//    (structures) are rebuilt from the model, so the count follows it.
//  * Refusals (conventions.md §3.5) are shown above the form and block Run
//    (canRun()) until the user overrides the blocked fields or picks another
//    source.
//  * With a ParameterSet attached, overrides are persisted through
//    set_binding_override (undoable); undo/redo of those edits updates the form.
// =============================================================================

#include "toolbox/toolbox_services.hpp"

#include "gw/model/project.hpp"

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QWidget>

#include <map>
#include <optional>
#include <span>

class ParameterFormWidget;
class QLabel;
class QPushButton;

namespace gw::ui {

enum class FieldState { Unbound, Linked, Overridden, Pinned };

class BoundFormWidget : public QWidget {
    Q_OBJECT
public:
    // project and binder must outlive the widget.
    BoundFormWidget(const ProgramSchema& schema, Project& project, IBinder& binder,
                    QWidget* parent = nullptr);
    ~BoundFormWidget() override;

    [[nodiscard]] const ProgramSchema& schema() const noexcept { return schema_; }
    [[nodiscard]] ParameterFormWidget* form() const noexcept { return form_; }
    [[nodiscard]] Project& project() const noexcept { return project_; }

    // Attaches a ParameterSet: its values and overrides are loaded into the
    // form, and later overrides/relinks are written to it. nullopt detaches.
    void setParameterSet(std::optional<ObjectId> parameter_set);
    [[nodiscard]] std::optional<ObjectId> parameterSet() const noexcept { return parameter_set_; }

    // Current form content.
    [[nodiscard]] QVariantMap values() const;
    // Overrides: field -> kept value.
    [[nodiscard]] const std::map<QString, QVariant>& overrides() const noexcept { return overrides_; }
    [[nodiscard]] nlohmann::json overridesJson() const;

    [[nodiscard]] FieldState fieldState(const QString& field) const;
    [[nodiscard]] QString fieldToolTip(const QString& field) const;   // "" when unbound
    [[nodiscard]] QStringList boundFields() const;                    // fields with a binding
    [[nodiscard]] QStringList overriddenFields() const;               // override keys (sorted)

    // Bind result shown in the form (fresh, ignoring overrides) and the one a
    // run uses (overrides kept and flagged), as of the last rebind().
    [[nodiscard]] const BoundParameters& freshBinding() const noexcept { return fresh_; }
    [[nodiscard]] const BoundParameters& effectiveBinding() const noexcept { return effective_; }
    // effectiveBinding() with values = current form content.
    [[nodiscard]] BoundParameters boundParametersForRun() const;

    [[nodiscard]] QStringList warnings() const;
    [[nodiscard]] QStringList blockingRefusals() const;   // refusals not resolved by overrides
    [[nodiscard]] QString bindError() const { return bind_error_; }
    [[nodiscard]] bool canRun() const;

    // Label text as displayed for a top-level field / group (with marker).
    [[nodiscard]] QString displayedLabel(const QString& field) const;

    // E-G-10: values read from a .par file. A bound field becomes an override
    // (📌, or 🔒 when it equals the source), except the fields in keepLinked
    // (project inputs: data file and columns, ...), which stay linked while
    // they are bound. Unbound fields, and the fields in plain (output file
    // names, which the binder reduces to bare names), simply take the value. The count field
    // of an overridden list/group is overridden with it. With a ParameterSet
    // attached, values and overrides are written in one undoable edit.
    struct ImportSummary {
        QStringList overridden, set, keptLinked;
    };
    ImportSummary importValues(const QVariantMap& values, const QSet<QString>& keepLinked,
                               const QSet<QString>& plain = {});

public slots:
    void rebind();
    void relink(const QString& field);
    void relinkAll();
    void pin(const QString& field);   // freeze the current value of a bound field

signals:
    void bindingStateChanged();
    void runnableChanged(bool canRun);

private:
    void onFormEdited();
    void onProjectEvents(std::span<const ChangeEvent> events);
    void loadFromParameterSet();
    void setOverride(const QString& field, std::optional<QVariant> value);
    void applyMarkers();
    void updateMessages();
    void showLabelMenu(const QString& field, const QPoint& globalPos);
    struct Target;
    [[nodiscard]] Target targetFor(const QString& field) const;

    ProgramSchema schema_;
    Project& project_;
    IBinder& binder_;
    ParameterFormWidget* form_ = nullptr;
    QLabel* messages_ = nullptr;
    QPushButton* relink_all_ = nullptr;

    std::optional<ObjectId> parameter_set_;
    std::map<QString, QVariant> overrides_;
    std::map<QString, QVariant> linked_values_;   // linked fields as read back from the form
    BoundParameters fresh_, effective_;
    QString bind_error_;
    std::map<QString, QString> original_labels_;   // field -> label text without marker
    bool applying_ = false;          // setValues() running
    bool self_edit_ = false;         // our own execute() running
    bool last_can_run_ = false;
    int subscription_ = -1;
};

}  // namespace gw::ui
