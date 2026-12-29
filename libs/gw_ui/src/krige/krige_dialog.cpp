#include "krige/krige_dialog.hpp"

#include "krige/krige_runner.hpp"
#include "toolbox/toolbox_page.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

namespace gw::ui::krige {

namespace {

// Type box entries for universal kriging (review M10); other entries hold KrigeParams::Type.
constexpr int kLinearDrift = 100;
constexpr int kQuadraticDrift = 101;

std::optional<ObjectId> current_id(const QComboBox* box) {
    if (!box || box->currentIndex() < 0) return std::nullopt;
    return parseId(box->currentData().toString());
}

bool select_id(QComboBox* box, ObjectId id) {
    const int i = box->findData(idString(id));
    if (i < 0) return false;
    box->setCurrentIndex(i);
    return true;
}

}  // namespace

KrigeDialog::KrigeDialog(Session* session, ToolboxPage* toolbox, QWidget* parent)
    : QDialog(parent), session_(session), toolbox_(toolbox) {
    setWindowTitle(tr("Krige"));
    setObjectName(QStringLiteral("krigeDialog"));
    runner_ = new NativeKrigeRunner(session_, this);

    auto* layout = new QVBoxLayout(this);
    auto* inputs = new QGroupBox(tr("Inputs"), this);
    auto* fi = new QFormLayout(inputs);
    dataset_box_ = new QComboBox(inputs);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    variable_box_ = new QComboBox(inputs);
    variable_box_->setObjectName(QStringLiteral("variableBox"));
    model_box_ = new QComboBox(inputs);
    model_box_->setObjectName(QStringLiteral("modelBox"));
    grid_box_ = new QComboBox(inputs);
    grid_box_->setObjectName(QStringLiteral("gridBox"));
    fi->addRow(tr("Dataset"), dataset_box_);
    fi->addRow(tr("Variable"), variable_box_);
    fi->addRow(tr("Variogram model"), model_box_);
    fi->addRow(tr("Grid"), grid_box_);
    layout->addWidget(inputs);

    auto* method = new QGroupBox(tr("Estimator"), this);
    auto* fm = new QFormLayout(method);
    engine_box_ = new QComboBox(method);
    engine_box_->setObjectName(QStringLiteral("engineBox"));
    // Fix round B (services H3, L4): the estimators of the registry, one request for all.
    for (const auto& info : session_->services().list(engines::ServiceKind::Estimator)) {
        const QString label = info.id == engines::ids::kKrige3D    ? tr("Native 3D kriging (native.krige3d)")
                              : info.id == engines::ids::kGsKriging ? tr("Gridding Studio 2D kriging (gs.kriging2d)")
                              : info.id == engines::ids::kGslibKt3d ? tr("GSLIB kt3d (gslib.kt3d)")
                                                                    : QStringLiteral("%1 (%2)").arg(qstr(info.title), qstr(info.id));
        engine_box_->addItem(label, qstr(info.id));
    }
    if (const int d = engine_box_->findData(qstr(engines::ids::kKrige3D)); d >= 0) engine_box_->setCurrentIndex(d);
    type_box_ = new QComboBox(method);
    type_box_->setObjectName(QStringLiteral("typeBox"));
    type_box_->addItem(tr("Ordinary"), static_cast<int>(engines::KrigeParams::Type::Ordinary));
    type_box_->addItem(tr("Simple"), static_cast<int>(engines::KrigeParams::Type::Simple));
    // Services M10: external drift and locally varying mean (source below; recorded and re-run).
    type_box_->addItem(tr("External drift (KED)"), static_cast<int>(engines::KrigeParams::Type::ExternalDrift));
    type_box_->addItem(tr("Simple, locally varying mean (LVM)"),
                       static_cast<int>(engines::KrigeParams::Type::NonStationarySimple));
    // Review M10: kriging with a trend (every estimator; recorded as drift_terms and re-run).
    type_box_->addItem(tr("Universal, linear drift (x, y)"), kLinearDrift);
    type_box_->addItem(tr("Universal, quadratic drift (x, y, x², y², xy)"), kQuadraticDrift);
    mean_spin_ = new QDoubleSpinBox(method);
    mean_spin_->setObjectName(QStringLiteral("simpleMeanSpin"));
    mean_spin_->setRange(-1e12, 1e12);
    mean_spin_->setDecimals(6);
    fm->addRow(tr("Method"), engine_box_);
    fm->addRow(tr("Kriging type"), type_box_);
    fm->addRow(tr("Simple kriging mean"), mean_spin_);
    auto* radii = new QHBoxLayout();
    const char* rn[] = {"radiusMajorSpin", "radiusMinorSpin", "radiusVerticalSpin"};
    for (int i = 0; i < 3; ++i) {
        radius_spin_[i] = new QDoubleSpinBox(method);
        radius_spin_[i]->setObjectName(QLatin1String(rn[i]));
        radius_spin_[i]->setRange(0.0, 1e12);
        radius_spin_[i]->setDecimals(4);
        radius_spin_[i]->setSpecialValueText(tr("model"));   // 0 = from the model's longest structure
        radii->addWidget(radius_spin_[i]);
    }
    fm->addRow(tr("Search radii (major, minor, vertical; 0 = from the model)"), radii);
    auto* counts = new QHBoxLayout();
    min_spin_ = new QSpinBox(method);
    min_spin_->setObjectName(QStringLiteral("minDataSpin"));
    min_spin_->setRange(1, 10000);
    min_spin_->setValue(1);
    max_spin_ = new QSpinBox(method);
    max_spin_->setObjectName(QStringLiteral("maxDataSpin"));
    max_spin_->setRange(1, 10000);
    max_spin_->setValue(16);
    octant_spin_ = new QSpinBox(method);
    octant_spin_->setObjectName(QStringLiteral("maxPerOctantSpin"));
    octant_spin_->setRange(0, 1000);
    octant_spin_->setSpecialValueText(tr("no octants"));
    // Decision E-V-5 (data D-08): one number, two sector rules; docs/conventions.md §4.
    octant_spin_->setToolTip(
        tr("Maximum data per octant (0 = no octant search).\n"
           "native.krige3d and GSLIB kt3d: GSLIB octants, the eight sign combinations of dx, dy, dz in the "
           "unrotated frame; data on a plane (2D) fall into 4 of them, so at most 4 x n data are used.\n"
           "gs.kriging2d: eight 45-degree sectors of the search ellipse, so at most 8 x n data.\n"
           "To compare gs.kriging2d with the others on 2D data, give the GSLIB-octant engines twice the value."));
    counts->addWidget(min_spin_);
    counts->addWidget(max_spin_);
    counts->addWidget(octant_spin_);
    fm->addRow(tr("Data (min, max, per octant)"), counts);
    auto* disc = new QHBoxLayout();
    for (int i = 0; i < 3; ++i) {
        disc_spin_[i] = new QSpinBox(method);
        disc_spin_[i]->setObjectName(QStringLiteral("disc%1Spin").arg(QChar(u'X' + i)));
        disc_spin_[i]->setRange(1, 20);
        disc->addWidget(disc_spin_[i]);
    }
    fm->addRow(tr("Block discretisation (1 1 1 = points)"), disc);
    // Block weights of gs.kriging2d (findings V-F8); Gauss-Legendre is the default.
    block_rule_box_ = new QComboBox(method);
    block_rule_box_->setObjectName(QStringLiteral("blockRuleBox"));
    block_rule_box_->addItem(tr("Gauss-Legendre 3x3 (Gridding Studio)"),
                             static_cast<int>(engines::KrigeParams::BlockRule::GaussLegendre));
    block_rule_box_->addItem(tr("Surfer-compatible"), static_cast<int>(engines::KrigeParams::BlockRule::Surfer));
    fm->addRow(tr("Block rule"), block_rule_box_);
    stddev_check_ = new QCheckBox(tr("Report standard deviation instead of variance"), method);
    stddev_check_->setObjectName(QStringLiteral("stddevCheck"));
    fm->addRow(stddev_check_);
    // Review M10: trimming limits (KrigeParams::tmin / tmax, as gwb krige --tmin / --tmax);
    // empty = no limit. Data outside [tmin, tmax) are ignored by every estimator.
    auto* trim = new QHBoxLayout();
    for (int i = 0; i < 2; ++i) {
        trim_edit_[i] = new QLineEdit(method);
        trim_edit_[i]->setObjectName(i == 0 ? QStringLiteral("tminEdit") : QStringLiteral("tmaxEdit"));
        trim_edit_[i]->setPlaceholderText(tr("none"));
        trim_edit_[i]->setToolTip(tr("Trimming limit: data below tmin or at/above tmax are ignored; empty = no limit"));
        trim->addWidget(trim_edit_[i]);
    }
    fm->addRow(tr("Trimming limits (tmin, tmax)"), trim);
    // Wave 4 (E-D-2): the std-dev convention; Surfer is the default (decision "Std-dev").
    convention_box_ = new QComboBox(method);
    convention_box_->setObjectName(QStringLiteral("stddevConventionBox"));
    convention_box_->addItem(tr("Surfer: includes the error nugget (default)"), true);
    convention_box_->addItem(tr("Noise-free surface: excludes the error nugget (Gridding Studio / GSLIB)"), false);
    convention_box_->setToolTip(
        tr("A project setting (one value for every window and gwb). Point kriging: the Surfer convention adds "
           "the model's error nugget to the reported variance. GSLIB kt3d has no error nugget: with a model "
           "that has one, kt3d needs 'fold error nugget' and its run notes say how the convention was met."));
    fm->addRow(tr("Variance / std-dev convention"), convention_box_);
    layout->addWidget(method);

    // Services M10: the external drift / local mean (KED, LVM).
    auto* drift = new QGroupBox(tr("Drift / local mean (KED, LVM)"), this);
    drift->setObjectName(QStringLiteral("driftGroup"));
    auto* fd = new QFormLayout(drift);
    drift_source_box_ = new QComboBox(drift);
    drift_source_box_->setObjectName(QStringLiteral("driftSourceBox"));
    drift_source_box_->setToolTip(tr("The drift (KED) or local mean (LVM) at the grid nodes: a grid, or a dataset "
                                     "whose rows are the grid nodes (x fastest, then y, then z). GSLIB kt3d needs "
                                     "the grid's geometry; native.krige3d uses the drift cell containing each node."));
    drift_band_box_ = new QComboBox(drift);
    drift_band_box_->setObjectName(QStringLiteral("driftBandBox"));
    drift_column_box_ = new QComboBox(drift);
    drift_column_box_->setObjectName(QStringLiteral("driftDataColumnBox"));
    drift_column_box_->setToolTip(tr("The drift / local mean at the data: a column of the dataset, or the drift "
                                     "grid's value in the cell containing each datum."));
    drift_trend_check_ = new QCheckBox(tr("KED: add the linear trend (x, y)"), drift);
    drift_trend_check_->setObjectName(QStringLiteral("driftTrendCheck"));
    fd->addRow(tr("At the grid nodes"), drift_source_box_);
    fd->addRow(tr("Band / column"), drift_band_box_);
    fd->addRow(tr("At the data"), drift_column_box_);
    fd->addRow(drift_trend_check_);
    layout->addWidget(drift);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("statusLabel"));
    status_->setWordWrap(true);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    run_button_ = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button_->setObjectName(QStringLiteral("runButton"));
    xvalid_button_ = buttons->addButton(tr("Cross-validate"), QDialogButtonBox::ActionRole);
    xvalid_button_->setObjectName(QStringLiteral("crossValidateButton"));
    open_button_ = buttons->addButton(tr("Open result"), QDialogButtonBox::ActionRole);
    open_button_->setObjectName(QStringLiteral("openButton"));
    // Leftovers item 3: cokriging has its own request (AnalysisTools opens the Cokriging dialog).
    auto* cokrige_button = buttons->addButton(tr("Cokriging…"), QDialogButtonBox::ActionRole);
    cokrige_button->setObjectName(QStringLiteral("cokrigingButton"));
    connect(cokrige_button, &QPushButton::clicked, this, [this] { emit cokrigingRequested(); });
    auto* ik_button = buttons->addButton(tr("Indicator kriging…"), QDialogButtonBox::ActionRole);
    ik_button->setObjectName(QStringLiteral("indicatorKrigingButton"));
    connect(ik_button, &QPushButton::clicked, this, [this] { emit indicatorKrigingRequested(); });
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(run_button_, &QPushButton::clicked, this, [this] { run(); });
    connect(xvalid_button_, &QPushButton::clicked, this, [this] { crossValidate(); });
    connect(open_button_, &QPushButton::clicked, this, [this] {
        if (last_output_) emit openRequested(*last_output_);
    });
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] { if (!reloading_) onDatasetChanged(); });
    connect(grid_box_, &QComboBox::currentIndexChanged, this, [this] { if (!reloading_) onGridChanged(); });
    connect(drift_source_box_, &QComboBox::currentIndexChanged, this, [this] { if (!reloading_) onDriftSourceChanged(); });
    connect(engine_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(type_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    for (auto* spin : disc_spin_) connect(spin, &QSpinBox::valueChanged, this, [this] { updateState(); });
    connect(runner_, &NativeKrigeRunner::finished, this, [this](ObjectId run, bool ok) {
        last_run_ = run.is_null() ? std::nullopt : std::optional(run);   // review M7: written at the end
        last_output_ = runner_->lastOutput();
        // Fix round B: options the engine could not honour are shown, not only recorded.
        const QStringList notes = runner_->lastServiceNotes();
        const QString tail = notes.isEmpty() ? QString() : tr(" — notes: %1").arg(notes.join(QStringLiteral("; ")));
        setStatus(ok ? tr("Finished: %1%2").arg(qstr(session_->project().name_of(*last_output_)), tail)
                     : tr("Failed: %1").arg(runner_->lastError()));
        updateState();
        emit runFinished(run, ok);
    });
    connect(runner_, &NativeKrigeRunner::progress, this, [this](double f) {
        setStatus(tr("Running… %1 %").arg(static_cast<int>(f * 100.0)));
    });
    // Fix round B (UI M3): the std-dev convention is a Project setting.
    connect(convention_box_, &QComboBox::currentIndexChanged, this, [this] {
        if (syncing_) return;
        ModellingSettings st = session_->project().settings();
        st.variance_includes_error_nugget = convention_box_->currentData().toBool();
        session_->project().set_settings(st);
    });
    connect(session_->events(), &ProjectEvents::settingsChanged, this, [this] { syncSettings(); });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_output_.reset();
        syncSettings();
        reloadChoices();
    });
    syncSettings();
    // Review UI M1: objects added or removed while the dialog is open are listed
    // (current choices are kept while they exist).
    connect(session_->events(), &ProjectEvents::objectAdded, this, [this] { reloadChoices(); });
    connect(session_->events(), &ProjectEvents::objectRemoved, this, [this] { reloadChoices(); });
    reloadChoices();
}

