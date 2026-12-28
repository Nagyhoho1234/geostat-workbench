#include "gw/ui/vario/variogram_studio.hpp"

#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"
#include "gw/ui/vario/experimental_tab.hpp"
#include "gw/ui/vario/model_tab.hpp"
#include "gw/ui/vario/variogram_map_tab.hpp"
#include "lmc_tab.hpp"
#include "vario_common.hpp"
#include "vario_runner.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace gw::ui {

VariogramStudio::VariogramStudio(Session* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("variogramStudio"));
    // Fix round B (UI L4): the angle display is a Project setting, not a per-window QSettings key.
    useAzimuth_ = session_->project().settings().azimuth_angles;
    // E-WS9-2: before the tabs, which follow its busy state.
    runner_ = new vario::StudioRunner(session_, this);

    datasetCombo_ = new QComboBox(this);
    datasetCombo_->setObjectName(QStringLiteral("datasetCombo"));
    datasetCombo_->setMinimumContentsLength(16);
    variableCombo_ = new QComboBox(this);
    variableCombo_->setObjectName(QStringLiteral("variableCombo"));
    variableCombo_->setMinimumContentsLength(10);
    weightCombo_ = new QComboBox(this);
    weightCombo_->setObjectName(QStringLiteral("weightCombo"));
    azimuthCheck_ = new QCheckBox(QStringLiteral("Azimuths"), this);
    azimuthCheck_->setObjectName(QStringLiteral("azimuthCheck"));
    azimuthCheck_->setChecked(useAzimuth_);
    azimuthCheck_->setToolTip(QStringLiteral(
        "Unchecked: VarioWin convention, degrees counter-clockwise from east.\n"
        "Checked: GSLIB azimuth, degrees clockwise from north (the project's convention)."));

    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel(QStringLiteral("Dataset:"), this));
    bar->addWidget(datasetCombo_, 1);
    bar->addWidget(new QLabel(QStringLiteral("Variable:"), this));
    bar->addWidget(variableCombo_, 1);
    bar->addWidget(new QLabel(QStringLiteral("Weights:"), this));
    bar->addWidget(weightCombo_, 1);
    bar->addWidget(azimuthCheck_);
    busyBar_ = new QProgressBar(this);
    busyBar_->setObjectName(QStringLiteral("studioBusyBar"));
    busyBar_->setRange(0, 0);   // indeterminate until a service reports progress
    busyBar_->setMaximumWidth(140);
    busyBar_->hide();
    cancelButton_ = new QPushButton(QStringLiteral("Cancel"), this);
    cancelButton_->setObjectName(QStringLiteral("studioCancelButton"));
    cancelButton_->setToolTip(QStringLiteral("Cancel the running computation"));
    cancelButton_->hide();
    bar->addWidget(busyBar_);
    bar->addWidget(cancelButton_);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("studioTabs"));
    experimental_ = new ExperimentalTab(this, tabs_);
    model_ = new ModelTab(this, tabs_);
    map_ = new VariogramMapTab(this, tabs_);
    tabs_->addTab(experimental_, QStringLiteral("Variogram"));
    tabs_->addTab(model_, QStringLiteral("Model"));
    tabs_->addTab(map_, QStringLiteral("Variogram Map"));
    lmc_ = new LmcTab(this, tabs_);
    tabs_->addTab(lmc_, QStringLiteral("Coregionalization"));

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addWidget(tabs_, 1);

    connect(datasetCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_) return;
        reloadVariables();
        pushActive();
        emit contextChanged();
    });
    connect(variableCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_) return;
        pushActive();
        emit contextChanged();
    });
    connect(weightCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_) return;
        pushActive();
        emit contextChanged();
    });
    connect(cancelButton_, &QPushButton::clicked, this, &VariogramStudio::cancelComputation);
    connect(runner_, &vario::StudioRunner::busyChanged, this, [this](bool busy) {
        busyBar_->setRange(0, 0);
        busyBar_->setVisible(busy);
        cancelButton_->setVisible(busy);
        cancelButton_->setEnabled(busy);
        busyBar_->setToolTip(busy ? runner_->what() : QString());
        emit busyChanged(busy);
    });
    connect(runner_, &vario::StudioRunner::progress, this, [this](double f) {
        busyBar_->setRange(0, 100);
        busyBar_->setValue(static_cast<int>(100.0 * std::clamp(f, 0.0, 1.0)));
    });
    connect(azimuthCheck_, &QCheckBox::toggled, this, &VariogramStudio::setUseAzimuth);
    connect(session_->events(), &ProjectEvents::changed, this, &VariogramStudio::onProjectChanged);
    connect(session_->events(), &ProjectEvents::settingsChanged, this, [this] { syncAngleConvention(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        syncAngleConvention();
        reloadDatasets();
        emit contextChanged();
        // Show the most recent object of each kind (the active model for the Model tab).
        const Project& p = session_->project();
        auto last = [&p](ObjectKind k) -> std::optional<ObjectId> {
            const auto ids = p.list(k);
            if (ids.empty()) return std::nullopt;
            return ids.back();
        };
        experimental_->refreshFromProject();
        experimental_->setCurrentObject(last(ObjectKind::ExperimentalVariogram));
        model_->setCurrentModel(std::nullopt);
        model_->refreshFromProject();
        map_->refreshFromProject();
        map_->setCurrentObject(last(ObjectKind::VariogramMap));
    });
    // The model tab follows the variogram shown in the Variogram tab.
    connect(experimental_, &ExperimentalTab::currentObjectChanged, this, [this](ObjectId id) {
        if (!id.is_null()) model_->setFitTarget(id);
    });

    reloadDatasets();
}

