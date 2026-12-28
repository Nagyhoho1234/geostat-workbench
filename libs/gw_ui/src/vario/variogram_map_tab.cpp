// Variogram map tab: VarioWin's PixelMapWidget (verbatim, libs/imported/vw_gui)
// showing a VariogramMap object computed from gs.polar_grid sectors.
#include "gw/ui/vario/variogram_map_tab.hpp"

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
    VariogramMap map;
    const int nlags = std::max(1, ev.nlags);
    const double lag = ev.lag_spacing > 0.0 ? ev.lag_spacing : 1.0;
    // Cells of half a lag, so the first lag bin [0, lag) shows as a ring around (0, 0).
    const double cell = 0.5 * lag;
    const std::int64_t n = 4 * static_cast<std::int64_t>(nlags) + 1;
    map.lag_grid.nx = n;
    map.lag_grid.ny = n;
    map.lag_grid.nz = 1;
    map.lag_grid.xsiz = cell;
    map.lag_grid.ysiz = cell;
    map.lag_grid.xmn = -cell * static_cast<double>(2 * nlags);
    map.lag_grid.ymn = -cell * static_cast<double>(2 * nlags);
    if (!ev.curves.empty()) {
        map.est = ev.curves.front().est;
        map.head = ev.curves.front().head;
        map.tail = ev.curves.front().tail;
    }
    const auto cells = static_cast<std::size_t>(n * n);
    map.values.assign(cells, std::numeric_limits<double>::quiet_NaN());
    map.pairs.assign(cells, 0);
    if (nsectors <= 0 || ev.curves.size() < static_cast<std::size_t>(nsectors)) return map;
    const double sector = 180.0 / nsectors;
    for (std::int64_t iy = 0; iy < n; ++iy) {
        for (std::int64_t ix = 0; ix < n; ++ix) {
            const double x = map.lag_grid.xmn + static_cast<double>(ix) * cell;
            const double y = map.lag_grid.ymn + static_cast<double>(iy) * cell;
            const double h = std::hypot(x, y);
            if (h <= 0.0) continue;
            // Fixed bins [k·lag, (k+1)·lag) as the polar grid reports them.
            const auto bin = static_cast<std::size_t>(std::floor(h / lag));
            const double az = std::fmod(std::atan2(x, y) * 180.0 / vario::kPi + 360.0, 180.0);
            const auto k = static_cast<std::size_t>(std::lround(az / sector)) % static_cast<std::size_t>(nsectors);
            const DirectionalCurve& c = ev.curves[k];
            if (bin >= c.lags.size()) continue;
            const LagBin& b = c.lags[bin];
            const auto idx = static_cast<std::size_t>(ix + n * iy);
            map.pairs[idx] = b.pairs;
            if (b.pairs > 0) map.values[idx] = b.value;
        }
    }
    return map;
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
    const double half = 90.0 / nsectors;
    for (int k = 0; k < nsectors; ++k) {
        Direction3 d;
        d.azimuth = k * (180.0 / nsectors);
        d.az_tol = half;
        params.directions.push_back(d);
    }
    auto engine = s->services().create<engines::IExperimentalEngine>(engines::ids::kPolarGrid);
    if (!engine) {
        statusLabel_->setText(QStringLiteral("Compute failed: the polar-grid engine is not available."));
        return false;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    JobContext ctx;
    auto ev = engine->compute(*dataset, params, ctx);
    QApplication::restoreOverrideCursor();
    if (!ev) {
        statusLabel_->setText(QStringLiteral("Compute failed: %1").arg(formatError(ev.error())));
        s->reportError(QStringLiteral("Variogram map"), ev.error());
        return false;
    }
    VariogramMap map = rasterize(*ev, nsectors);
    std::vector<Dependency> deps{s->dependencyOn(*dsId)};
    std::optional<ObjectId> target = currentObject();
    if (target && s->project().get(Ref<VariogramMap>{*target})) {
        std::vector<std::unique_ptr<gs::core::ICommand>> cmds;
        cmds.push_back(replace_object(s->project(), *target, ObjectValue{std::move(map)}, std::move(deps)));
        if (!s->executeMacro(QStringLiteral("Compute variogram map"), std::move(cmds))) return false;
    } else {
        target = s->addObject(ObjectValue{std::move(map)}, QStringLiteral("Variogram map %1").arg(var), std::move(deps));
        if (!target) return false;
        setCurrentObject(*target);
    }
    statusLabel_->setText(QStringLiteral("Computed %1 sectors x %2 lags.").arg(nsectors).arg(params.nlags));
    return true;
}

void VariogramMapTab::showMap(const VariogramMap& map) {
    const auto nx = static_cast<std::size_t>(map.lag_grid.nx);
    const auto ny = static_cast<std::size_t>(map.lag_grid.ny);
    auto grid = std::make_unique<vw::Grid2D>(nx, ny, map.lag_grid.xmn, map.lag_grid.ymn, map.lag_grid.xsiz,
                                             map.lag_grid.ysiz);
    for (std::size_t iy = 0; iy < ny; ++iy)
        for (std::size_t ix = 0; ix < nx; ++ix) {
            const std::size_t i = ix + nx * iy;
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
        lagSpacingSpin_->setValue(2.0 * map->lag_grid.xsiz);
        numLagsSpin_->setValue(static_cast<int>((map->lag_grid.nx - 1) / 4));
    }
    showMap(*map);
}

}  // namespace gw::ui