void KrigeDialog::syncSettings() {
    syncing_ = true;
    convention_box_->setCurrentIndex(convention_box_->findData(session_->project().settings().variance_includes_error_nugget));
    syncing_ = false;
}

KrigeDialog::~KrigeDialog() = default;

void KrigeDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_ds = current_id(dataset_box_), keep_m = current_id(model_box_), keep_g = current_id(grid_box_);
    const auto keep_drift = current_id(drift_source_box_);
    const QString keep_v = variable_box_->currentText();
    const QString keep_band = drift_band_box_->currentText(), keep_col = drift_column_box_->currentText();
    reloading_ = true;
    auto fill = [&](QComboBox* box, ObjectKind kind) {
        box->clear();
        for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
    };
    fill(dataset_box_, ObjectKind::Dataset);
    fill(model_box_, ObjectKind::VariogramModel);
    fill(grid_box_, ObjectKind::GridDef);
    drift_source_box_->clear();   // services M10: grids, then datasets
    for (ObjectId id : p.list(ObjectKind::Grid))
        drift_source_box_->addItem(tr("grid: %1").arg(qstr(p.name_of(id))), idString(id));
    for (ObjectId id : p.list(ObjectKind::Dataset))
        drift_source_box_->addItem(tr("dataset: %1").arg(qstr(p.name_of(id))), idString(id));
    if (!(keep_drift && select_id(drift_source_box_, *keep_drift)) && drift_source_box_->count() > 0)
        drift_source_box_->setCurrentIndex(0);
    const ActiveSelection& a = p.active();
    auto pick = [&](QComboBox* box, std::optional<ObjectId> keep, std::optional<ObjectId> active) {
        if (keep && select_id(box, *keep)) return;
        if (active && select_id(box, *active)) return;
        if (box->count() > 0) box->setCurrentIndex(box->count() - 1);
    };
    pick(dataset_box_, keep_ds, a.dataset ? std::optional(a.dataset->id) : std::nullopt);
    pick(model_box_, keep_m, a.model ? std::optional(a.model->id) : std::nullopt);
    pick(grid_box_, keep_g, a.grid ? std::optional(a.grid->id) : std::nullopt);
    reloading_ = false;
    onDatasetChanged();
    if (!keep_v.isEmpty()) setVariable(keep_v);
    onDriftSourceChanged();
    if (!keep_band.isEmpty()) setDriftBand(keep_band);
    if (!keep_col.isEmpty()) setDriftDataColumn(keep_col);
    onGridChanged();
}

