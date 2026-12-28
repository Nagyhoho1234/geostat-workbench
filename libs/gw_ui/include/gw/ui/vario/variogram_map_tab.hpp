#pragma once
// Variogram map tab of the Variogram Studio: a registry map engine
// (gs.polar_grid.map: polar-grid sectors rasterised; gslib.varmap: GSLIB
// varmap) computes a VariogramMap object drawn with VarioWin's PixelMapWidget
// (libs/imported/vw_gui, verbatim). Leftovers (services M4, data D-06): engine
// combo from the registry; an engine that refuses the weight set computes
// without it (noted); Compute replaces only a map of the same engine.

#include "gw/ui/shell/qt_types.hpp"

#include <QWidget>

#include <memory>
#include <optional>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class PixelMapWidget;
namespace vw { class Grid2D; }

namespace gw::ui {

class VariogramStudio;

class VariogramMapTab : public QWidget {
    Q_OBJECT

public:
    explicit VariogramMapTab(VariogramStudio* studio, QWidget* parent = nullptr);
    ~VariogramMapTab() override;

    [[nodiscard]] std::optional<ObjectId> currentObject() const;
    void setCurrentObject(std::optional<ObjectId> id);
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QString engineId() const;
    bool setEngineId(const QString& id);
    [[nodiscard]] PixelMapWidget* pixelMap() const noexcept { return pixelMap_; }

    // Builds a variogram map from experimental curves computed on `sectors`
    // equal angular sectors over [0°, 180°) (curve k centred on azimuth
    // k·180/sectors), nlags fixed-width lag bins, on a lag grid of half-lag
    // cells ((4·nlags+1)² cells centred on lag 0). Exposed for tests.
    [[nodiscard]] static VariogramMap rasterize(const ExperimentalVariogram& sectors, int nsectors);

public slots:
    // E-WS9-2: as ExperimentalTab::startCompute / compute.
    bool startCompute();
    bool compute();
    void refreshFromProject();

private:
    void showMap(const VariogramMap& map);
    void reloadObjectCombo();

    VariogramStudio* studio_;
    QComboBox* objectCombo_;
    QComboBox* engineCombo_;
    QDoubleSpinBox* lagSpacingSpin_;
    QSpinBox* numLagsSpin_;
    QSpinBox* sectorsSpin_;
    QPushButton* computeButton_;
    QLabel* statusLabel_;
    PixelMapWidget* pixelMap_;
    std::unique_ptr<vw::Grid2D> grid_;
    bool updating_ = false;
    bool lastOk_ = false;
};

}  // namespace gw::ui
