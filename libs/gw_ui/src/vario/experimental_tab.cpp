// Session-aware rework of VarioWinReborn src/gui/VariogramTabWidget.cpp (MIT,
// verbatim copy in libs/imported/vw_gui/src/). Layout, widget names and the
// direction list follow VarioWin; computation goes through the registry's
// experimental engines and the result is an ExperimentalVariogram object.
#include "gw/ui/vario/experimental_tab.hpp"

#include "gw/app/vario_ops.hpp"
#include "gw/engines/services.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"
#include "gw/ui/vario/variogram_studio.hpp"
#include "vario_common.hpp"
#include "vario_runner.hpp"

#include "LineChartWidget.hpp"

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTableView>
#include <QVBoxLayout>

namespace gw::ui {

namespace {

class LagTableModel : public QAbstractTableModel {
public:
    explicit LagTableModel(QObject* parent = nullptr) : QAbstractTableModel(parent) {}

    void setLags(std::vector<LagBin> lags, const QString& measure) {
        beginResetModel();
        lags_ = std::move(lags);
        measure_ = measure;
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(lags_.size());
    }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 3; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        switch (section) {
            case 0: return QStringLiteral("Pairs");
            case 1: return QStringLiteral("Mean |h|");
            case 2: return measure_;
            default: return {};
        }
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (role != Qt::DisplayRole || !index.isValid()) return {};
        const LagBin& b = lags_[static_cast<std::size_t>(index.row())];
        switch (index.column()) {
            case 0: return static_cast<qlonglong>(b.pairs);
            case 1: return b.mean_distance;
            case 2: return b.value;
            default: return {};
        }
    }

private:
    std::vector<LagBin> lags_;
    QString measure_ = QStringLiteral("Variogram");
};

// Direction list item payload: azimuth, azimuth tolerance, dip (NaN = 2D).
// [azimuth, tolerance, dip or invalid, dip tolerance or invalid]. The dip
// tolerance is set only when it differs from the azimuth tolerance (a loaded
// GSLIB/gamv curve); directions added in the tab use one tolerance for both.
QVariantList directionPayload(double azimuth, double tol, std::optional<double> dip,
                              std::optional<double> dip_tol = std::nullopt) {
    return {azimuth, tol, dip ? QVariant(*dip) : QVariant(), dip && dip_tol ? QVariant(*dip_tol) : QVariant()};
}

}  // namespace

