#pragma once
// =============================================================================
//  krige/krige_dialog.hpp — "Krige…" (link 4, WS12)
// =============================================================================
//  Choose a dataset, variable, variogram model and grid definition (defaults:
//  the active selection), the estimator and its parameters, then Run:
//
//    native.krige3d   NativeKrigeRunner (worker thread, RunRecord with the
//                     estimator's run notes)
//    gs.kriging2d     the same, 2D grids only (Gridding Studio's kriging)
//    gslib.kt3d       the same runner and the SAME request (fix round B,
//                     services H3): the GSLIB estimator service maps every
//                     KrigeParams field to kt3d (search radii and angles,
//                     counts, octants, discretisation, std-dev) or refuses /
//                     notes what kt3d cannot do; the notes are shown in the
//                     status line and stored in the RunRecord with the .par
//
//  The Method list is the registry's estimators. "Variance / std-dev
//  convention" is the Project setting ModellingSettings::
//  variance_includes_error_nugget (Surfer default; UI M3), as is "fold error
//  nugget" (Toolbox binding options / Simulate dialog); the runner writes the
//  convention as the first run note. Search radii 0 come from the model's
//  longest bounded structure (gw/engines/search.hpp, the rule of gwb krige and
//  of the GSLIB binder). "per octant" has a tooltip on the two sector rules
//  (E-V-5, docs/conventions.md §4).
//
//  "Block rule" (findings V-F8) sets KrigeParams::block_rule for block kriging
//  with gs.kriging2d: Gauss-Legendre 3x3 (default) or Surfer-compatible. It is
//  enabled only for gs.kriging2d with an x/y discretisation above 1; the runner
//  records it in the parameters ("block_rule") and as a run note.
//
//  "Drift / local mean" (services M10): for External drift (KED) and Locally
//  varying mean (SK with a non-stationary mean) the values at the grid nodes
//  come from a Grid band or a column of a node Dataset (rows = grid nodes, x
//  fastest), and the values at the data from a column of the dataset or the
//  drift grid sampled at the data. KED can add the linear trend (x, y). The
//  source is recorded as binding "drift": a change makes the result stale and
//  re-run re-reads it. All three estimators take it (gs.kriging2d: KED only).
//
//  Every path produces a gw::Grid project object; runFinished() reports the
//  RunRecord and the grid. The dialog stays open (non-modal use) so several
//  runs can be compared. All controls have object names for tests.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QDialog>

#include <optional>
#include <utility>

class QCheckBox;
class QLineEdit;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;

namespace gw::ui {
class Session;
class ToolboxPage;
}  // namespace gw::ui

namespace gw::ui::krige {

class NativeKrigeRunner;
struct KrigeRequest;

enum class KrigeEngine { Native3D, Gs2D, GslibKt3d };

class KrigeDialog : public QDialog {
    Q_OBJECT
public:
    // toolbox: kept for the callers; the GSLIB estimator no longer needs it (fix round B).
    KrigeDialog(Session* session, ToolboxPage* toolbox, QWidget* parent = nullptr);
    ~KrigeDialog() override;