void KrigeDialog::onDriftSourceChanged() {
    const Project& p = session_->project();
    drift_band_box_->clear();
    const auto id = current_id(drift_source_box_);
    if (const Grid* g = id ? p.get(Ref<Grid>{*id}) : nullptr) {
        drift_band_box_->addItem(tr("(default: \"drift\", else the first)"), QString());
        for (const auto& b : g->band_names) drift_band_box_->addItem(qstr(b), qstr(b));
    } else if (const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr) {
        for (const auto& c : ds->columns) drift_band_box_->addItem(qstr(c.name), qstr(c.name));
    }
    updateState();
}

void KrigeDialog::onDatasetChanged() {
    const Project& p = session_->project();
    variable_box_->clear();
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr;
    drift_column_box_->clear();   // services M10: the drift at the data
    drift_column_box_->addItem(tr("(sample the drift grid at the data)"), QString());
    if (ds)
        for (const auto& c : ds->columns) drift_column_box_->addItem(qstr(c.name), qstr(c.name));
    if (ds) {
        auto vars = ds->roles.find(ColumnRole::Variable);
        std::vector<std::size_t> order;
        if (vars != ds->roles.end()) order = vars->second;
        for (std::size_t i = 0; i < ds->columns.size(); ++i)
            if (std::find(order.begin(), order.end(), i) == order.end()) order.push_back(i);
        for (std::size_t i : order)
            if (i < ds->columns.size()) variable_box_->addItem(qstr(ds->columns[i].name));
        // Active variable first.
        if (!p.active().variables.empty() && p.active().dataset && p.active().dataset->id == *id)
            setVariable(qstr(p.active().variables.front()));
    }
    updateState();
}