ExperimentalTab::ExperimentalTab(VariogramStudio* studio, QWidget* parent) : QWidget(parent), studio_(studio) {
    objectCombo_ = new QComboBox(this);
    objectCombo_->setObjectName(QStringLiteral("experimentalCombo"));
    engineCombo_ = new QComboBox(this);
    engineCombo_->setObjectName(QStringLiteral("engineCombo"));
    // Services M4/L4: the registry's engines; one that cannot run here is listed disabled.
    vario::fillServiceCombo(engineCombo_, studio_->session()->services(), engines::ServiceKind::ExperimentalEngine);
    setEngineId(AppSettings::defaultEngine());

    lagSpacingSpin_ = new QDoubleSpinBox(this);
    lagSpacingSpin_->setObjectName(QStringLiteral("lagSpacingSpin"));
    lagSpacingSpin_->setRange(0.0001, 1e9);
    lagSpacingSpin_->setDecimals(4);
    lagSpacingSpin_->setValue(100.0);

    numLagsSpin_ = new QSpinBox(this);
    numLagsSpin_->setObjectName(QStringLiteral("numLagsSpin"));
    numLagsSpin_->setRange(1, 100);
    numLagsSpin_->setValue(10);

    lagTolSpin_ = new QDoubleSpinBox(this);
    lagTolSpin_->setObjectName(QStringLiteral("lagTolSpin"));
    lagTolSpin_->setRange(0.0, 1e9);
    lagTolSpin_->setDecimals(4);
    lagTolSpin_->setValue(0.0);
    lagTolSpin_->setSpecialValueText(QStringLiteral("half lag"));

    directionSpin_ = new QDoubleSpinBox(this);
    directionSpin_->setObjectName(QStringLiteral("directionSpin"));
    directionSpin_->setRange(0.0, 360.0);

    toleranceSpin_ = new QDoubleSpinBox(this);
    toleranceSpin_->setObjectName(QStringLiteral("toleranceSpin"));
    toleranceSpin_->setRange(0.1, 90.0);
    toleranceSpin_->setValue(22.5);
    toleranceSpin_->setToolTip(QStringLiteral("90 = omnidirectional"));

    dipSpin_ = new QDoubleSpinBox(this);
    dipSpin_->setObjectName(QStringLiteral("dipSpin"));
    dipSpin_->setRange(-90.0, 90.0);

    directionList_ = new QListWidget(this);
    directionList_->setObjectName(QStringLiteral("directionList"));
    directionList_->setMaximumHeight(110);

    auto* addDirButton = new QPushButton(QStringLiteral("Add Direction"), this);
    addDirButton->setObjectName(QStringLiteral("addDirectionButton"));
    auto* removeDirButton = new QPushButton(QStringLiteral("Remove Selected"), this);

    measureCombo_ = new QComboBox(this);
    measureCombo_->setObjectName(QStringLiteral("measureCombo"));
    for (const auto& item : vario::kEstimators) measureCombo_->addItem(QString::fromLatin1(item.label));

    // Services M10: the ExpVarParams options the Studio did not expose. An engine
    // that cannot honour one refuses the run or notes it (services L1 / D33).
    cutoffSpin_ = new QDoubleSpinBox(this);
    cutoffSpin_->setObjectName(QStringLiteral("cutoffSpin"));
    cutoffSpin_->setRange(-1e12, 1e12);
    cutoffSpin_->setDecimals(4);
    cutoffSpin_->setToolTip(QStringLiteral("Indicator measure: values <= cutoff are coded 1, others 0"));
    standardizeCheck_ = new QCheckBox(QStringLiteral("Standardize sill (divide by the variance, GSLIB isill)"), this);
    standardizeCheck_->setObjectName(QStringLiteral("standardizeSillCheck"));
    auto makeBand = [this](const char* name, const QString& tip) {
        auto* spin = new QDoubleSpinBox(this);
        spin->setObjectName(QLatin1String(name));
        spin->setRange(0.0, 1e9);
        spin->setDecimals(4);
        spin->setSpecialValueText(QStringLiteral("none"));
        spin->setToolTip(tip);
        return spin;
    };
    bandhSpin_ = makeBand("bandhSpin", QStringLiteral("Horizontal bandwidth of every direction (GSLIB bandwh)"));
    bandvSpin_ = makeBand("bandvSpin", QStringLiteral("Vertical bandwidth of every direction (GSLIB bandwd)"));

    computeButton_ = new QPushButton(QStringLiteral("Compute"), this);
    computeButton_->setObjectName(QStringLiteral("computeButton"));
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("statusLabel"));
    statusLabel_->setWordWrap(true);
    staleLabel_ = new QLabel(this);
    staleLabel_->setObjectName(QStringLiteral("staleLabel"));
    staleLabel_->setStyleSheet(QStringLiteral("color: #c06000"));
    staleLabel_->setWordWrap(true);
    staleLabel_->hide();

    chart_ = new LineChartWidget(this);
    chart_->setObjectName(QStringLiteral("variogramChart"));

    lagTableView_ = new QTableView(this);
    lagTableView_->setObjectName(QStringLiteral("lagTableView"));
    lagTableView_->setModel(new LagTableModel(lagTableView_));

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Experimental variogram:"), objectCombo_);
    form->addRow(QStringLiteral("Engine:"), engineCombo_);
    form->addRow(QStringLiteral("Lag spacing:"), lagSpacingSpin_);
    form->addRow(QStringLiteral("Number of lags:"), numLagsSpin_);
    form->addRow(QStringLiteral("Lag tolerance:"), lagTolSpin_);
    directionLabel_ = new QLabel(studio_->angleLabel() + QLatin1Char(':'), this);
    form->addRow(directionLabel_, directionSpin_);
    form->addRow(QStringLiteral("Angular tolerance (deg):"), toleranceSpin_);
    dipLabel_ = new QLabel(QStringLiteral("Dip (deg, +up):"), this);
    dipLabel_->setObjectName(QStringLiteral("dipLabel"));
    form->addRow(dipLabel_, dipSpin_);
    auto* dirButtons = new QHBoxLayout;
    dirButtons->addWidget(addDirButton);
    dirButtons->addWidget(removeDirButton);
    form->addRow(dirButtons);
    form->addRow(QStringLiteral("Directions:"), directionList_);
    form->addRow(QStringLiteral("Measure:"), measureCombo_);
    form->addRow(QStringLiteral("Indicator cutoff:"), cutoffSpin_);
    form->addRow(standardizeCheck_);
    form->addRow(QStringLiteral("Horizontal bandwidth:"), bandhSpin_);
    form->addRow(QStringLiteral("Vertical bandwidth:"), bandvSpin_);

    auto* left = new QVBoxLayout;
    left->addLayout(form);
    left->addWidget(computeButton_);
    left->addWidget(statusLabel_);
    left->addWidget(staleLabel_);
    left->addWidget(lagTableView_, 1);
    auto* leftPanel = new QWidget(this);
    leftPanel->setLayout(left);
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(leftPanel);
    splitter->addWidget(chart_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    auto* layout = new QHBoxLayout(this);
    layout->addWidget(splitter);

    connect(computeButton_, &QPushButton::clicked, this, &ExperimentalTab::startCompute);
    connect(studio_, &VariogramStudio::busyChanged, this, [this](bool busy) { computeButton_->setEnabled(!busy); });
    connect(addDirButton, &QPushButton::clicked, this, &ExperimentalTab::addDirection);
    connect(removeDirButton, &QPushButton::clicked, this, &ExperimentalTab::removeSelectedDirection);
    connect(measureCombo_, &QComboBox::currentIndexChanged, this, [this] {
        cutoffSpin_->setEnabled(vario::kEstimators[std::max(0, measureCombo_->currentIndex())].est ==
                                Estimator::Indicator);
        updateChartAndTable();
    });
    cutoffSpin_->setEnabled(false);
    connect(directionList_, &QListWidget::currentRowChanged, this, [this] { updateChartAndTable(); });
    connect(objectCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_) return;
        const auto id = currentObject();
        loadedId_.reset();
        if (id) loadObject(*id);
        else updateChartAndTable();
        updateStaleState();
        emit currentObjectChanged(id.value_or(ObjectId{}));
    });
    connect(studio_, &VariogramStudio::contextChanged, this, [this] {
        updateDipVisibility();
        updateStaleState();
    });
    connect(studio_, &VariogramStudio::angleConventionChanged, this, [this] {
        directionLabel_->setText(studio_->angleLabel() + QLatin1Char(':'));
        rebuildDirectionLabels();
        updateChartAndTable();
    });
    connect(studio_->session()->events(), &ProjectEvents::changed, this, [this] { refreshFromProject(); });

    reloadObjectCombo();
    updateDipVisibility();
}

