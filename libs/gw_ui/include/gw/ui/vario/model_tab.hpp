#pragma once
// Model tab of the Variogram Studio — session-aware rework of VarioWin's
// ModelTabWidget (VarioWinReborn src/gui/ModelTabWidget.*, MIT; kept verbatim
// in libs/imported/vw_gui/src/). The model is the unified gw::VariogramModel
// stored as a project object; every edit and every auto-fit is an undoable
// command. Fitting runs through the ServiceRegistry (gs.powell, vw.lm).

#include "gw/ui/shell/qt_types.hpp"

#include <QWidget>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;
class LineChartWidget;

namespace gw::ui {

class VariogramStudio;

class ModelTab : public QWidget {
    Q_OBJECT

public:
    // Structure table columns.
    enum Column { ColType = 0, ColSill, ColRange, ColPower, ColMinorRange, ColAngle, ColVertRange, ColDip, ColPlunge,
                  ColumnCount };

    explicit ModelTab(VariogramStudio* studio, QWidget* parent = nullptr);

    // The VariogramModel object edited by this tab; nullopt = "<new>" (the
    // first edit or fit creates one).
    [[nodiscard]] std::optional<ObjectId> currentModel() const;
    void setCurrentModel(std::optional<ObjectId> id);
    // The ExperimentalVariogram the model is fitted to and charted against.
    [[nodiscard]] std::optional<ObjectId> fitTarget() const;
    void setFitTarget(std::optional<ObjectId> id);
    [[nodiscard]] QString fitterId() const;
    bool setFitterId(const QString& id);
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QTableWidget* structureTable() const noexcept { return structureTable_; }
    [[nodiscard]] QDoubleSpinBox* nuggetSpin() const noexcept { return nuggetSpin_; }

public slots:
    bool addStructure();
    bool removeSelectedStructure();
    // Fits the current model (or a default one) to the fit target with the
    // selected fitter and commits the result to the model object.
    bool runAutoFit();
    // Writes the model as a GSLIB 3D variogram block (nst/c0 + 2-line structures).
    bool exportToGslibFile(const QString& path);
    void refreshFromProject();

private slots:
    void browseAndExport();

private:
    [[nodiscard]] VariogramModel currentValue() const;
    bool commit(const VariogramModel& model, const QString& label);
    void onCellEdited(int row, int column);
    void onNuggetEdited();
    void populateTable(const VariogramModel& model);
    void addRowWidgets(int row);
    void setRowValues(int row, const Structure& s);
    void refreshChart();
    void refreshDimensionality();
    void reloadCombos();

    VariogramStudio* studio_;
    QComboBox* modelCombo_;
    QComboBox* targetCombo_;
    QComboBox* fitterCombo_;
    QComboBox* weightingCombo_;
    QDoubleSpinBox* nuggetSpin_;
    QDoubleSpinBox* errorNuggetSpin_;
    QTableWidget* structureTable_;
    QDoubleSpinBox* maxLagSpin_;
    QCheckBox* fixNuggetCheck_;
    QCheckBox* fixAnglesCheck_;
    QPushButton* addButton_;
    QPushButton* removeButton_;
    QPushButton* exportButton_;
    QPushButton* autoFitButton_;
    QLabel* statusLabel_;
    QLabel* staleLabel_;
    LineChartWidget* chart_;
    QTableWidget* fitScoreTable_;
    bool updating_ = false;
};

}  // namespace gw::ui