void KrigeDialog::onGridChanged() {
    const Project& p = session_->project();
    const auto id = current_id(grid_box_);
    const GridDef* g = id ? p.get(Ref<GridDef>{*id}) : nullptr;
    // 3D blocks: default vertical discretisation 1; nothing else to adapt.
    (void)g;
    updateState();
}

namespace {
std::string_view service_of(KrigeEngine e) {
    switch (e) {
        case KrigeEngine::Native3D: return engines::ids::kKrige3D;
        case KrigeEngine::Gs2D: return engines::ids::kGsKriging;
        case KrigeEngine::GslibKt3d: return engines::ids::kGslibKt3d;
    }
    return engines::ids::kKrige3D;
}
}  // namespace

bool KrigeDialog::serviceAvailable(const QString& id) const {
    const std::string sid = stdstr(id);
    if (!app::service_runnable(session_->services(), sid)) return false;
    if (sid == engines::ids::kGsKriging) {
        // 2D grids only, and no Z column (E27; data D-21).
        const auto gid = grid();
        const GridDef* g = gid ? session_->project().get(Ref<GridDef>{*gid}) : nullptr;
        if (g && !g->is2d()) return false;
        const auto did = dataset();
        const Dataset* ds = did ? session_->project().get(Ref<Dataset>{*did}) : nullptr;
        if (ds) {
            auto z = ds->roles.find(ColumnRole::Z);
            if (z != ds->roles.end() && !z->second.empty()) return false;
        }
    }
    return true;
}