std::optional<ObjectId> ExperimentalTab::currentObject() const { return vario::comboObject(objectCombo_); }

void ExperimentalTab::setCurrentObject(std::optional<ObjectId> id) {
    const int i = id ? objectCombo_->findData(idString(*id)) : 0;
    objectCombo_->setCurrentIndex(i < 0 ? 0 : i);
}

QString ExperimentalTab::engineId() const { return engineCombo_->currentData().toString(); }

bool ExperimentalTab::setEngineId(const QString& id) { return vario::selectService(engineCombo_, id); }

QString ExperimentalTab::statusText() const { return statusLabel_->text(); }

void ExperimentalTab::reloadObjectCombo() {
    updating_ = true;
    vario::fillObjectCombo(objectCombo_, studio_->session()->project(), ObjectKind::ExperimentalVariogram,
                           QStringLiteral("<new>"), loadedId_ ? loadedId_ : currentObject());
    updating_ = false;
}

void ExperimentalTab::updateDipVisibility() {
    const bool is3D = studio_->datasetIs3D();
    dipSpin_->setVisible(is3D);
    dipLabel_->setVisible(is3D);
    bandvSpin_->setEnabled(is3D);   // a 2D dataset has no vertical bandwidth
}

void ExperimentalTab::rebuildDirectionLabels() {
    for (int i = 0; i < directionList_->count(); ++i) {
        QListWidgetItem* item = directionList_->item(i);
        const QVariantList d = item->data(Qt::UserRole).toList();
        const double tol = d.value(1).toDouble();
        QString text = tol >= 90.0 ? QStringLiteral("Omnidirectional")
                                   : QStringLiteral("Direction %1 (\u00b1%2\u00b0)")
                                         .arg(studio_->toDisplayAngle(d.value(0).toDouble()))
                                         .arg(tol);
        if (d.value(2).isValid()) text += QStringLiteral(", dip=%1\u00b0").arg(d.value(2).toDouble());
        if (d.value(3).isValid()) text += QStringLiteral(" (\u00b1%1\u00b0)").arg(d.value(3).toDouble());
        item->setText(text);
    }
}

