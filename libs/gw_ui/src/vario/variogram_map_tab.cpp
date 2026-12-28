// Variogram map tab: VarioWin's PixelMapWidget (verbatim, libs/imported/vw_gui)
// showing a VariogramMap object computed from gs.polar_grid sectors.
#include "gw/ui/vario/variogram_map_tab.hpp"

#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/vario/variogram_studio.hpp"
#include "vario_common.hpp"

#include "PixelMapWidget.hpp"
#include "vw/types/grid2d.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>
#include <limits>

namespace gw::ui {

VariogramMapTab::VariogramMapTab(VariogramStudio* studio, QWidget* parent) : QWidget(parent), studio_(studio) {
    objectCombo_ = new QComboBox(this);
    objectCombo_->setObjectName(QStringLiteral("variogramMapCombo"));
    lagSpacingSpin_ = new QDoubleSpinBox(this);
    lagSpacingSpin_->setObjectName(QStringLiteral("mapLagSpacingSpin"));
    lagSpacingSpin_->setRange(0.0001, 1e9);
    lagSpacingSpin_->setDecimals(4);
    lagSpacingSpin_->setValue(100.0);
    numLagsSpin_ = new QSpinBox(this);
    numLagsSpin_->setObjectName(QStringLiteral("mapNumLagsSpin"));
    numLagsSpin_->setRange(1, 200);
    numLagsSpin_->setValue(10);
    sectorsSpin_ = new QSpinBox(this);
    sectorsSpin_->setObjectName(QStringLiteral("sectorsSpin"));
    sectorsSpin_->setRange(4, 180);
    sectorsSpin_->setValue(36);
    computeButton_ = new QPushButton(QStringLiteral("Compute"), this);
    computeButton_->setObjectName(QStringLiteral("mapComputeButton"));
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("mapStatusLabel"));
    statusLabel_->setWordWrap(true);
    pixelMap_ = new PixelMapWidget(this);
    pixelMap_->setObjectName(QStringLiteral("variogramMap"));

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Variogram map:"), objectCombo_);
    form->addRow(QStringLiteral("Lag spacing:"), lagSpacingSpin_);
    form->addRow(QStringLiteral("Number of lags:"), numLagsSpin_);
    form->addRow(QStringLiteral("Angular sectors:"), sectorsSpin_);
    auto* left = new QVBoxLayout;
    left->addLayout(form);
    left->addWidget(computeButton_);
    left->addWidget(statusLabel_);
    left->addWidget(new QLabel(QStringLiteral("Polar-grid engine (Gridding Studio), 2D data.\nBlue = low, red = high; "
                                              "north up, lag (0,0) at the centre."),
                               this));
    left->addStretch(1);
    auto* layout = new QHBoxLayout(this);
    layout->addLayout(left, 0);
    layout->addWidget(pixelMap_, 1);

    connect(computeButton_, &QPushButton::clicked, this, &VariogramMapTab::compute);
    connect(objectCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_) refreshFromProject();
    });
    connect(studio_->session()->events(), &ProjectEvents::changed, this, &VariogramMapTab::refreshFromProject);
    reloadObjectCombo();
}

VariogramMapTab::~VariogramMapTab() {
    pixelMap_->setGrid(nullptr);
}

std::optional<ObjectId> VariogramMapTab::currentObject() const { return vario::comboObject(objectCombo_); }

void VariogramMapTab::setCurrentObject(std::optional<ObjectId> id) {
    const int i = id ? objectCombo_->findData(idString(*id)) : 0;
    objectCombo_->setCurrentIndex(i < 0 ? 0 : i);
}

QString VariogramMapTab::statusText() const { return statusLabel_->text(); }

void VariogramMapTab::reloadObjectCombo() {
    updating_ = true;
    vario::fillObjectCombo(objectCombo_, studio_->session()->project(), ObjectKind::VariogramMap,
                           QStringLiteral("<new>"), currentObject());
    updating_ = false;
}

VariogramMap VariogramMapTab::rasterize(const ExperimentalVariogram& ev, int nsectors) {
    // contracts-v3: the rasterisation lives in gw_engines (gs.polar_grid.map).
    return engines::rasterize_sector_curves(ev, nsectors);
}

