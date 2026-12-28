#pragma once
// =============================================================================
//  vario/lmc_tab.hpp — Variogram Studio "Coregionalization" tab (leftovers item 3)
// =============================================================================
//  * Cross variogram: head and tail columns of the Studio's dataset, engine
//    vw.directional or gslib.gamv (cross semivariogram, gamv ivtype 2), lag and
//    number of lags; adds an ExperimentalVariogram (app::prepare_experimental,
//    recorded like gwb vario).
//  * LMC fit: the variables, the experimental variograms holding their direct
//    and cross curves, the basic structures (taken from a fitted direct model
//    or typed) and whether a nugget is fitted; Goulard–Voltz
//    (app::prepare_lmc_fit, operation native.lmc_fit) adds a
//    CoregionalizationModel that depends on the experimental variograms.
//  * Coefficients: the nugget and structure sill matrices of a coregionalization
//    model, editable; the PSD verdict (CoregionalizationModel::validate) is
//    shown on every edit, and "Save sills" replaces the model (one undo entry)
//    only when it is valid.
//  The computations run on the UI thread (they are small next to kriging).
// =============================================================================

#include "gw/model/project.hpp"

#include <QWidget>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace gw::ui {

class VariogramStudio;

class LmcTab : public QWidget {
    Q_OBJECT
public:
    explicit LmcTab(VariogramStudio* studio, QWidget* parent = nullptr);

    // ---- cross variogram ----
    bool setCrossVariables(const QString& head, const QString& tail);
    bool setCrossEngine(const QString& service);
    void setCrossLags(double lag, int nlags);
    // Adds the cross variogram; its id, or nullopt (lastError()).
    std::optional<ObjectId> computeCross();

    // ---- fit ----
    void setLmcVariables(const QStringList& names);
    void setExperimentals(const std::vector<ObjectId>& ids);
    bool useStructuresFrom(ObjectId variogram_model);
    void setStructures(const std::vector<Structure>& basic);
    [[nodiscard]] std::vector<Structure> structures() const;
    void setFitNugget(bool on);
    std::optional<ObjectId> fit();

    // ---- coefficients ----
    [[nodiscard]] std::optional<ObjectId> currentLmc() const;
    bool setCurrentLmc(ObjectId id);
    // component 0 = nugget, k = structure k; i, j variable indices.
    bool setSill(int component, int i, int j, double value);
    [[nodiscard]] bool editedModelValid(QString* why = nullptr) const;
    bool saveSills();

    [[nodiscard]] QString lastError() const { return error_; }

private:
    void reloadColumns();
    void reloadObjects();
    void loadCoefficients();
    void updateVerdict();
    [[nodiscard]] std::optional<CoregionalizationModel> editedModel(QString* why) const;

    VariogramStudio* studio_;
    QComboBox *head_, *tail_, *engine_, *lmc_, *structure_model_;
    QDoubleSpinBox* lag_;
    QSpinBox* nlags_;
    QListWidget *variables_, *experimentals_;
    QTableWidget *structures_, *coefficients_;
    QCheckBox* nugget_;
    QLabel *verdict_, *status_;
    QPushButton *save_;
    bool loading_ = false;
    QString error_;
};

}  // namespace gw::ui