void ExperimentalTab::addDirection() {
    std::optional<double> dip;
    if (dipSpin_->isVisibleTo(this)) dip = dipSpin_->value();
    auto* item = new QListWidgetItem;
    item->setData(Qt::UserRole, directionPayload(studio_->fromDisplayAngle(directionSpin_->value()),
                                                 toleranceSpin_->value(), dip));
    directionList_->addItem(item);
    rebuildDirectionLabels();
}

void ExperimentalTab::removeSelectedDirection() { delete directionList_->takeItem(directionList_->currentRow()); }

bool ExperimentalTab::compute() {
    lastOk_ = false;
    if (!startCompute()) return false;
    studio_->waitForIdle();
    return lastOk_;
}

bool ExperimentalTab::startCompute() {
    lastOk_ = false;
    Session* s = studio_->session();
    if (studio_->isBusy()) {
        statusLabel_->setText(QStringLiteral("A computation is running -- wait for it or cancel it."));
        return false;
    }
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
    const bool is3D = dataset->is3d();

    engines::ExpVarParams params;
    params.variables = {engines::VariablePair{stdstr(var), stdstr(var),
                                              vario::kEstimators[std::max(0, measureCombo_->currentIndex())].est, 0.0}};
    if (params.variables.front().est == Estimator::Indicator) params.variables.front().cutoff = cutoffSpin_->value();
    params.standardize_sill = standardizeCheck_->isChecked();
    params.lag_spacing = lagSpacingSpin_->value();
    params.nlags = numLagsSpin_->value();
    params.lag_tol = lagTolSpin_->value();   // 0 = half the lag spacing
    params.weight_set = studio_->weightSet();

    auto makeDir = [&](double azimuth, double tol, const QVariant& dip, const QVariant& dip_tol = {}) {
        Direction3 d;
        d.azimuth = azimuth;
        d.az_tol = tol;
        if (bandhSpin_->value() > 0.0) d.bandh = bandhSpin_->value();   // 0 = none (GSLIB 1e21)
        if (is3D && bandvSpin_->value() > 0.0) d.bandv = bandvSpin_->value();
        if (is3D && dip.isValid()) {
            d.dip = dip.toDouble();
            d.dip_tol = dip_tol.isValid() ? dip_tol.toDouble() : tol;   // N-80
        }
        return d;
    };
    if (directionList_->count() > 0) {
        for (int i = 0; i < directionList_->count(); ++i) {
            const QVariantList d = directionList_->item(i)->data(Qt::UserRole).toList();
            if (d.value(2).isValid() != is3D && d.value(1).toDouble() < 90.0) {
                statusLabel_->setText(QStringLiteral("Compute failed: direction %1 %2, but the dataset is %3 -- every "
                                                     "direction must match the dataset's dimensionality.")
                                          .arg(i + 1)
                                          .arg(d.value(2).isValid() ? QStringLiteral("has a dip set")
                                                                    : QStringLiteral("has no dip set"))
                                          .arg(is3D ? QStringLiteral("3D") : QStringLiteral("2D")));
                return false;
            }
            params.directions.push_back(makeDir(d.value(0).toDouble(), d.value(1).toDouble(), d.value(2), d.value(3)));
        }
    } else {
        // No list entries: the pending direction/tolerance/dip spin boxes form one
        // implicit direction (VarioWin's single-direction behaviour).
        params.directions.push_back(makeDir(studio_->fromDisplayAngle(directionSpin_->value()),
                                            toleranceSpin_->value(),
                                            is3D ? QVariant(dipSpin_->value()) : QVariant()));
    }

    // Review services H4 / UI H4: the computation is a recorded native run
    // (gw::app::begin_experimental + commit_native). The selected object is
    // replaced only when it was computed in the Studio by the same engine from
    // the same dataset, variables and weight set (leftovers, D-06); otherwise a
    // new object is created.
    const Project& p = s->project();
    const std::string service = stdstr(engineId());
    app::ReplaceSpec replace;
    std::optional<ObjectId> target = currentObject();
    if (target && p.get(Ref<ExperimentalVariogram>{*target}) &&
        app::replaceable_by_studio(p, *target, *dsId, params, service))
        replace.outputs = {*target};
    std::vector<std::string> taken;
    for (ObjectId id : p.list(ObjectKind::ExperimentalVariogram)) taken.push_back(p.name_of(id));
    std::string name = "Variogram " + stdstr(var);
    if (params.weight_set) name += " (" + *params.weight_set + ")";
    name = app::unique_name(taken, name);
    auto job = app::begin_experimental(p, s->services(), service, *dsId, params, name, replace);
    if (!job) {
        statusLabel_->setText(QStringLiteral("Compute failed: %1").arg(formatError(job.error())));
        s->reportError(QStringLiteral("Variogram"), job.error());
        return false;
    }
    // M4 / D-06: an engine that refuses the weight set computes without it (noted).
    (*job)->set_drop_refused_weights(true);
    const bool replacing = !replace.outputs.empty();
    const QString engine = engineId();
    const bool started = vario::startVarioJob(
        studio_->runner(), s, QStringLiteral("Variogram (%1)").arg(engine), this, std::move(*job),
        [this, s, var, engine, replacing](const vario::VarioOutcome& out) {
            if (out.cancelled) {
                statusLabel_->setText(QStringLiteral("Cancelled; nothing was changed."));
                return;
            }
            if (out.error) {
                statusLabel_->setText(QStringLiteral("Compute failed: %1").arg(formatError(*out.error)));
                s->reportError(QStringLiteral("Variogram"), *out.error);
                return;
            }
            if (!out.run.ok || out.run.outputs.empty()) {
                statusLabel_->setText(QStringLiteral("Compute failed: %1").arg(qstr(out.run.message)));
                return;
            }
            const ObjectId target = out.run.outputs.front();
            const auto* ev = s->project().get(Ref<ExperimentalVariogram>{target});
            const std::size_t ncurves = ev ? ev->curves.size() : 0;
            const std::size_t nlags = ncurves ? ev->curves.front().lags.size() : 0;
            if (!replacing) {
                loadedId_.reset();
                setCurrentObject(target);
            }
            QString text = QStringLiteral("Computed %1 direction(s), %2 lags.").arg(ncurves).arg(nlags);
            for (const auto& n : out.notes) text += QStringLiteral(" [%1]").arg(qstr(n));
            statusLabel_->setText(text);
            s->reportMessage(QStringLiteral("Computed variogram of %1 with %2").arg(var, engine));
            lastOk_ = true;
        });
    if (!started) {
        statusLabel_->setText(QStringLiteral("A computation is running -- wait for it or cancel it."));
        return false;
    }
    statusLabel_->setText(QStringLiteral("Computing with %1... (Cancel in the top bar)").arg(engine));
    return true;
}