VariogramStudio::~VariogramStudio() = default;

// ---- context -------------------------------------------------------------------------------------

std::optional<ObjectId> VariogramStudio::datasetId() const { return vario::comboObject(datasetCombo_); }

std::shared_ptr<const Dataset> VariogramStudio::datasetSnapshot() const {
    const auto id = datasetId();
    if (!id) return {};
    return session_->project().snapshot(Ref<Dataset>{*id});
}

bool VariogramStudio::datasetIs3D() const {
    const auto id = datasetId();
    if (!id) return false;
    const Dataset* ds = session_->project().get(Ref<Dataset>{*id});
    return ds && ds->is3d();
}

QString VariogramStudio::variable() const { return variableCombo_->currentData().toString(); }

std::optional<std::string> VariogramStudio::weightSet() const {
    const QString w = weightCombo_->currentData().toString();
    if (w.isEmpty()) return std::nullopt;
    return stdstr(w);
}

bool VariogramStudio::setDataset(ObjectId id) {
    const int i = datasetCombo_->findData(idString(id));
    if (i < 0) return false;
    datasetCombo_->setCurrentIndex(i);
    return true;
}

bool VariogramStudio::setVariable(const QString& name) {
    const int i = variableCombo_->findData(name);
    if (i < 0) return false;
    variableCombo_->setCurrentIndex(i);
    return true;
}

bool VariogramStudio::setWeightSet(const QString& name) {
    const int i = weightCombo_->findData(name);
    if (i < 0) return false;
    weightCombo_->setCurrentIndex(i);
    return true;
}

void VariogramStudio::reloadDatasets() {
    const Project& p = session_->project();
    std::optional<ObjectId> select = datasetId();
    if (!select || !p.contains(*select)) {
        if (p.active().dataset) select = p.active().dataset->id;
        else select.reset();
    }
    updating_ = true;
    vario::fillObjectCombo(datasetCombo_, p, ObjectKind::Dataset, QString(), select);
    updating_ = false;
    reloadVariables();
}

void VariogramStudio::reloadVariables() {
    const Project& p = session_->project();
    const QString prevVar = variable();
    const QString prevWeight = weightCombo_->currentData().toString();
    updating_ = true;
    variableCombo_->clear();
    weightCombo_->clear();
    weightCombo_->addItem(QStringLiteral("(none)"), QString());
    const auto id = datasetId();
    const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr;
    if (ds) {
        std::vector<std::size_t> vars;
        if (auto it = ds->roles.find(ColumnRole::Variable); it != ds->roles.end()) vars = it->second;
        if (vars.empty()) {
            auto isCoord = [&](std::size_t c) {
                for (ColumnRole r : {ColumnRole::X, ColumnRole::Y, ColumnRole::Z})
                    if (auto it = ds->roles.find(r); it != ds->roles.end())
                        for (std::size_t k : it->second)
                            if (k == c) return true;
                return false;
            };
            for (std::size_t c = 0; c < ds->columns.size(); ++c)
                if (!isCoord(c)) vars.push_back(c);
        }
        for (std::size_t c : vars)
            if (c < ds->columns.size()) variableCombo_->addItem(qstr(ds->columns[c].name), qstr(ds->columns[c].name));
        for (const WeightSet& w : ds->weights) weightCombo_->addItem(qstr(w.name), qstr(w.name));
    }
    // Preferred variable: the previous one, else the project's active one.
    int vi = variableCombo_->findData(prevVar);
    if (vi < 0 && !p.active().variables.empty()) vi = variableCombo_->findData(qstr(p.active().variables.front()));
    variableCombo_->setCurrentIndex(vi < 0 ? (variableCombo_->count() > 0 ? 0 : -1) : vi);
    int wi = weightCombo_->findData(prevWeight);
    if ((wi < 0 || prevWeight.isEmpty()) && p.active().weight_set)
        wi = weightCombo_->findData(qstr(*p.active().weight_set));
    weightCombo_->setCurrentIndex(wi < 0 ? 0 : wi);
    updating_ = false;
}

