#pragma once
// Variogram map tab of the Variogram Studio: the polar-grid engine
// (gs.polar_grid) computed over angular sectors, rasterised into a
// VariogramMap object and drawn with VarioWin's PixelMapWidget
// (libs/imported/vw_gui, verbatim).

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
    [[nodiscard]] PixelMapWidget* pixelMap() const noexcept { return pixelMap_; }

    // Builds a variogram map from experimental curves computed on `sectors`
    // equal angular sectors over [0°, 180°) (curve k centred on azimuth
    // k·180/sectors), nlags fixed-width lag bins, on a lag grid of half-lag
    // cells ((4·nlags+1)² cells centred on lag 0). Exposed for tests.
    [[nodiscard]] static VariogramMap rasterize(const ExperimentalVariogram& sectors, int nsectors);

public slots:
    bool compute();
    void refreshFromProject();

private:
    void showMap(const VariogramMap& map);
    void reloadObjectCombo();

    VariogramStudio* studio_;
    QComboBox* objectCombo_;
    QDoubleSpinBox* lagSpacingSpin_;
    QSpinBox* numLagsSpin_;
    QSpinBox* sectorsSpin_;
    QPushButton* computeButton_;
    QLabel* statusLabel_;
    PixelMapWidget* pixelMap_;
    std::unique_ptr<vw::Grid2D> grid_;
    bool updating_ = false;
};

}  // namespace gw::ui