void ExperimentalTab::loadObject(ObjectId id) {
    const Project& p = studio_->session()->project();
    const auto* ev = p.get(Ref<ExperimentalVariogram>{id});
    if (!ev) return;
    loadedId_ = id;
    loadedRev_ = p.revision_of(id);
    // UI H4: restore the inputs of the recorded run (variable, weight set, lag
    // tolerance), so Compute recomputes the object it shows.
    if (const RunRecord* rec = app::producing_record(p, id); rec && app::is_experimental_operation(rec->operation))
        if (auto params = app::exp_var_params_from_json(rec->parameters); params && !params->variables.empty()) {
            studio_->setVariable(qstr(params->variables.front().head));
            studio_->setWeightSet(params->weight_set ? qstr(*params->weight_set) : QString());
            lagTolSpin_->setValue(params->lag_tol);
            // Services M10: the cutoff, isill and bandwidths of the run.
            cutoffSpin_->setValue(params->variables.front().cutoff);
            standardizeCheck_->setChecked(params->standardize_sill);
            const Direction3 d = params->directions.empty() ? Direction3{} : params->directions.front();
            bandhSpin_->setValue(d.bandh < 1e20 ? d.bandh : 0.0);
            bandvSpin_->setValue(d.bandv < 1e20 ? d.bandv : 0.0);
        }
    if (ev->lag_spacing > 0.0) lagSpacingSpin_->setValue(ev->lag_spacing);
    if (ev->nlags > 0) numLagsSpin_->setValue(ev->nlags);
    directionList_->clear();
    for (const DirectionalCurve& c : ev->curves) {
        auto* item = new QListWidgetItem;
        // N-80: a 3D curve keeps its dip even with dip_tol >= 90 (gamv atol 22.5,
        // dtol 90), else Compute refuses it; only a fully omnidirectional curve
        // has none. Its own dip tolerance travels along.
        std::optional<double> dip, dip_tol;
        const bool omni = c.dir.az_tol >= 90.0 && c.dir.dip_tol >= 90.0;
        if (c.dir.dip_tol < 90.0 || (studio_->datasetIs3D() && !omni)) dip = c.dir.dip;
        if (c.dir.dip_tol != c.dir.az_tol) dip_tol = c.dir.dip_tol;
        item->setData(Qt::UserRole, directionPayload(c.dir.azimuth, c.dir.az_tol, dip, dip_tol));
        directionList_->addItem(item);
        for (std::size_t m = 0; m < std::size(vario::kEstimators); ++m)
            if (vario::kEstimators[m].est == c.est) {
                const QSignalBlocker block(measureCombo_);
                measureCombo_->setCurrentIndex(static_cast<int>(m));
            }
    }
    cutoffSpin_->setEnabled(vario::kEstimators[std::max(0, measureCombo_->currentIndex())].est == Estimator::Indicator);
    // Review services L4: the engine that made the object (its run, else its recorded
    // Engine), so Compute recomputes it with the same service; none hard-coded here.
    if (const std::string service = app::producing_service(p, id); !service.empty()) setEngineId(qstr(service));
    rebuildDirectionLabels();
    updateChartAndTable();
}

