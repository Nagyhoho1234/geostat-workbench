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
//  Computation is synchronous on the UI thread (wait cursor), like VarioWin.
// =============================================================================

#include "gw/ui/shell/qt_types.hpp"

#include <QWidget>

#include <memory>
#include <optional>
#include <string>

class QCheckBox;
class QComboBox;
class QTabWidget;

namespace gw::ui {

class Session;
class ExperimentalTab;
class ModelTab;
class VariogramMapTab;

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

signals:
    void contextChanged();          // dataset, variable or weight set changed
    void angleConventionChanged();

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
    bool useAzimuth_ = false;
    bool updating_ = false;
};

}  // namespace gw::ui
