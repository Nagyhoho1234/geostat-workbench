#pragma once
// =============================================================================
//  toolbox/toolbox_panel.hpp — one GSLIB Toolbox program on the session:
//  bound form, Run / Cancel, run console, results of the last run
// =============================================================================
//  Run:
//    1. blocked while the form has an unresolved refusal (BoundFormWidget::canRun);
//    2. the form content and overrides are written to the program's
//       ParameterSet (created on the first run: "<title> parameters"), one
//       undoable edit;
//    3. IRunner::start(project, schema, bound parameters, parameter set);
//       output streams into the console;
//    4. on finished(), the RunRecord's outputs — project objects created by
//       the orchestrator's importers — are listed under "Results"; double-click
//       (or openResult) opens a chart view of the object. resultsReady()
//       carries their ids, so the shell can select them in the project tree.
//
//  Binding options (E41, WS8-4), above the form when the binder is the GSLIB
//  binder and the program has a variogram or seed binding:
//    Sill policy          Require (default) / Rescale / As is — normal-score
//                         programs (variogram.normalize_sill) only
//    Fold error nugget    fold VariogramModel::nugget_error into c0
//    Seed                 project seed sequence (default) / fixed value
//  Fix round B: the three options are Project settings (Project::settings(),
//  saved with the project, reset for a new project); a change here applies to
//  every form, the Simulate dialog and gwb, and the form is re-bound.
//  Non-default options are written to the run notes ("binding option: …"),
//  so a re-run repeats them.
//
//  Input GridStack (E-G-10, programs with a realizations binding: postsim,
//  postsim2, gam, gtsim, pixelplt, addcoord): a combo of the project's
//  GridStacks, newest first. Until the user picks one the newest is used (and
//  followed when a newer stack appears); a pick is kept while the stack exists.
//
//  Grid inputs (M5, programs with bindings.grid_inputs: kt3d drift, sgsim /
//  cokb3d secondary and local mean, postik ccdf, sisim_lm prior): one row per
//  slot with an object combo ("(file named in the form)", then the project's
//  Grids, GridStacks and Datasets) and an item combo (band / realization /
//  column). No default: until an object is picked the form's file name is
//  used. The binder checks the geometry and refuses a mismatch
//  (docs/schema-grammar.md section 5.3).
//
//  Load .par... (E-G-10, E-D-3): reads a GSLIB parameter file of this program
//  (gw::gslib::read_par_file) into the form. Bound fields become overrides,
//  except the project-input fields (data file and its columns, realizations
//  file and dimensions, input transform table), which stay linked while the
//  project binds them: the .par's columns describe the .par's own data file.
//  Typing in such a field afterwards overrides it as usual. A file of another
//  program, too few lines or a non-numeric value is refused with the reason.
// =============================================================================

#include "toolbox/bound_form_widget.hpp"
#include "toolbox/run_console_widget.hpp"

#include <QVector>
#include <QWidget>

#include "gw/gslib/binder.hpp"

#include <map>
#include <optional>
#include <string>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace gw::ui {

class ToolboxPanel : public QWidget {
    Q_OBJECT
public:
    // project, binder and runner must outlive the panel.
    ~ToolboxPanel() override;
    ToolboxPanel(const ProgramSchema& schema, Project& project, IBinder& binder, IRunner& runner,
                 QWidget* parent = nullptr);

    [[nodiscard]] BoundFormWidget* boundForm() const noexcept { return form_; }
    [[nodiscard]] RunConsoleWidget* console() const noexcept { return console_; }
    [[nodiscard]] QPushButton* runButton() const noexcept { return run_; }
    [[nodiscard]] QListWidget* resultsList() const noexcept { return results_; }
    // Binding options (nullptr / hidden when they do not apply to the program).
    [[nodiscard]] QGroupBox* bindingOptionsBox() const noexcept { return options_box_; }
    [[nodiscard]] QComboBox* sillPolicyBox() const noexcept { return sill_box_; }
    [[nodiscard]] QCheckBox* foldNuggetCheck() const noexcept { return fold_check_; }
    [[nodiscard]] QComboBox* seedModeBox() const noexcept { return seed_mode_; }
    [[nodiscard]] QSpinBox* seedSpin() const noexcept { return seed_spin_; }
    [[nodiscard]] QComboBox* stackBox() const noexcept { return stack_box_; }
    // M5: the object / item combos of a grid_inputs slot (nullptr: no such slot).
    [[nodiscard]] QComboBox* gridInputBox(const std::string& slot) const;
    [[nodiscard]] QComboBox* gridInputItemBox(const std::string& slot) const;
    [[nodiscard]] QPushButton* loadParButton() const noexcept { return load_par_; }