bool KrigeDialog::engineAvailable(KrigeEngine e) const { return serviceAvailable(qstr(service_of(e))); }

QString KrigeDialog::service() const { return engine_box_->currentData().toString(); }

bool KrigeDialog::setService(const QString& id) {
    const int i = engine_box_->findData(id);
    if (i < 0 || !serviceAvailable(id)) return false;
    engine_box_->setCurrentIndex(i);
    return true;
}

void KrigeDialog::updateState() {
    const bool simple = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt()) ==
                        engines::KrigeParams::Type::Simple;
    mean_spin_->setEnabled(simple);
    for (int i = 0; i < engine_box_->count(); ++i) {
        const QString id = engine_box_->itemData(i).toString();
        // Unavailable entries are disabled (Qt::UserRole - 1 = item flags of the combo's model).
        engine_box_->setItemData(i, serviceAvailable(id) ? QVariant() : QVariant(0), Qt::UserRole - 1);
        if (id == qstr(engines::ids::kGsKriging))
            engine_box_->setItemData(i, serviceAvailable(id) ? QString()
                                                             : tr("2D grids and datasets without a Z column only"),
                                     Qt::ToolTipRole);
    }
    // The block rule is a gs.kriging2d option; native.krige3d and kt3d discretise blocks their own way.
    const bool blocks = disc_spin_[0]->value() > 1 || disc_spin_[1]->value() > 1;
    const bool gs = engine() == KrigeEngine::Gs2D;
    block_rule_box_->setEnabled(gs && blocks);
    block_rule_box_->setToolTip(
        !gs ? tr("Only gs.kriging2d has a block rule; native.krige3d and GSLIB kt3d use the kt3d block "
                 "discretisation above.")
        : !blocks ? tr("Block kriging only: set an X or Y block discretisation above 1.")
                  : tr("Gauss-Legendre 3x3: Gridding Studio's weights. Surfer-compatible: corner weights 25/384 "
                       "instead of 25/324, which reproduces Surfer's block grids."));
    // Services M10: the drift controls apply to KED / LVM only.
    const auto t = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt());
    const int td = type_box_->currentData().toInt();
    const bool drift = td != kLinearDrift && td != kQuadraticDrift && app::needs_drift_input(t);
    for (QWidget* w : {static_cast<QWidget*>(drift_source_box_), static_cast<QWidget*>(drift_band_box_),
                       static_cast<QWidget*>(drift_column_box_)})
        w->setEnabled(drift);
    drift_trend_check_->setEnabled(drift && t == engines::KrigeParams::Type::ExternalDrift);
    run_button_->setEnabled(!isRunning());
    open_button_->setEnabled(last_output_.has_value());
}

