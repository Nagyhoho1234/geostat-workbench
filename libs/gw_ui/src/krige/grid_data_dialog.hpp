#pragma once
// =============================================================================
//  krige/grid_data_dialog.hpp — "Grid data…" (leftovers round, E-G-10 / E-D-3)
// =============================================================================
//  Deterministic gridding without a variogram model: the registry's
//  interpolators (ServiceKind::Interpolator: gs.idw, gs.shepard,
//  gs.min_curvature, gs.rbf, gs.natural_neighbour, gs.nearest_neighbour,
//  gs.moving_average, gs.polynomial, gs.local_polynomial, gs.triangulation).
//  Kriging stays in the Krige dialog (it needs a model, variance options and
//  cross-validation); this dialog is separate because its methods share none
//  of those controls.
//
//  The per-method form is built from IInterpolator::parameters(): numbers as
//  line edits (locale-independent parsing), integers as spin boxes, flags as
//  check boxes, choices as combo boxes, each with the parameter's help as
//  tooltip; object names "param_<key>". Values typed for a method are kept
//  when another method is shown and back.
//
//  Run (synchronous, on the UI thread) goes through app::prepare_interpolation
//  + commit_native: one undo entry, a RunRecord with the resolved options
//  (re-run from the project tree repeats it; gwb grid data is the same code).
//  The dialog stays open so several methods can be compared.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QDialog>
#include <QMap>
#include <QVariant>

#include <nlohmann/json.hpp>

#include <optional>

class QComboBox;
class QFormLayout;
class QLabel;
class QPushButton;
class QWidget;

namespace gw::ui {
class Session;
}

namespace gw::ui::krige {

class GridDataDialog : public QDialog {
    Q_OBJECT
public:
    explicit GridDataDialog(Session* session, QWidget* parent = nullptr);
    ~GridDataDialog() override;

    void reloadChoices();
    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setGrid(ObjectId id);
    // An interpolator service id; false when not registered.
    bool setMethod(const QString& id);
    [[nodiscard]] QString method() const;
    [[nodiscard]] QStringList methods() const;
    // Sets the control of option `key` of the current method; false for an unknown key.
    bool setOption(const QString& key, const QVariant& value);
    // The options of the current method as typed (not yet resolved); an error
    // text in *why when a number field does not parse.
    [[nodiscard]] nlohmann::json options(QString* why = nullptr) const;

    [[nodiscard]] std::optional<ObjectId> dataset() const;
    [[nodiscard]] QString variable() const;
    [[nodiscard]] std::optional<ObjectId> grid() const;

    // Runs the current method; false (statusText()) on failure.
    bool run();
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString statusText() const;

signals:
    void runFinished(gw::ObjectId run, bool succeeded);
    void openRequested(gw::ObjectId id);

private:
    void onDatasetChanged();
    void rebuildForm();
    void saveForm();
    void updateState();

    Session* session_;
    std::optional<ObjectId> last_run_, last_output_;
    bool reloading_ = false;
    QString shown_method_;
    QMap<QString, nlohmann::json> typed_;   // per method: key -> value typed so far
    std::vector<engines::InterpolationParam> params_;
    QMap<QString, QWidget*> fields_;

    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* grid_box_ = nullptr;
    QComboBox* method_box_ = nullptr;
    QWidget* form_host_ = nullptr;
    QFormLayout* form_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* open_button_ = nullptr;
};

}  // namespace gw::ui::krige