    void setParameterSet(std::optional<ObjectId> id) { form_->setParameterSet(id); }
    [[nodiscard]] std::optional<ObjectId> parameterSet() const { return form_->parameterSet(); }
    [[nodiscard]] std::optional<ObjectId> currentRun() const noexcept { return run_id_; }
    [[nodiscard]] QVector<ObjectId> lastResults() const { return last_results_; }
    [[nodiscard]] QString lastError() const { return last_error_; }

public slots:
    // Starts a run; false (lastError()) when blocked or the runner refuses.
    bool run();
    void cancel();
    // Opens a chart view of a result (emits openRequested; without a
    // receiver, shows the view as a separate window).
    void openResult(gw::ObjectId id);
    // Reads a .par file into the form (see the header comment); false with
    // lastError() when the file is refused. The summary goes to the console.
    bool loadParFile(const QString& path);
    // The GridStack the realizations input binds (nullopt: none in the project).
    [[nodiscard]] std::optional<ObjectId> inputStack() const;
    // Picks the input GridStack (nullopt: back to "newest").
    void setInputStack(std::optional<ObjectId> stack);
    // M5: binds a grid_inputs slot (nullopt: back to the form's file name).
    void setGridInput(const std::string& slot, std::optional<gslib::GridInputSource> src);

signals:
    void runStarted(gw::ObjectId run);
    void resultsReady(const QVector<gw::ObjectId>& outputs);
    void openRequested(gw::ObjectId id);

private:
    void onFinished(ObjectId run, RunRecord::State state);
    void buildBindingOptions(IBinder& binder);
    void applyBindingOptions();
    void syncBindingOptions();   // controls ← Project settings
    void buildStackPicker();
    void refreshStacks();
    void buildGridInputPickers();
    void refreshGridInputs();
    void refreshGridInputItems(const std::string& slot);
    void applyGridInput(const std::string& slot);
    void chooseParFile();
    void updateRunButton();
    Result<ObjectId> syncParameterSet();

    ProgramSchema schema_;
    Project& project_;
    IRunner& runner_;
    BoundFormWidget* form_ = nullptr;
    RunConsoleWidget* console_ = nullptr;
    QPushButton* run_ = nullptr;
    QListWidget* results_ = nullptr;
    QLabel* results_label_ = nullptr;
    class GslibBinder* gslib_binder_ = nullptr;
    QGroupBox* options_box_ = nullptr;
    QComboBox* sill_box_ = nullptr;
    QCheckBox* fold_check_ = nullptr;
    QComboBox* seed_mode_ = nullptr;
    QSpinBox* seed_spin_ = nullptr;
    QComboBox* stack_box_ = nullptr;
    QPushButton* load_par_ = nullptr;
    std::optional<ObjectId> picked_stack_;   // explicit pick; nullopt = newest
    bool stack_explicit_ = false;            // M5 realizations "explicit" (trans): nullopt = no GridStack
    bool refreshing_stacks_ = false;
    struct GridInputRow {
        QComboBox* object = nullptr;
        QComboBox* item = nullptr;
    };
    std::map<std::string, GridInputRow> grid_input_rows_;   // M5: slot -> picker
    bool refreshing_grid_inputs_ = false;
    bool syncing_options_ = false;
    int settings_token_ = -1;
    std::optional<ObjectId> run_id_;
    QVector<ObjectId> last_results_;
    QString last_error_;
};

}  // namespace gw::ui