bool KrigeDialog::setDriftSource(ObjectId id) {
    if (!select_id(drift_source_box_, id)) return false;
    onDriftSourceChanged();
    return true;
}

std::optional<ObjectId> KrigeDialog::driftSource() const { return current_id(drift_source_box_); }

bool KrigeDialog::setDriftBand(const QString& band) {
    const int i = drift_band_box_->findData(band);
    if (i < 0) return false;
    drift_band_box_->setCurrentIndex(i);
    return true;
}

bool KrigeDialog::setDriftDataColumn(const QString& column) {
    const int i = drift_column_box_->findData(column);
    if (i < 0) return false;
    drift_column_box_->setCurrentIndex(i);
    return true;
}

void KrigeDialog::setDriftLinearTrend(bool on) { drift_trend_check_->setChecked(on); }

bool KrigeDialog::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}

bool KrigeDialog::setVariable(const QString& column) {
    const int i = variable_box_->findText(column);
    if (i < 0) return false;
    variable_box_->setCurrentIndex(i);
    return true;
}

bool KrigeDialog::setModel(ObjectId id) { return select_id(model_box_, id); }

void KrigeDialog::setVarianceIncludesErrorNugget(bool surfer) {
    convention_box_->setCurrentIndex(convention_box_->findData(surfer));
}

bool KrigeDialog::varianceIncludesErrorNugget() const { return convention_box_->currentData().toBool(); }

void KrigeDialog::setBlockRule(engines::KrigeParams::BlockRule rule) {
    block_rule_box_->setCurrentIndex(block_rule_box_->findData(static_cast<int>(rule)));
}

engines::KrigeParams::BlockRule KrigeDialog::blockRule() const {
    return static_cast<engines::KrigeParams::BlockRule>(block_rule_box_->currentData().toInt());
}

bool KrigeDialog::setGrid(ObjectId id) {
    if (!select_id(grid_box_, id)) return false;
    onGridChanged();
    return true;
}

bool KrigeDialog::setEngine(KrigeEngine e) { return setService(qstr(service_of(e))); }

void KrigeDialog::setKrigingType(engines::KrigeParams::Type type) {
    const int i = type_box_->findData(type == engines::KrigeParams::Type::UniversalDrift ? kLinearDrift
                                                                                       : static_cast<int>(type));
    if (i >= 0) type_box_->setCurrentIndex(i);
}

void KrigeDialog::setSimpleMean(double mean) { mean_spin_->setValue(mean); }

