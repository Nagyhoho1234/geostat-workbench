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
//    GSLIB kt3d       through the GSLIB Toolbox: the choices become the active
//                     selection (so the kt3d form binds them, link 1), the
//                     kriging type / search counts / block discretisation are
//                     written into the form, and the Toolbox panel runs kt3d
//
//  Wave 4: "Variance / std-dev convention" sets
//  KrigeParams::variance_includes_error_nugget (Surfer default, noise-free
//  optional; disabled for kt3d, which is always noise-free); the runner writes
//  the convention as the first run note.
//
//  "Block rule" (findings V-F8) sets KrigeParams::block_rule for block kriging
//  with gs.kriging2d: Gauss-Legendre 3x3 (default) or Surfer-compatible. It is
//  enabled only for gs.kriging2d with an x/y discretisation above 1; the runner
//  records it in the parameters ("block_rule") and as a run note.
//
//  Every path produces a gw::Grid project object; runFinished() reports the
//  RunRecord and the grid. The dialog stays open (non-modal use) so several
//  runs can be compared. All controls have object names for tests.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"

#include <QDialog>

#include <optional>

class QCheckBox;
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
    // toolbox may be null (the GSLIB choice is then disabled).
    KrigeDialog(Session* session, ToolboxPage* toolbox, QWidget* parent = nullptr);
    ~KrigeDialog() override;

    // Re-reads the project's datasets, models and grids (keeps choices that still exist).
    void reloadChoices();

    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setModel(ObjectId id);
    bool setGrid(ObjectId id);
    bool setEngine(KrigeEngine engine);   // false when unavailable
    void setKrigingType(engines::KrigeParams::Type type);
    void setSimpleMean(double mean);
    void setSearch(double radius_major, double radius_minor, double radius_vertical, int min_data, int max_data);
    void setBlockDiscretization(int nx, int ny, int nz);
    // Wave 4 (E-D-2): true = Surfer convention (default), false = noise-free surface.
    void setVarianceIncludesErrorNugget(bool surfer);
    [[nodiscard]] bool varianceIncludesErrorNugget() const;
    void setBlockRule(engines::KrigeParams::BlockRule rule);
    [[nodiscard]] engines::KrigeParams::BlockRule blockRule() const;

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

private:
    void onDatasetChanged();
    void onGridChanged();
    void updateState();
    void setStatus(const QString& text);
    bool runGslib();

    Session* session_;
    ToolboxPage* toolbox_;
    NativeKrigeRunner* runner_ = nullptr;
    std::optional<ObjectId> last_run_, last_output_;
    bool gslib_running_ = false;
    bool reloading_ = false;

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
    QComboBox* convention_box_ = nullptr;
    QComboBox* block_rule_box_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* open_button_ = nullptr;
    QPushButton* xvalid_button_ = nullptr;
};

}  // namespace gw::ui::krige
