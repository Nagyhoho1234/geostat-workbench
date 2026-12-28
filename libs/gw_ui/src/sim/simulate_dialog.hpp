#pragma once
// =============================================================================
//  sim/simulate_dialog.hpp — "Simulate…" (I3)
// =============================================================================
//  Choose a dataset, variable, grid definition, a variogram model (SGSIM) or
//  an indicator model set (SISIM), an optional normal-score table (SGSIM) and
//  declustering weights; the method and its parameters; then Run:
//
//    native.sgsim / native.sisim   NativeSimRunner (worker thread; RunRecord
//                                  with the seed and the simulator's run notes)
//    GSLIB sgsim / sisim           through the GSLIB Toolbox: the choices
//                                  become the active selection (the form binds
//                                  them, links 1 and 3), nsim / search counts /
//                                  kriging type are written into the form and
//                                  the Toolbox panel runs the program
//
//  Every path produces a gw::GridStack; runFinished() reports the RunRecord.
//  Seed 0 = the project's next seed. Search radii 0 = the practical ranges of
//  the model's longest structure along its axes (as KrigeDialog, WS8-7).
//  Non-modal; all controls have object names for tests.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/model/project.hpp"
#include "sim/sim_runner.hpp"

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

namespace gw::ui::sim {

enum class SimEngine { NativeSgsim, NativeSisim, GslibSgsim, GslibSisim };

class SimulateDialog : public QDialog {
    Q_OBJECT
public:
    // toolbox may be null (the GSLIB choices are then disabled).
    SimulateDialog(Session* session, ToolboxPage* toolbox, QWidget* parent = nullptr);
    ~SimulateDialog() override;

    void reloadChoices();

    bool setDataset(ObjectId id);
    bool setVariable(const QString& column);
    bool setModel(ObjectId id);
    bool setIndicatorModels(ObjectId id);
    bool setTransform(std::optional<ObjectId> id);   // nullopt = none
    bool setGrid(ObjectId id);
    bool setWeightSet(const QString& name);           // "" = none
    bool setEngine(SimEngine engine);
    void setKrigingType(engines::KrigeParams::Type type);
    void setRealizations(int n);
    void setSeed(qint64 seed);                         // 0 = project seed
    void setSearch(double radius_major, double radius_minor, double radius_vertical, int min_data, int max_data);
    void setMaxPreviousNodes(int n);
    void setCategorical(bool on);
    // Selects the object in the matching input box (dataset, model, indicator
    // set, transform table or grid definition); false for other kinds.
    bool preselect(ObjectId id);

    [[nodiscard]] SimEngine engine() const;
    [[nodiscard]] bool engineAvailable(SimEngine engine) const;
    [[nodiscard]] std::optional<ObjectId> dataset() const;
    [[nodiscard]] QString variable() const;
    [[nodiscard]] std::optional<ObjectId> model() const;
    [[nodiscard]] std::optional<ObjectId> indicatorModels() const;
    [[nodiscard]] std::optional<ObjectId> transform() const;
    [[nodiscard]] std::optional<ObjectId> grid() const;
    [[nodiscard]] std::optional<SimRequest> request() const;

    bool run();
    [[nodiscard]] bool isRunning() const;
    bool waitForFinished(int timeout_ms);
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] NativeSimRunner* runner() const noexcept { return runner_; }

signals:
    void runFinished(gw::ObjectId run, bool succeeded);
    void openRequested(gw::ObjectId id);

private:
    void onDatasetChanged();
    void updateState();
    void setStatus(const QString& text);
    bool runGslib();
    [[nodiscard]] QString gslibProgram() const;

    Session* session_;
    ToolboxPage* toolbox_;
    NativeSimRunner* runner_ = nullptr;
    std::optional<ObjectId> last_run_, last_output_;
    bool gslib_running_ = false;
    bool reloading_ = false;

    QComboBox* dataset_box_ = nullptr;
    QComboBox* variable_box_ = nullptr;
    QComboBox* weight_box_ = nullptr;
    QComboBox* model_box_ = nullptr;
    QComboBox* indicator_box_ = nullptr;
    QComboBox* transform_box_ = nullptr;
    QComboBox* grid_box_ = nullptr;
    QComboBox* engine_box_ = nullptr;
    QComboBox* type_box_ = nullptr;
    QDoubleSpinBox* mean_spin_ = nullptr;
    QSpinBox* real_spin_ = nullptr;
    QSpinBox* seed_spin_ = nullptr;
    QDoubleSpinBox* radius_spin_[3] = {nullptr, nullptr, nullptr};
    QSpinBox* min_spin_ = nullptr;
    QSpinBox* max_spin_ = nullptr;
    QSpinBox* prev_spin_ = nullptr;
    QSpinBox* octant_spin_ = nullptr;
    QSpinBox* mgrid_spin_ = nullptr;
    QCheckBox* assign_check_ = nullptr;
    QCheckBox* back_check_ = nullptr;
    QCheckBox* categorical_check_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* open_button_ = nullptr;
};

// "Postsim…": statistics of a realization stack (E-type, probability above a
// cutoff, quantile, interval) through NativeSimRunner::startPostsim.
class PostsimDialog : public QDialog {
    Q_OBJECT
public:
    explicit PostsimDialog(Session* session, QWidget* parent = nullptr);
    ~PostsimDialog() override;

    void reloadChoices();
    bool setStack(ObjectId id);
    void setOutput(PostsimOutput output, double param = 0.0);
    [[nodiscard]] std::optional<ObjectId> stack() const;

    bool run();
    [[nodiscard]] bool isRunning() const;
    bool waitForFinished(int timeout_ms);
    [[nodiscard]] std::optional<ObjectId> lastRun() const noexcept { return last_run_; }
    [[nodiscard]] std::optional<ObjectId> lastOutput() const noexcept { return last_output_; }
    [[nodiscard]] QString statusText() const;

signals:
    void runFinished(gw::ObjectId run, bool succeeded);
    void openRequested(gw::ObjectId id);

private:
    void updateState();

    Session* session_;
    NativeSimRunner* runner_ = nullptr;
    std::optional<ObjectId> last_run_, last_output_;
    QComboBox* stack_box_ = nullptr;
    QComboBox* output_box_ = nullptr;
    QDoubleSpinBox* param_spin_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* open_button_ = nullptr;
};

}  // namespace gw::ui::sim