void VariogramStudio::pushActive() {
    const auto id = datasetId();
    if (!id) return;
    ActiveSelection a = session_->project().active();
    a.dataset = Ref<Dataset>{*id};
    a.variables.clear();
    if (!variable().isEmpty()) a.variables.push_back(stdstr(variable()));
    a.weight_set = weightSet();
    session_->setActive(std::move(a));
}

void VariogramStudio::onProjectChanged(const QList<ChangeEvent>& batch) {
    bool datasets = false, active = false;
    for (const ChangeEvent& e : batch) {
        if (e.kind == ObjectKind::Dataset && e.change != ChangeKind::StalenessChanged) datasets = true;
        if (e.change == ChangeKind::ActiveChanged) active = true;
    }
    if (active && !datasets) {
        // Follow an active dataset chosen elsewhere (project tree).
        const auto& a = session_->project().active();
        if (a.dataset && datasetId() != std::optional<ObjectId>(a.dataset->id)) datasets = true;
    }
    if (!datasets) return;
    const auto before = std::make_tuple(datasetId(), variable(), weightCombo_->currentData().toString());
    const auto& a = session_->project().active();
    if (active && a.dataset) {
        updating_ = true;
        vario::fillObjectCombo(datasetCombo_, session_->project(), ObjectKind::Dataset, QString(), a.dataset->id);
        updating_ = false;
        reloadVariables();
    } else {
        reloadDatasets();
    }
    if (before != std::make_tuple(datasetId(), variable(), weightCombo_->currentData().toString()))
        emit contextChanged();
}

// ---- angles ----------------------------------------------------------------------------------------

void VariogramStudio::setUseAzimuth(bool on) {
    if (on == useAzimuth_) return;
    useAzimuth_ = on;
    {
        const QSignalBlocker block(azimuthCheck_);
        azimuthCheck_->setChecked(on);
    }
    ModellingSettings st = session_->project().settings();
    st.azimuth_angles = on;
    session_->project().set_settings(st);
    emit angleConventionChanged();
}

void VariogramStudio::syncAngleConvention() {
    const bool on = session_->project().settings().azimuth_angles;
    if (on == useAzimuth_) return;
    useAzimuth_ = on;
    {
        const QSignalBlocker block(azimuthCheck_);
        azimuthCheck_->setChecked(on);
    }
    emit angleConventionChanged();
}

double VariogramStudio::toDisplayAngle(double azimuth) const {
    return useAzimuth_ ? vario::wrap360(azimuth) : vario::wrap360(90.0 - azimuth);
}

double VariogramStudio::fromDisplayAngle(double shown) const {
    return useAzimuth_ ? vario::wrap360(shown) : vario::wrap360(90.0 - shown);
}

QString VariogramStudio::angleLabel() const {
    return useAzimuth_ ? QStringLiteral("Azimuth (deg, 0=North, CW+)") : QStringLiteral("Direction (deg, 0=East, CCW+)");
}

// ---- navigation --------------------------------------------------------------------------------------

bool VariogramStudio::showObject(ObjectId id) {
    const auto info = session_->project().info(id);
    if (!info) return false;
    switch (info->kind) {
        case ObjectKind::Dataset: return setDataset(id);
        case ObjectKind::ExperimentalVariogram:
            experimental_->setCurrentObject(id);
            tabs_->setCurrentWidget(experimental_);
            return true;
        case ObjectKind::VariogramModel:
            model_->setCurrentModel(id);
            tabs_->setCurrentWidget(model_);
            return true;
        case ObjectKind::VariogramMap:
            map_->setCurrentObject(id);
            tabs_->setCurrentWidget(map_);
            return true;
        case ObjectKind::CoregionalizationModel:
            lmc_->setCurrentLmc(id);
            tabs_->setCurrentWidget(lmc_);
            return true;
        default: return false;
    }
}

// ---- background computations (E-WS9-2) ---------------------------------------------------------------

bool VariogramStudio::isBusy() const { return runner_->isRunning(); }

void VariogramStudio::cancelComputation() {
    if (!runner_->isRunning()) return;
    runner_->cancel();
    cancelButton_->setEnabled(false);   // until the worker stops
}

bool VariogramStudio::waitForIdle(int timeout_ms) { return runner_->waitForFinished(timeout_ms); }

void VariogramStudio::reloadSettings() {
    experimental_->setEngineId(AppSettings::defaultEngine());
    if (const QString f = AppSettings::defaultFitter(); !f.isEmpty()) model_->setFitterId(f);
}

}  // namespace gw::ui
