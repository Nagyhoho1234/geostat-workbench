#pragma once
// Variogram tab of the Variogram Studio — session-aware rework of VarioWin's
// VariogramTabWidget (VarioWinReborn src/gui/VariogramTabWidget.*, MIT; kept
// verbatim in libs/imported/vw_gui/src/). Widget object names follow VarioWin.

#include "gw/ui/shell/qt_types.hpp"

#include <QWidget>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableView;
class LineChartWidget;

namespace gw::ui {

class VariogramStudio;

class ExperimentalTab : public QWidget {
    Q_OBJECT

public:
    explicit ExperimentalTab(VariogramStudio* studio, QWidget* parent = nullptr);

    // The ExperimentalVariogram object shown and overwritten by Compute;
    // nullopt = "<new>" (Compute adds an object).
    [[nodiscard]] std::optional<ObjectId> currentObject() const;
    void setCurrentObject(std::optional<ObjectId> id);
    [[nodiscard]] QString engineId() const;
    bool setEngineId(const QString& id);
    [[nodiscard]] QString statusText() const;

public slots:
    // E-WS9-2: starts the computation on the Studio's worker (the Compute
    // button); false when the inputs do not resolve or a computation runs. The
    // result is committed on the UI thread when the worker finishes.
    bool startCompute();
    // Blocking convenience (tests, scripts): startCompute() and wait for the
    // commit while processing events; true when the result was committed.
    bool compute();
    void addDirection();
    void removeSelectedDirection();
    void refreshFromProject();

signals:
    // Null id = "<new>".
    void currentObjectChanged(gw::ObjectId id);

private:
    void loadObject(ObjectId id);
    void updateChartAndTable();
    void updateDipVisibility();
    void updateStaleState();
    void reloadObjectCombo();
    void rebuildDirectionLabels();

    VariogramStudio* studio_;
    QComboBox* objectCombo_;
    QComboBox* engineCombo_;
    QDoubleSpinBox* lagSpacingSpin_;
    QSpinBox* numLagsSpin_;
    QDoubleSpinBox* lagTolSpin_;
    QDoubleSpinBox* directionSpin_;
    QLabel* directionLabel_;
    QDoubleSpinBox* toleranceSpin_;
    QDoubleSpinBox* dipSpin_;
    QLabel* dipLabel_;
    QListWidget* directionList_;
    QComboBox* measureCombo_;
    // Services M10: indicator cutoff, GSLIB isill, bandwidths (0 = none) of every direction.
    QDoubleSpinBox* cutoffSpin_;
    QCheckBox* standardizeCheck_;
    QDoubleSpinBox* bandhSpin_;
    QDoubleSpinBox* bandvSpin_;
    QPushButton* computeButton_;
    QLabel* statusLabel_;
    QLabel* staleLabel_;
    LineChartWidget* chart_;
    QTableView* lagTableView_;
    std::optional<ObjectId> loadedId_;
    Revision loadedRev_ = 0;
    bool updating_ = false;
    bool lastOk_ = false;   // the last computation was committed
};

}  // namespace gw::ui
