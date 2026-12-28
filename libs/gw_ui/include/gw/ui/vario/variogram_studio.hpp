#pragma once
// =============================================================================
//  gw/ui/vario/variogram_studio.hpp — Variogram Studio (VarioWin tabs on the session)
// =============================================================================
//  VarioWin's Variogram / Model / grid-view tabs, reworked to run on gw::Project
//  objects (docs/plan.md §2.5 link 1):
//    * Variogram tab   (from VariogramTabWidget): experimental variograms via
//                      the registry engines (vw.directional, gs.polar_grid);
//                      results are ExperimentalVariogram objects.
//    * Model tab       (from ModelTabWidget): the unified VariogramModel,
//                      edited cell by cell and auto-fitted with the registry
//                      fitters (gs.powell default, vw.lm); every change is an
//                      undoable command on a VariogramModel object.
//    * Variogram map   (PixelMapWidget): gs.polar_grid sectors rasterised into
//                      a VariogramMap object.
//  The top bar picks the dataset, variable and weight set; it follows and
//  sets the project's ActiveSelection.
//  Computations (engines, map engines, fitters) run on a worker thread, one at a
//  time per Studio (E-WS9-2, review services M5): the top bar shows a busy bar
//  and Cancel, Compute / Auto-fit are disabled meanwhile, and the result is
//  committed on the UI thread (src/vario/vario_runner.hpp).
// =============================================================================

#include "gw/ui/shell/qt_types.hpp"

#include <QWidget>

#include <memory>
#include <optional>
#include <string>

class QCheckBox;
class QComboBox;
class QProgressBar;
class QPushButton;
class QTabWidget;

namespace gw::ui::vario {
class StudioRunner;
}

namespace gw::ui {

class Session;
class ExperimentalTab;
class ModelTab;
class VariogramMapTab;
class LmcTab;

class VariogramStudio : public QWidget {
    Q_OBJECT

public:
    explicit VariogramStudio(Session* session, QWidget* parent = nullptr);
    ~VariogramStudio() override;

    [[nodiscard]] Session* session() const noexcept { return session_; }
    [[nodiscard]] QTabWidget* tabs() const noexcept { return tabs_; }
    [[nodiscard]] ExperimentalTab* experimentalTab() const noexcept { return experimental_; }
    [[nodiscard]] ModelTab* modelTab() const noexcept { return model_; }
    [[nodiscard]] VariogramMapTab* mapTab() const noexcept { return map_; }
    // Leftovers item 3: cross variograms, LMC fit and sills (src/vario/lmc_tab.hpp).
    [[nodiscard]] LmcTab* lmcTab() const noexcept { return lmc_; }

    // ---- context (top bar) ----
    [[nodiscard]] std::optional<ObjectId> datasetId() const;
    [[nodiscard]] std::shared_ptr<const Dataset> datasetSnapshot() const;
    [[nodiscard]] bool datasetIs3D() const;
    [[nodiscard]] QString variable() const;
    [[nodiscard]] std::optional<std::string> weightSet() const;
    bool setDataset(ObjectId id);
    bool setVariable(const QString& name);
    bool setWeightSet(const QString& name);   // "" = no weights

    // Angle display convention: false = VarioWin (degrees CCW from east),
    // true = GSLIB azimuth (degrees CW from north). Fix round B: stored in the
    // Project (ModellingSettings::azimuth_angles), one value for every window.
    [[nodiscard]] bool useAzimuth() const noexcept { return useAzimuth_; }
    void setUseAzimuth(bool on);
    void syncAngleConvention();   // re-reads the Project setting
    // Azimuth (unified/GSLIB) <-> displayed angle.
    [[nodiscard]] double toDisplayAngle(double azimuth) const;
    [[nodiscard]] double fromDisplayAngle(double shown) const;
    [[nodiscard]] QString angleLabel() const;

    // Shows the object in the matching tab; false if the Studio has no view for it.
    bool showObject(ObjectId id);
    // Re-reads AppSettings (default engine and fitter).
    void reloadSettings();

    // ---- background computations (E-WS9-2) ----
    [[nodiscard]] vario::StudioRunner* runner() const noexcept { return runner_; }
    [[nodiscard]] bool isBusy() const;
    // Requests cancellation of the running computation (the Cancel button).
    void cancelComputation();
    // Processes events until no computation runs; false on timeout. For tests
    // and the blocking compute() / runAutoFit() conveniences of the tabs.
    bool waitForIdle(int timeout_ms = 120000);

signals:
    void contextChanged();          // dataset, variable or weight set changed
    void angleConventionChanged();
    void busyChanged(bool busy);

private:
    void reloadDatasets();
    void reloadVariables();
    void pushActive();
    void onProjectChanged(const QList<gw::ChangeEvent>& batch);

    Session* session_;
    QComboBox* datasetCombo_;
    QComboBox* variableCombo_;
    QComboBox* weightCombo_;
    QCheckBox* azimuthCheck_;
    QTabWidget* tabs_;
    ExperimentalTab* experimental_;
    ModelTab* model_;
    VariogramMapTab* map_;
    LmcTab* lmc_ = nullptr;
    vario::StudioRunner* runner_ = nullptr;
    QProgressBar* busyBar_ = nullptr;
    QPushButton* cancelButton_ = nullptr;
    bool useAzimuth_ = false;
    bool updating_ = false;
};

}  // namespace gw::ui