bool VariogramMapTab::compute() {
    Session* s = studio_->session();
    const auto dsId = studio_->datasetId();
    const auto dataset = studio_->datasetSnapshot();
    if (!dsId || !dataset) {
        statusLabel_->setText(QStringLiteral("Compute failed: no dataset loaded."));
        return false;
    }
    const QString var = studio_->variable();
    if (var.isEmpty()) {
        statusLabel_->setText(QStringLiteral("Compute failed: choose a variable."));
        return false;
    }
    const int nsectors = sectorsSpin_->value();
    engines::ExpVarParams params;
    params.variables = {engines::VariablePair{stdstr(var), stdstr(var), Estimator::Semivariogram, 0.0}};
    params.lag_spacing = lagSpacingSpin_->value();
    params.nlags = numLagsSpin_->value();
    params.polar_angle_sectors = nsectors;
    params.weight_set = studio_->weightSet();
    // contracts-v3: the registry's variogram-map engine (default gs.polar_grid.map).
    // Review services H4: recorded as a native run; the selected map is replaced
    // only when it was computed from the same dataset, variable and weight set.
    const auto service = s->services().default_id(engines::ServiceKind::VariogramMapEngine);
    if (!service) {
        statusLabel_->setText(QStringLiteral("Compute failed: no variogram map engine is available."));
        return false;
    }
    Project& p = s->project();
    app::ReplaceSpec replace;
    std::optional<ObjectId> target = currentObject();
    if (target && p.get(Ref<VariogramMap>{*target}) && app::same_experimental_inputs(p, *target, *dsId, params))
        replace.outputs = {*target};
    std::vector<std::string> taken;
    for (ObjectId id : p.list(ObjectKind::VariogramMap)) taken.push_back(p.name_of(id));
    const std::string name = app::unique_name(taken, "Variogram map " + stdstr(var));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    JobContext ctx;
    auto prepared = app::prepare_variogram_map(p, s->services(), *service, *dsId, params, ctx, name, replace);
    QApplication::restoreOverrideCursor();
    if (!prepared) {
        statusLabel_->setText(QStringLiteral("Compute failed: %1").arg(formatError(prepared.error())));
        s->reportError(QStringLiteral("Variogram map"), prepared.error());
        return false;
    }
    const auto exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
        if (s->execute(std::move(c))) return {};
        return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
    };
    const auto run = app::commit_native(p, *service, std::move(prepared), exec, app::exp_var_parameters_json(params));
    if (!run.ok || run.outputs.empty()) {
        statusLabel_->setText(QStringLiteral("Compute failed: %1").arg(qstr(run.message)));
        return false;
    }
    target = run.outputs.front();
    if (replace.outputs.empty()) setCurrentObject(*target);
    statusLabel_->setText(QStringLiteral("Computed %1 sectors x %2 lags.").arg(nsectors).arg(params.nlags));
    return true;
}

void VariogramMapTab::showMap(const VariogramMap& map) {
    const auto nx = static_cast<std::size_t>(map.lag_grid.nx);
    const auto ny = static_cast<std::size_t>(map.lag_grid.ny);
    auto grid = std::make_unique<vw::Grid2D>(nx, ny, map.lag_grid.xmn, map.lag_grid.ymn, map.lag_grid.xsiz,
                                             map.lag_grid.ysiz);
    // D-06: a 3D map (GSLIB varmap with nzlag > 0) shows the layer of vertical lag 0.
    const std::size_t kz = map.lag_grid.nz > 1 ? static_cast<std::size_t>((map.lag_grid.nz - 1) / 2) : 0;
    for (std::size_t iy = 0; iy < ny; ++iy)
        for (std::size_t ix = 0; ix < nx; ++ix) {
            const std::size_t i = ix + nx * (iy + ny * kz);
            const double v = i < map.values.size() ? map.values[i] : std::numeric_limits<double>::quiet_NaN();
            grid->set(ix, iy, std::isfinite(v) ? v : vw::Grid2D::blankValue());
        }
    pixelMap_->setGrid(grid.get());
    grid_ = std::move(grid);
}

void VariogramMapTab::refreshFromProject() {
    reloadObjectCombo();
    const auto id = currentObject();
    const VariogramMap* map = id ? studio_->session()->project().get(Ref<VariogramMap>{*id}) : nullptr;
    if (!map) {
        pixelMap_->setGrid(nullptr);
        grid_.reset();
        return;
    }
    {
        const QSignalBlocker b1(lagSpacingSpin_), b2(numLagsSpin_);
        // M4/D-06: the stored request; the polar-raster guess only for maps saved without it.
        lagSpacingSpin_->setValue(map->lag_spacing > 0.0 ? map->lag_spacing : 2.0 * map->lag_grid.xsiz);
        numLagsSpin_->setValue(map->nlags > 0 ? map->nlags : static_cast<int>((map->lag_grid.nx - 1) / 4));
    }
    showMap(*map);
}

}  // namespace gw::ui