void ExperimentalTab::updateChartAndTable() {
    auto* model = static_cast<LagTableModel*>(lagTableView_->model());
    const auto id = currentObject();
    const ExperimentalVariogram* ev =
        id ? studio_->session()->project().get(Ref<ExperimentalVariogram>{*id}) : nullptr;
    if (!ev) {
        chart_->setSeries({});
        model->setLags({}, measureCombo_->currentText());
        return;
    }
    QVector<LineChartWidget::Series> series;
    const auto& pal = vario::palette();
    for (std::size_t i = 0; i < ev->curves.size(); ++i) {
        const DirectionalCurve& c = ev->curves[i];
        LineChartWidget::Series s;
        s.name = vario::isOmni(c.dir) ? QStringLiteral("Omnidirectional")
                                      : QStringLiteral("Direction %1").arg(studio_->toDisplayAngle(c.dir.azimuth));
        s.color = pal[static_cast<int>(i % static_cast<std::size_t>(pal.size()))];
        for (const LagBin& b : c.lags)
            if (b.pairs > 0 && std::isfinite(b.value)) s.points.push_back(QPointF(b.mean_distance, b.value));
        series.push_back(s);
    }
    chart_->setSeries(series);
    int row = directionList_->currentRow();
    if (row < 0 || static_cast<std::size_t>(row) >= ev->curves.size()) row = 0;
    if (ev->curves.empty()) model->setLags({}, measureCombo_->currentText());
    else {
        const DirectionalCurve& c = ev->curves[static_cast<std::size_t>(row)];
        model->setLags(c.lags, vario::estimatorLabel(c.est));
    }
}

void ExperimentalTab::updateStaleState() {
    const auto id = currentObject();
    const Project& p = studio_->session()->project();
    if (id && p.is_stale(*id)) {
        staleLabel_->setText(QStringLiteral("Stale: the data changed since this variogram was computed -- click "
                                            "Compute to refresh it."));
        staleLabel_->show();
    } else {
        staleLabel_->hide();
    }
}

void ExperimentalTab::refreshFromProject() {
    const Project& p = studio_->session()->project();
    if (loadedId_ && !p.contains(*loadedId_)) loadedId_.reset();
    reloadObjectCombo();
    const auto id = currentObject();
    if (id && (loadedId_ != id || p.revision_of(*id) != loadedRev_)) {
        loadObject(*id);
        emit currentObjectChanged(*id);
    } else if (!id && loadedId_) {
        loadedId_.reset();
        updateChartAndTable();
    } else {
        updateChartAndTable();
    }
    updateDipVisibility();
    updateStaleState();
}

}  // namespace gw::ui