void KrigeDialog::setTrimmingLimits(std::optional<double> tmin, std::optional<double> tmax) {
    trim_edit_[0]->setText(tmin ? QString::number(*tmin, 'g', 17) : QString());
    trim_edit_[1]->setText(tmax ? QString::number(*tmax, 'g', 17) : QString());
}

std::optional<std::pair<double, double>> KrigeDialog::trimmingLimits() const {
    std::pair<double, double> out{-1e21, 1e21};
    for (int i = 0; i < 2; ++i) {
        const QString t = trim_edit_[i]->text().trimmed();
        if (t.isEmpty()) continue;
        bool ok = false;
        const double v = QLocale::c().toDouble(t, &ok);
        if (!ok || !std::isfinite(v)) return std::nullopt;
        (i == 0 ? out.first : out.second) = v;
    }
    if (out.first >= out.second) return std::nullopt;
    return out;
}

void KrigeDialog::setSearch(double r1, double r2, double r3, int min_data, int max_data) {
    radius_spin_[0]->setValue(r1);
    radius_spin_[1]->setValue(r2);
    radius_spin_[2]->setValue(r3);
    min_spin_->setValue(min_data);
    max_spin_->setValue(max_data);
}

void KrigeDialog::setBlockDiscretization(int nx, int ny, int nz) {
    disc_spin_[0]->setValue(nx);
    disc_spin_[1]->setValue(ny);
    disc_spin_[2]->setValue(nz);
}

KrigeEngine KrigeDialog::engine() const {
    const std::string id = stdstr(service());
    if (id == engines::ids::kGsKriging) return KrigeEngine::Gs2D;
    if (id == engines::ids::kGslibKt3d) return KrigeEngine::GslibKt3d;
    return KrigeEngine::Native3D;
}
std::optional<ObjectId> KrigeDialog::dataset() const { return current_id(dataset_box_); }
QString KrigeDialog::variable() const { return variable_box_->currentText(); }
std::optional<ObjectId> KrigeDialog::model() const { return current_id(model_box_); }
std::optional<ObjectId> KrigeDialog::grid() const { return current_id(grid_box_); }

std::optional<KrigeRequest> KrigeDialog::request() const {
    const auto ds = dataset(), m = model(), g = grid();
    if (!ds || !m || !g || variable().isEmpty()) return std::nullopt;
    KrigeRequest r;
    r.dataset = *ds;
    r.model = *m;
    r.grid = *g;
    r.variable = stdstr(variable());
    r.service = stdstr(service());
    auto& p = r.params;
    app::apply_project_settings(session_->project(), p);   // convention, fold error nugget
    const int type = type_box_->currentData().toInt();
    if (type == kLinearDrift || type == kQuadraticDrift) {
        p.type = engines::KrigeParams::Type::UniversalDrift;
        p.drift_terms = {};   // x y z xx yy zz xy xz yz
        p.drift_terms[0] = p.drift_terms[1] = true;
        if (type == kQuadraticDrift) p.drift_terms[3] = p.drift_terms[4] = p.drift_terms[6] = true;
    } else {
        p.type = static_cast<engines::KrigeParams::Type>(type);
    }
    if (app::needs_drift_input(p.type)) {   // services M10
        r.drift = driftSource();
        if (!r.drift) return std::nullopt;
        r.drift_band = stdstr(drift_band_box_->currentData().toString());
        const QString col = drift_column_box_->currentData().toString();
        if (!col.isEmpty()) p.external_drift_variable = stdstr(col);
        if (p.type == engines::KrigeParams::Type::ExternalDrift && drift_trend_check_->isChecked())
            p.drift_terms[0] = p.drift_terms[1] = true;
    }
    p.simple_mean = mean_spin_->value();
    p.variable = r.variable;
    // Radii: 0 = from the model's longest bounded structure; one rule for every
    // caller (gw/engines/search.hpp, services M6).
    for (int i = 0; i < 3; ++i) p.search.radii[static_cast<std::size_t>(i)] = radius_spin_[i]->value();
    if (const VariogramModel* vm = session_->project().get(Ref<VariogramModel>{*m}))
        (void)app::fill_search_from_model(p.search, *vm);
    p.search.min_data = min_spin_->value();
    p.search.max_data = max_spin_->value();
    p.search.max_per_octant = octant_spin_->value();
    p.block_discretization = {disc_spin_[0]->value(), disc_spin_[1]->value(), disc_spin_[2]->value()};
    p.report_stddev = stddev_check_->isChecked();
    const auto lim = trimmingLimits();
    if (!lim) return std::nullopt;
    p.tmin = lim->first;
    p.tmax = lim->second;
    // Only gs.kriging2d uses the rule; recording the default elsewhere keeps the parameters truthful.
    p.block_rule = r.service == engines::ids::kGsKriging ? blockRule() : engines::KrigeParams::BlockRule::GaussLegendre;
    return r;
}

