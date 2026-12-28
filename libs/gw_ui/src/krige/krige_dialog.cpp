#include "krige/krige_dialog.hpp"

#include "krige/krige_runner.hpp"
#include "toolbox/bound_form_widget.hpp"
#include "toolbox/gslib_toolbox_services.hpp"
#include "toolbox/toolbox_page.hpp"
#include "toolbox/toolbox_panel.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/session.hpp"

#include "ParameterFormWidget.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

namespace gw::ui::krige {

namespace {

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
    engine_box_->addItem(tr("Native 3D kriging (native.krige3d)"), static_cast<int>(KrigeEngine::Native3D));
    engine_box_->addItem(tr("Gridding Studio 2D kriging (gs.kriging2d)"), static_cast<int>(KrigeEngine::Gs2D));
    engine_box_->addItem(tr("GSLIB kt3d (Toolbox)"), static_cast<int>(KrigeEngine::GslibKt3d));
    type_box_ = new QComboBox(method);
    type_box_->setObjectName(QStringLiteral("typeBox"));
    type_box_->addItem(tr("Ordinary"), static_cast<int>(engines::KrigeParams::Type::Ordinary));
    type_box_->addItem(tr("Simple"), static_cast<int>(engines::KrigeParams::Type::Simple));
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
    // Wave 4 (E-D-2): the std-dev convention; Surfer is the default (decision "Std-dev").
    convention_box_ = new QComboBox(method);
    convention_box_->setObjectName(QStringLiteral("stddevConventionBox"));
    convention_box_->addItem(tr("Surfer: includes the error nugget (default)"), true);
    convention_box_->addItem(tr("Noise-free surface: excludes the error nugget (Gridding Studio / GSLIB)"), false);
    convention_box_->setToolTip(
        tr("Point kriging: the Surfer convention adds the model's error nugget to the reported variance. "
           "GSLIB kt3d always reports the noise-free variance."));
    fm->addRow(tr("Variance / std-dev convention"), convention_box_);
    layout->addWidget(method);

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
    connect(engine_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(type_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    for (auto* spin : disc_spin_) connect(spin, &QSpinBox::valueChanged, this, [this] { updateState(); });
    connect(runner_, &NativeKrigeRunner::finished, this, [this](ObjectId run, bool ok) {
        last_run_ = run;
        last_output_ = runner_->lastOutput();
        setStatus(ok ? tr("Finished: %1").arg(qstr(session_->project().name_of(*last_output_)))
                     : tr("Failed: %1").arg(runner_->lastError()));
        updateState();
        emit runFinished(run, ok);
    });
    connect(runner_, &NativeKrigeRunner::progress, this, [this](double f) {
        setStatus(tr("Running… %1 %").arg(static_cast<int>(f * 100.0)));
    });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_output_.reset();
        reloadChoices();
    });
    // Review UI M1: objects added or removed while the dialog is open are listed
    // (current choices are kept while they exist).
    connect(session_->events(), &ProjectEvents::objectAdded, this, [this] { reloadChoices(); });
    connect(session_->events(), &ProjectEvents::objectRemoved, this, [this] { reloadChoices(); });
    reloadChoices();
}

KrigeDialog::~KrigeDialog() = default;

void KrigeDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_ds = current_id(dataset_box_), keep_m = current_id(model_box_), keep_g = current_id(grid_box_);
    const QString keep_v = variable_box_->currentText();
    reloading_ = true;
    auto fill = [&](QComboBox* box, ObjectKind kind) {
        box->clear();
        for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
    };
    fill(dataset_box_, ObjectKind::Dataset);
    fill(model_box_, ObjectKind::VariogramModel);
    fill(grid_box_, ObjectKind::GridDef);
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
    onGridChanged();
}