    // Re-reads the project's datasets, models and grids (keeps choices that still exist).
    void reloadChoices();

    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setModel(ObjectId id);
    bool setGrid(ObjectId id);
    bool setEngine(KrigeEngine engine);   // false when unavailable
    // The estimator's service id (registry); false when unknown or unavailable.
    bool setService(const QString& id);
    [[nodiscard]] QString service() const;
    [[nodiscard]] bool serviceAvailable(const QString& id) const;
    // UniversalDrift selects the linear drift (x, y); the box also offers the quadratic one (review M10).
    void setKrigingType(engines::KrigeParams::Type type);
    void setSimpleMean(double mean);
    // Review M10: KrigeParams::tmin / tmax (nullopt = no limit). trimmingLimits() is
    // nullopt for malformed text or tmin >= tmax (run() refuses, request() is empty).
    void setTrimmingLimits(std::optional<double> tmin, std::optional<double> tmax);
    [[nodiscard]] std::optional<std::pair<double, double>> trimmingLimits() const;
    void setSearch(double radius_major, double radius_minor, double radius_vertical, int min_data, int max_data);
    void setBlockDiscretization(int nx, int ny, int nz);
    // Wave 4 (E-D-2): true = Surfer convention (default), false = noise-free surface.
    // Fix round B: writes the Project setting.
    void setVarianceIncludesErrorNugget(bool surfer);
    [[nodiscard]] bool varianceIncludesErrorNugget() const;
    void setBlockRule(engines::KrigeParams::BlockRule rule);
    [[nodiscard]] engines::KrigeParams::BlockRule blockRule() const;
    // Services M10: KED / LVM sources. setDriftSource takes a Grid or a Dataset;
    // setDriftBand a band of that Grid / a column of that Dataset ("" = default band);
    // setDriftDataColumn a column of the conditioning dataset ("" = sample the drift grid).
    bool setDriftSource(ObjectId id);
    [[nodiscard]] std::optional<ObjectId> driftSource() const;
    bool setDriftBand(const QString& band);
    bool setDriftDataColumn(const QString& column);
    void setDriftLinearTrend(bool on);

    [[nodiscard]] KrigeEngine engine() const;
    [[nodiscard]] bool engineAvailable(KrigeEngine engine) const;
    [[nodiscard]] std::optional<ObjectId> dataset() const;
    [[nodiscard]] QString variable() const;
    [[nodiscard]] std::optional<ObjectId> model() const;
    [[nodiscard]] std::optional<ObjectId> grid() const;
    // The native request built from the controls (nullopt when incomplete).
    [[nodiscard]] std::optional<KrigeRequest> request() const;

    // Starts the run. False (statusText()) when the choices are incomplete or the run cannot start.
    bool run();
    // Wave 4: leave-one-out cross-validation with the chosen native estimator
    // (synchronous); a CrossValidation object and a RunRecord. False (statusText()) on failure.
    bool crossValidate();
    [[nodiscard]] bool isRunning() const;
    // Waits for the current run (native or GSLIB); false on timeout.
    bool waitForFinished(int timeout_ms);
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] NativeKrigeRunner* runner() const noexcept { return runner_; }

signals:
    void runFinished(gw::ObjectId run, bool succeeded);
    void openRequested(gw::ObjectId id);   // "Open result" (the shell opens a view)
    void cokrigingRequested();             // "Cokriging…" (leftovers item 3)
    void indicatorKrigingRequested();      // "Indicator kriging…" (D46)

private:
    void onDatasetChanged();
    void onGridChanged();
    void onDriftSourceChanged();
    void updateState();
    void setStatus(const QString& text);
    void syncSettings();   // controls ← Project settings

    Session* session_;
    ToolboxPage* toolbox_;
    NativeKrigeRunner* runner_ = nullptr;
    std::optional<ObjectId> last_run_, last_output_;
    bool reloading_ = false;
    bool syncing_ = false;

    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* model_box_ = nullptr;
    QComboBox* grid_box_ = nullptr;
    QComboBox* engine_box_ = nullptr;
    QComboBox* type_box_ = nullptr;
    QDoubleSpinBox* mean_spin_ = nullptr;
    QDoubleSpinBox* radius_spin_[3] = {nullptr, nullptr, nullptr};
    QSpinBox* min_spin_ = nullptr;
    QSpinBox* max_spin_ = nullptr;
    QSpinBox* octant_spin_ = nullptr;
    QSpinBox* disc_spin_[3] = {nullptr, nullptr, nullptr};
    QCheckBox* stddev_check_ = nullptr;
    QLineEdit* trim_edit_[2] = {nullptr, nullptr};
    QComboBox* convention_box_ = nullptr;
    QComboBox* block_rule_box_ = nullptr;
    QComboBox* drift_source_box_ = nullptr;
    QComboBox* drift_band_box_ = nullptr;
    QComboBox* drift_column_box_ = nullptr;
    QCheckBox* drift_trend_check_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* open_button_ = nullptr;
    QPushButton* xvalid_button_ = nullptr;
};

}  // namespace gw::ui::krige