bool KrigeDialog::isRunning() const { return runner_->isRunning(); }

bool KrigeDialog::run() {
    if (isRunning()) {
        setStatus(tr("A run is in progress"));
        return false;
    }
    if (!serviceAvailable(service())) {
        setStatus(tr("This method is not available for the chosen grid, dataset or build"));
        return false;
    }
    if (!trimmingLimits()) {
        setStatus(tr("Trimming limits must be numbers with tmin < tmax (empty = no limit)"));
        return false;
    }
    // Fix round B: every estimator (native or GSLIB) runs the same request through the runner.
    auto req = request();
    if (!req) {
        const int td = type_box_->currentData().toInt();
        const bool drift = td != kLinearDrift && td != kQuadraticDrift &&
                           app::needs_drift_input(static_cast<engines::KrigeParams::Type>(td));
        setStatus(drift && !driftSource()
                      ? tr("Choose the drift / local mean at the grid nodes (a grid or a node dataset)")
                      : tr("Choose a dataset, a variable, a variogram model and a grid"));
        return false;
    }
    // Review M7: the RunRecord is written when the compute is over (finished()).
    if (!runner_->start(*req)) {
        setStatus(runner_->lastError());
        return false;
    }
    last_run_.reset();
    last_output_.reset();
    setStatus(tr("Running %1…").arg(qstr(req->service)));
    updateState();
    return true;
}

bool KrigeDialog::crossValidate() {
    if (isRunning()) {
        setStatus(tr("A run is in progress"));
        return false;
    }
    if (engine() == KrigeEngine::GslibKt3d) {
        setStatus(tr("gslib.kt3d has no cross-validation through this dialog; use a native estimator, or set "
                     "koption = 1 in the kt3d Toolbox form"));
        return false;
    }
    if (!trimmingLimits()) {
        setStatus(tr("Trimming limits must be numbers with tmin < tmax (empty = no limit)"));
        return false;
    }
    auto req = request();
    if (!req) {
        const int td = type_box_->currentData().toInt();
        const bool drift = td != kLinearDrift && td != kQuadraticDrift &&
                           app::needs_drift_input(static_cast<engines::KrigeParams::Type>(td));
        setStatus(drift && !driftSource()
                      ? tr("Choose the drift / local mean at the grid nodes (a grid or a node dataset)")
                      : tr("Choose a dataset, a variable, a variogram model and a grid"));
        return false;
    }
    app::KrigeJob job;
    job.dataset = req->dataset;
    job.model = req->model;
    job.grid = req->grid;
    job.variable = req->variable;
    job.service = req->service;
    job.params = req->params;
    job.drift = req->drift;
    job.drift_band = req->drift_band;
    Project& p = session_->project();
    JobContext ctx;
    auto prepared = app::prepare_cross_validation(p, session_->services(), job, ctx);
    Session* s = session_;
    const auto r = app::commit_native(
        p, job.service, std::move(prepared),
        [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
            if (s->execute(std::move(c))) return {};
            return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
        },
        app::krige_parameters_json(job));
    last_run_ = r.run;
    last_output_ = r.ok && !r.outputs.empty() ? std::optional(r.outputs.front()) : std::nullopt;
    setStatus(r.ok ? tr("Cross-validation: %1").arg(qstr(r.message)) : tr("Cross-validation failed: %1").arg(qstr(r.message)));
    updateState();
    if (r.run) emit runFinished(*r.run, r.ok);
    return r.ok;
}

bool KrigeDialog::waitForFinished(int timeout_ms) {
    if (runner_->isRunning()) return runner_->waitForFinished(timeout_ms);
    return true;
}

QString KrigeDialog::statusText() const { return status_->text(); }

void KrigeDialog::setStatus(const QString& text) { status_->setText(text); }

}  // namespace gw::ui::krige