void KrigeDialog::onDatasetChanged() {
    const Project& p = session_->project();
    variable_box_->clear();
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr;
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

bool KrigeDialog::engineAvailable(KrigeEngine e) const {
    switch (e) {
        case KrigeEngine::Native3D: return session_->services().info(engines::ids::kKrige3D).has_value();
        case KrigeEngine::Gs2D: {
            if (!session_->services().info(engines::ids::kGsKriging)) return false;
            const auto id = grid();
            const GridDef* g = id ? session_->project().get(Ref<GridDef>{*id}) : nullptr;
            return !g || g->is2d();
        }
        case KrigeEngine::GslibKt3d: return toolbox_ != nullptr && toolbox_->programs().contains(QStringLiteral("kt3d"));
    }
    return false;
}

void KrigeDialog::updateState() {
    const bool simple = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt()) ==
                        engines::KrigeParams::Type::Simple;
    mean_spin_->setEnabled(simple);
    for (int i = 0; i < engine_box_->count(); ++i) {
        const auto e = static_cast<KrigeEngine>(engine_box_->itemData(i).toInt());
        // Unavailable entries are disabled (Qt::UserRole - 1 = item flags of the combo's model).
        engine_box_->setItemData(i, engineAvailable(e) ? QVariant() : QVariant(0), Qt::UserRole - 1);
    }
    // kt3d has no error-nugget option: its variance is always noise-free.
    convention_box_->setEnabled(engine() != KrigeEngine::GslibKt3d);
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
    run_button_->setEnabled(!isRunning());
    open_button_->setEnabled(last_output_.has_value());
}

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

bool KrigeDialog::setEngine(KrigeEngine e) {
    if (!engineAvailable(e)) return false;
    engine_box_->setCurrentIndex(engine_box_->findData(static_cast<int>(e)));
    return true;
}

void KrigeDialog::setKrigingType(engines::KrigeParams::Type type) {
    const int i = type_box_->findData(static_cast<int>(type));
    if (i >= 0) type_box_->setCurrentIndex(i);
}

void KrigeDialog::setSimpleMean(double mean) { mean_spin_->setValue(mean); }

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

KrigeEngine KrigeDialog::engine() const { return static_cast<KrigeEngine>(engine_box_->currentData().toInt()); }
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
    r.service = std::string(engine() == KrigeEngine::Gs2D ? engines::ids::kGsKriging : engines::ids::kKrige3D);
    auto& p = r.params;
    p.type = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt());
    p.simple_mean = mean_spin_->value();
    p.variable = r.variable;
    // Radii: 0 = practical ranges of the model's longest structure along its axes.
    const VariogramModel* vm = session_->project().get(Ref<VariogramModel>{*m});
    std::array<double, 3> from_model{1e21, 1e21, 1e21};
    std::array<double, 3> angles{0, 0, 0};
    if (vm && !vm->structures.empty()) {
        std::size_t longest = 0;
        for (std::size_t i = 1; i < vm->structures.size(); ++i)
            if (vm->practical_range(i) > vm->practical_range(longest)) longest = i;
        const double a = vm->practical_range(longest);
        const auto& an = vm->structures[longest].aniso;
        if (std::isfinite(a) && a > 0) from_model = {a, a * an.anis1, a * an.anis2};
        angles = {an.azimuth, an.dip, an.plunge};
    }
    for (int i = 0; i < 3; ++i) {
        const double v = radius_spin_[i]->value();
        p.search.radii[static_cast<std::size_t>(i)] = v > 0 ? v : from_model[static_cast<std::size_t>(i)];
    }
    p.search.angles = angles;
    p.search.min_data = min_spin_->value();
    p.search.max_data = max_spin_->value();
    p.search.max_per_octant = octant_spin_->value();
    p.block_discretization = {disc_spin_[0]->value(), disc_spin_[1]->value(), disc_spin_[2]->value()};
    p.report_stddev = stddev_check_->isChecked();
    p.variance_includes_error_nugget = varianceIncludesErrorNugget();
    // Only gs.kriging2d uses the rule; recording the default elsewhere keeps the parameters truthful.
    p.block_rule = engine() == KrigeEngine::Gs2D ? blockRule() : engines::KrigeParams::BlockRule::GaussLegendre;
    return r;
}

bool KrigeDialog::isRunning() const { return runner_->isRunning() || gslib_running_; }

bool KrigeDialog::run() {
    if (isRunning()) {
        setStatus(tr("A run is in progress"));
        return false;
    }
    if (!engineAvailable(engine())) {
        setStatus(tr("This method is not available for the chosen grid or build"));
        return false;
    }
    if (engine() == KrigeEngine::GslibKt3d) return runGslib();
    auto req = request();
    if (!req) {
        setStatus(tr("Choose a dataset, a variable, a variogram model and a grid"));
        return false;
    }
    auto run = runner_->start(*req);
    if (!run) {
        setStatus(runner_->lastError());
        return false;
    }
    last_run_ = *run;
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
        setStatus(tr("Cross-validation runs with the native estimators; for kt3d set koption = 1 in the Toolbox"));
        return false;
    }
    auto req = request();
    if (!req) {
        setStatus(tr("Choose a dataset, a variable, a variogram model and a grid"));
        return false;
    }
    app::KrigeJob job;
    job.dataset = req->dataset;
    job.model = req->model;
    job.grid = req->grid;
    job.variable = req->variable;
    job.service = req->service;
    job.params = req->params;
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

bool KrigeDialog::runGslib() {
    const auto ds = dataset(), m = model(), g = grid();
    if (!ds || !m || !g || variable().isEmpty()) {
        setStatus(tr("Choose a dataset, a variable, a variogram model and a grid"));
        return false;
    }
    // The choices become the active selection, so the kt3d form binds them (link 1).
    ActiveSelection a = session_->project().active();
    if (!a.dataset || a.dataset->id != *ds) a.weight_set.reset();
    a.dataset = Ref<Dataset>{*ds};
    a.variables = {stdstr(variable())};
    a.model = Ref<VariogramModel>{*m};
    a.grid = Ref<GridDef>{*g};
    session_->setActive(a);
    ToolboxPanel* panel = toolbox_->openProgram(QStringLiteral("kt3d"));
    if (!panel) {
        setStatus(tr("The kt3d form is not available"));
        return false;
    }
    QVariantMap v = panel->boundForm()->values();
    const bool simple = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt()) ==
                        engines::KrigeParams::Type::Simple;
    v[QStringLiteral("ktype")] = simple ? 0 : 1;
    v[QStringLiteral("skmean")] = mean_spin_->value();
    v[QStringLiteral("ndmin")] = min_spin_->value();
    v[QStringLiteral("ndmax")] = max_spin_->value();
    v[QStringLiteral("noct")] = octant_spin_->value();
    v[QStringLiteral("nxdis")] = disc_spin_[0]->value();
    v[QStringLiteral("nydis")] = disc_spin_[1]->value();
    v[QStringLiteral("nzdis")] = disc_spin_[2]->value();
    panel->boundForm()->form()->setValues(v);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(panel, &ToolboxPanel::resultsReady, this, [this, panel, conn](const QVector<ObjectId>& outputs) {
        disconnect(*conn);
        gslib_running_ = false;
        last_run_ = panel->currentRun();
        last_output_.reset();
        for (const ObjectId& id : outputs)
            if (session_->project().get(Ref<Grid>{id})) {
                last_output_ = id;
                break;
            }
        const RunRecord* rec = last_run_ ? session_->project().get(Ref<RunRecord>{*last_run_}) : nullptr;
        const bool ok = rec && rec->state == RunRecord::State::Succeeded && last_output_;
        setStatus(ok ? tr("kt3d finished: %1").arg(qstr(session_->project().name_of(*last_output_)))
                     : tr("kt3d failed: %1").arg(rec ? qstr(rec->log_tail).right(300) : panel->lastError()));
        updateState();
        if (last_run_) emit runFinished(*last_run_, ok);
    });
    gslib_running_ = true;
    if (!panel->run()) {
        disconnect(*conn);
        gslib_running_ = false;
        setStatus(tr("kt3d did not start: %1").arg(panel->lastError()));
        updateState();
        return false;
    }
    last_run_ = panel->currentRun();
    last_output_.reset();
    setStatus(tr("Running GSLIB kt3d…"));
    updateState();
    return true;
}

bool KrigeDialog::waitForFinished(int timeout_ms) {
    if (runner_->isRunning()) return runner_->waitForFinished(timeout_ms);
    if (gslib_running_) {
        GslibRunner* r = toolbox_ ? toolbox_->runner(QStringLiteral("kt3d")) : nullptr;
        if (!r || !r->waitForFinished(timeout_ms)) return false;
        for (int i = 0; i < 50 && gslib_running_; ++i) QCoreApplication::processEvents();
        return !gslib_running_;
    }
    return true;
}

QString KrigeDialog::statusText() const { return status_->text(); }

void KrigeDialog::setStatus(const QString& text) { status_->setText(text); }

}  // namespace gw::ui::krige
