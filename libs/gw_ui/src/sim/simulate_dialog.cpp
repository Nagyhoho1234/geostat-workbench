#include "sim/simulate_dialog.hpp"

#include "sim/sim_runner.hpp"
#include "toolbox/bound_form_widget.hpp"
#include "toolbox/gslib_toolbox_services.hpp"
#include "toolbox/toolbox_page.hpp"
#include "toolbox/toolbox_panel.hpp"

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

namespace gw::ui::sim {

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

// Radii / angles of the model's longest structure (practical ranges along its axes).
void search_from_model(const VariogramModel* vm, std::array<double, 3>& radii, std::array<double, 3>& angles) {
    radii = {1e21, 1e21, 1e21};
    angles = {0, 0, 0};
    if (!vm || vm->structures.empty()) return;
    std::size_t longest = 0;
    for (std::size_t i = 1; i < vm->structures.size(); ++i)
        if (vm->practical_range(i) > vm->practical_range(longest)) longest = i;
    const double a = vm->practical_range(longest);
    const auto& an = vm->structures[longest].aniso;
    if (std::isfinite(a) && a > 0) radii = {a, a * an.anis1, a * an.anis2};
    angles = {an.azimuth, an.dip, an.plunge};
}

}  // namespace

// ---- SimulateDialog --------------------------------------------------------------------------

SimulateDialog::SimulateDialog(Session* session, ToolboxPage* toolbox, QWidget* parent)
    : QDialog(parent), session_(session), toolbox_(toolbox) {
    setWindowTitle(tr("Simulate"));
    setObjectName(QStringLiteral("simulateDialog"));
    runner_ = new NativeSimRunner(session_, this);

    auto* layout = new QVBoxLayout(this);
    auto* inputs = new QGroupBox(tr("Inputs"), this);
    auto* fi = new QFormLayout(inputs);
    auto combo = [&](const char* name) {
        auto* b = new QComboBox(inputs);
        b->setObjectName(QLatin1String(name));
        return b;
    };
    dataset_box_ = combo("datasetBox");
    variable_box_ = combo("variableBox");
    weight_box_ = combo("weightBox");
    model_box_ = combo("modelBox");
    indicator_box_ = combo("indicatorBox");
    transform_box_ = combo("transformBox");
    grid_box_ = combo("gridBox");
    fi->addRow(tr("Dataset"), dataset_box_);
    fi->addRow(tr("Variable"), variable_box_);
    fi->addRow(tr("Declustering weights"), weight_box_);
    fi->addRow(tr("Variogram model (SGSIM)"), model_box_);
    fi->addRow(tr("Indicator models (SISIM)"), indicator_box_);
    fi->addRow(tr("Normal-score table (SGSIM)"), transform_box_);
    fi->addRow(tr("Grid"), grid_box_);
    layout->addWidget(inputs);

    auto* method = new QGroupBox(tr("Simulation"), this);
    auto* fm = new QFormLayout(method);
    engine_box_ = new QComboBox(method);
    engine_box_->setObjectName(QStringLiteral("engineBox"));
    engine_box_->addItem(tr("Native sequential Gaussian (native.sgsim)"), static_cast<int>(SimEngine::NativeSgsim));
    engine_box_->addItem(tr("Native sequential indicator (native.sisim)"), static_cast<int>(SimEngine::NativeSisim));
    engine_box_->addItem(tr("GSLIB sgsim (Toolbox)"), static_cast<int>(SimEngine::GslibSgsim));
    engine_box_->addItem(tr("GSLIB sisim (Toolbox)"), static_cast<int>(SimEngine::GslibSisim));
    type_box_ = new QComboBox(method);
    type_box_->setObjectName(QStringLiteral("typeBox"));
    type_box_->addItem(tr("Simple"), static_cast<int>(engines::KrigeParams::Type::Simple));
    type_box_->addItem(tr("Ordinary"), static_cast<int>(engines::KrigeParams::Type::Ordinary));
    mean_spin_ = new QDoubleSpinBox(method);
    mean_spin_->setObjectName(QStringLiteral("simpleMeanSpin"));
    mean_spin_->setRange(-1e12, 1e12);
    mean_spin_->setDecimals(6);
    real_spin_ = new QSpinBox(method);
    real_spin_->setObjectName(QStringLiteral("realizationsSpin"));
    real_spin_->setRange(1, 100000);
    real_spin_->setValue(10);
    seed_spin_ = new QSpinBox(method);
    seed_spin_->setObjectName(QStringLiteral("seedSpin"));
    seed_spin_->setRange(0, 2147483647);
    seed_spin_->setSpecialValueText(tr("project seed"));
    fm->addRow(tr("Method"), engine_box_);
    fm->addRow(tr("Kriging type"), type_box_);
    fm->addRow(tr("Simple kriging mean (raw data)"), mean_spin_);
    fm->addRow(tr("Realizations"), real_spin_);
    fm->addRow(tr("Seed (0 = project seed)"), seed_spin_);
    auto* radii = new QHBoxLayout();
    const char* rn[] = {"radiusMajorSpin", "radiusMinorSpin", "radiusVerticalSpin"};
    for (int i = 0; i < 3; ++i) {
        radius_spin_[i] = new QDoubleSpinBox(method);
        radius_spin_[i]->setObjectName(QLatin1String(rn[i]));
        radius_spin_[i]->setRange(0.0, 1e12);
        radius_spin_[i]->setDecimals(4);
        radius_spin_[i]->setSpecialValueText(tr("model"));
        radii->addWidget(radius_spin_[i]);
    }
    fm->addRow(tr("Search radii (major, minor, vertical; 0 = from the model)"), radii);
    auto* counts = new QHBoxLayout();
    auto spin = [&](const char* name, int lo, int hi, int v) {
        auto* s = new QSpinBox(method);
        s->setObjectName(QLatin1String(name));
        s->setRange(lo, hi);
        s->setValue(v);
        counts->addWidget(s);
        return s;
    };
    min_spin_ = spin("minDataSpin", 0, 10000, 0);
    max_spin_ = spin("maxDataSpin", 1, 10000, 16);
    prev_spin_ = spin("maxPreviousSpin", 0, 10000, 12);
    octant_spin_ = spin("maxPerOctantSpin", 0, 1000, 0);
    octant_spin_->setSpecialValueText(tr("no octants"));
    fm->addRow(tr("Data (min, max), simulated nodes (max), per octant"), counts);
    mgrid_spin_ = new QSpinBox(method);
    mgrid_spin_->setObjectName(QStringLiteral("multipleGridSpin"));
    mgrid_spin_->setRange(0, 10);
    mgrid_spin_->setSpecialValueText(tr("off"));
    fm->addRow(tr("Multiple-grid levels"), mgrid_spin_);
    assign_check_ = new QCheckBox(tr("Assign data to grid nodes"), method);
    assign_check_->setObjectName(QStringLiteral("assignCheck"));
    assign_check_->setChecked(true);
    back_check_ = new QCheckBox(tr("Back-transform normal scores (SGSIM)"), method);
    back_check_->setObjectName(QStringLiteral("backTransformCheck"));
    back_check_->setChecked(true);
    categorical_check_ = new QCheckBox(tr("Categorical variable (SISIM)"), method);
    categorical_check_->setObjectName(QStringLiteral("categoricalCheck"));
    fm->addRow(assign_check_);
    fm->addRow(back_check_);
    fm->addRow(categorical_check_);
    layout->addWidget(method);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("statusLabel"));
    status_->setWordWrap(true);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    run_button_ = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button_->setObjectName(QStringLiteral("runButton"));
    open_button_ = buttons->addButton(tr("Open result"), QDialogButtonBox::ActionRole);
    open_button_->setObjectName(QStringLiteral("openButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(run_button_, &QPushButton::clicked, this, [this] { run(); });
    connect(open_button_, &QPushButton::clicked, this, [this] {
        if (last_output_) emit openRequested(*last_output_);
    });
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] { if (!reloading_) onDatasetChanged(); });
    connect(engine_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(type_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(runner_, &NativeSimRunner::finished, this, [this](ObjectId run, bool ok) {
        last_run_ = run;
        last_output_ = runner_->lastOutput();
        setStatus(ok ? tr("Finished: %1").arg(qstr(session_->project().name_of(*last_output_)))
                     : tr("Failed: %1").arg(runner_->lastError()));
        updateState();
        emit runFinished(run, ok);
    });
    connect(runner_, &NativeSimRunner::progress, this,
            [this](double f) { setStatus(tr("Running… %1 %").arg(static_cast<int>(f * 100.0))); });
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

SimulateDialog::~SimulateDialog() = default;

void SimulateDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_ds = current_id(dataset_box_), keep_m = current_id(model_box_),
               keep_i = current_id(indicator_box_), keep_t = current_id(transform_box_),
               keep_g = current_id(grid_box_);
    const QString keep_v = variable_box_->currentText(), keep_w = weight_box_->currentText();
    const bool had_t = transform_box_->count() > 0;
    reloading_ = true;
    auto fill = [&](QComboBox* box, ObjectKind kind) {
        box->clear();
        for (ObjectId id : p.list(kind)) box->addItem(qstr(p.name_of(id)), idString(id));
    };
    fill(dataset_box_, ObjectKind::Dataset);
    fill(model_box_, ObjectKind::VariogramModel);
    fill(indicator_box_, ObjectKind::IndicatorModelSet);
    fill(grid_box_, ObjectKind::GridDef);
    transform_box_->clear();
    transform_box_->addItem(tr("(none: built from the data)"), QString());
    for (ObjectId id : p.list(ObjectKind::TransformTable)) transform_box_->addItem(qstr(p.name_of(id)), idString(id));
    const ActiveSelection& a = p.active();
    auto pick = [&](QComboBox* box, std::optional<ObjectId> keep, std::optional<ObjectId> active) {
        if (keep && select_id(box, *keep)) return;
        if (active && select_id(box, *active)) return;
        if (box->count() > 0) box->setCurrentIndex(box->count() - 1);
    };
    pick(dataset_box_, keep_ds, a.dataset ? std::optional(a.dataset->id) : std::nullopt);
    pick(model_box_, keep_m, a.model ? std::optional(a.model->id) : std::nullopt);
    pick(indicator_box_, keep_i, a.indicator_models ? std::optional(a.indicator_models->id) : std::nullopt);
    pick(grid_box_, keep_g, a.grid ? std::optional(a.grid->id) : std::nullopt);
    // Transform: the kept choice ("none" included), else the active table, else none.
    if (keep_t && select_id(transform_box_, *keep_t)) {
    } else if (had_t && !keep_t) {
        transform_box_->setCurrentIndex(0);
    } else if (!(a.transform && select_id(transform_box_, a.transform->id))) {
        transform_box_->setCurrentIndex(0);
    }
    reloading_ = false;
    onDatasetChanged();
    if (!keep_v.isEmpty()) setVariable(keep_v);
    if (!keep_w.isEmpty()) setWeightSet(weight_box_->findText(keep_w) > 0 ? keep_w : QString());
}

void SimulateDialog::onDatasetChanged() {
    const Project& p = session_->project();
    variable_box_->clear();
    weight_box_->clear();
    weight_box_->addItem(tr("(none)"));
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
        for (const auto& w : ds->weights) weight_box_->addItem(qstr(w.name));
        if (!p.active().variables.empty() && p.active().dataset && p.active().dataset->id == *id)
            setVariable(qstr(p.active().variables.front()));
        if (p.active().weight_set && p.active().dataset && p.active().dataset->id == *id)
            setWeightSet(qstr(*p.active().weight_set));
    }
    updateState();
}

bool SimulateDialog::engineAvailable(SimEngine e) const {
    switch (e) {
        case SimEngine::NativeSgsim: return session_->services().info(engines::ids::kSgsim).has_value();
        case SimEngine::NativeSisim: return session_->services().info(engines::ids::kSisim).has_value();
        case SimEngine::GslibSgsim: return toolbox_ && toolbox_->programs().contains(QStringLiteral("sgsim"));
        case SimEngine::GslibSisim: return toolbox_ && toolbox_->programs().contains(QStringLiteral("sisim"));
    }
    return false;
}

void SimulateDialog::updateState() {
    const bool simple = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt()) ==
                        engines::KrigeParams::Type::Simple;
    const SimEngine e = engine();
    const bool gauss = e == SimEngine::NativeSgsim || e == SimEngine::GslibSgsim;
    mean_spin_->setEnabled(simple && !gauss);
    model_box_->setEnabled(gauss);
    transform_box_->setEnabled(gauss);
    back_check_->setEnabled(gauss);
    indicator_box_->setEnabled(!gauss);
    categorical_check_->setEnabled(!gauss);
    for (int i = 0; i < engine_box_->count(); ++i) {
        const auto ei = static_cast<SimEngine>(engine_box_->itemData(i).toInt());
        engine_box_->setItemData(i, engineAvailable(ei) ? QVariant() : QVariant(0), Qt::UserRole - 1);
    }
    run_button_->setEnabled(!isRunning());
    open_button_->setEnabled(last_output_.has_value());
}

bool SimulateDialog::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}
bool SimulateDialog::setVariable(const QString& column) {
    const int i = variable_box_->findText(column);
    if (i < 0) return false;
    variable_box_->setCurrentIndex(i);
    return true;
}
bool SimulateDialog::setWeightSet(const QString& name) {
    if (name.isEmpty()) {
        weight_box_->setCurrentIndex(0);
        return true;
    }
    const int i = weight_box_->findText(name);
    if (i <= 0) return false;
    weight_box_->setCurrentIndex(i);
    return true;
}
bool SimulateDialog::setModel(ObjectId id) { return select_id(model_box_, id); }
bool SimulateDialog::setIndicatorModels(ObjectId id) { return select_id(indicator_box_, id); }
bool SimulateDialog::setTransform(std::optional<ObjectId> id) {
    if (!id) {
        transform_box_->setCurrentIndex(0);
        return true;
    }
    return select_id(transform_box_, *id);
}
bool SimulateDialog::setGrid(ObjectId id) { return select_id(grid_box_, id); }
bool SimulateDialog::setEngine(SimEngine e) {
    if (!engineAvailable(e)) return false;
    engine_box_->setCurrentIndex(engine_box_->findData(static_cast<int>(e)));
    return true;
}
void SimulateDialog::setKrigingType(engines::KrigeParams::Type type) {
    const int i = type_box_->findData(static_cast<int>(type));
    if (i >= 0) type_box_->setCurrentIndex(i);
}
void SimulateDialog::setRealizations(int n) { real_spin_->setValue(n); }
void SimulateDialog::setSeed(qint64 seed) { seed_spin_->setValue(static_cast<int>(seed)); }
void SimulateDialog::setSearch(double r1, double r2, double r3, int min_data, int max_data) {
    radius_spin_[0]->setValue(r1);
    radius_spin_[1]->setValue(r2);
    radius_spin_[2]->setValue(r3);
    min_spin_->setValue(min_data);
    max_spin_->setValue(max_data);
}
void SimulateDialog::setMaxPreviousNodes(int n) { prev_spin_->setValue(n); }
void SimulateDialog::setCategorical(bool on) { categorical_check_->setChecked(on); }

bool SimulateDialog::preselect(ObjectId id) {
    const auto info = session_->project().info(id);
    if (!info) return false;
    switch (info->kind) {
        case ObjectKind::Dataset: return setDataset(id);
        case ObjectKind::VariogramModel:
            if (!setModel(id)) return false;
            if (engine() != SimEngine::NativeSgsim && engine() != SimEngine::GslibSgsim) setEngine(SimEngine::NativeSgsim);
            return true;
        case ObjectKind::IndicatorModelSet:
            if (!setIndicatorModels(id)) return false;
            if (engine() != SimEngine::NativeSisim && engine() != SimEngine::GslibSisim) setEngine(SimEngine::NativeSisim);
            return true;
        case ObjectKind::TransformTable: return setTransform(id);
        case ObjectKind::GridDef: return setGrid(id);
        default: return false;
    }
}

SimEngine SimulateDialog::engine() const { return static_cast<SimEngine>(engine_box_->currentData().toInt()); }
std::optional<ObjectId> SimulateDialog::dataset() const { return current_id(dataset_box_); }
QString SimulateDialog::variable() const { return variable_box_->currentText(); }
std::optional<ObjectId> SimulateDialog::model() const { return current_id(model_box_); }
std::optional<ObjectId> SimulateDialog::indicatorModels() const { return current_id(indicator_box_); }
std::optional<ObjectId> SimulateDialog::transform() const { return current_id(transform_box_); }
std::optional<ObjectId> SimulateDialog::grid() const { return current_id(grid_box_); }

std::optional<SimRequest> SimulateDialog::request() const {
    const SimEngine e = engine();
    const bool gauss = e == SimEngine::NativeSgsim || e == SimEngine::GslibSgsim;
    const auto ds = dataset(), g = grid();
    if (!ds || !g || variable().isEmpty()) return std::nullopt;
    SimRequest r;
    r.dataset = *ds;
    r.grid = *g;
    r.variable = stdstr(variable());
    r.service = std::string(gauss ? engines::ids::kSgsim : engines::ids::kSisim);
    const Project& p = session_->project();
    const VariogramModel* search_model = nullptr;
    if (gauss) {
        r.model = model();
        if (!r.model) return std::nullopt;
        r.transform = transform();
        search_model = p.get(Ref<VariogramModel>{*r.model});
    } else {
        r.indicator_models = indicatorModels();
        if (!r.indicator_models) return std::nullopt;
        const auto* ims = p.get(Ref<IndicatorModelSet>{*r.indicator_models});
        if (ims && !ims->models.empty()) search_model = &ims->models.front();
    }
    auto& sp = r.params;
    sp.method = gauss ? engines::SimParams::Method::SequentialGaussian : engines::SimParams::Method::SequentialIndicator;
    sp.kriging.type = static_cast<engines::KrigeParams::Type>(type_box_->currentData().toInt());
    sp.kriging.simple_mean = mean_spin_->value();
    sp.kriging.variable = r.variable;
    std::array<double, 3> from_model{}, angles{};
    search_from_model(search_model, from_model, angles);
    for (std::size_t i = 0; i < 3; ++i) {
        const double v = radius_spin_[i]->value();
        sp.kriging.search.radii[i] = v > 0 ? v : from_model[i];
    }
    sp.kriging.search.angles = angles;
    sp.kriging.search.min_data = min_spin_->value();
    sp.kriging.search.max_data = max_spin_->value();
    sp.kriging.search.max_per_octant = octant_spin_->value();
    sp.realizations = real_spin_->value();
    r.project_seed = seed_spin_->value() == 0;
    if (!r.project_seed) sp.seed = seed_spin_->value();
    sp.assign_data_to_nodes = assign_check_->isChecked();
    sp.multiple_grid_levels = mgrid_spin_->value();
    sp.back_transform = back_check_->isChecked();
    sp.max_previous_nodes = prev_spin_->value();      // contracts-v4
    sp.categorical = !gauss && categorical_check_->isChecked();
    if (weight_box_->currentIndex() > 0) sp.weight_set = stdstr(weight_box_->currentText());
    return r;
}

bool SimulateDialog::isRunning() const { return runner_->isRunning() || gslib_running_; }

bool SimulateDialog::run() {
    if (isRunning()) {
        setStatus(tr("A run is in progress"));
        return false;
    }
    if (!engineAvailable(engine())) {
        setStatus(tr("This method is not available in this build"));
        return false;
    }
    if (engine() == SimEngine::GslibSgsim || engine() == SimEngine::GslibSisim) return runGslib();
    auto req = request();
    if (!req) {
        setStatus(tr("Choose a dataset, a variable, a grid and a variogram model (SGSIM) or an indicator model set (SISIM)"));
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

QString SimulateDialog::gslibProgram() const {
    return engine() == SimEngine::GslibSisim ? QStringLiteral("sisim") : QStringLiteral("sgsim");
}

bool SimulateDialog::runGslib() {
    auto req = request();
    if (!req) {
        setStatus(tr("Choose a dataset, a variable, a grid and a variogram model (SGSIM) or an indicator model set (SISIM)"));
        return false;
    }
    const QString program = gslibProgram();
    // The choices become the active selection, so the form binds them (links 1 and 3).
    ActiveSelection a = session_->project().active();
    a.dataset = Ref<Dataset>{req->dataset};
    a.variables = {req->variable};
    a.weight_set = req->params.weight_set;
    a.grid = Ref<GridDef>{req->grid};
    if (req->model) a.model = Ref<VariogramModel>{*req->model};
    if (req->indicator_models) a.indicator_models = Ref<IndicatorModelSet>{*req->indicator_models};
    if (req->transform) a.transform = Ref<TransformTable>{*req->transform};
    else a.transform.reset();
    session_->setActive(a);
    ToolboxPanel* panel = toolbox_->openProgram(program);
    if (!panel) {
        setStatus(tr("The %1 form is not available").arg(program));
        return false;
    }
    QVariantMap v = panel->boundForm()->values();
    const auto& sp = req->params;
    v[QStringLiteral("nsim")] = static_cast<int>(sp.realizations);
    v[QStringLiteral("ndmax")] = sp.kriging.search.max_data;
    v[QStringLiteral("nodmax")] = sp.max_previous_nodes;
    v[QStringLiteral("noct")] = sp.kriging.search.max_per_octant;
    v[QStringLiteral("sstrat")] = sp.assign_data_to_nodes ? 1 : 0;
    v[QStringLiteral("mults")] = sp.multiple_grid_levels > 0 ? 1 : 0;
    if (sp.multiple_grid_levels > 0) v[QStringLiteral("nmult")] = sp.multiple_grid_levels;
    if (!req->project_seed) v[QStringLiteral("seed")] = static_cast<int>(sp.seed);
    if (program == QStringLiteral("sgsim")) {
        v[QStringLiteral("ndmin")] = sp.kriging.search.min_data;
        v[QStringLiteral("ktype")] = sp.kriging.type == engines::KrigeParams::Type::Simple ? 0 : 1;
    } else {
        v[QStringLiteral("ivtype")] = sp.categorical ? 0 : 1;
        v[QStringLiteral("ktype")] = sp.kriging.type == engines::KrigeParams::Type::Simple ? 0 : 1;
    }
    panel->boundForm()->form()->setValues(v);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(panel, &ToolboxPanel::resultsReady, this,
                    [this, panel, conn, program](const QVector<ObjectId>& outputs) {
                        disconnect(*conn);
                        gslib_running_ = false;
                        last_run_ = panel->currentRun();
                        last_output_.reset();
                        for (const ObjectId& id : outputs)
                            if (session_->project().get(Ref<GridStack>{id})) {
                                last_output_ = id;
                                break;
                            }
                        const RunRecord* rec = last_run_ ? session_->project().get(Ref<RunRecord>{*last_run_}) : nullptr;
                        const bool ok = rec && rec->state == RunRecord::State::Succeeded && last_output_;
                        setStatus(ok ? tr("%1 finished: %2").arg(program, qstr(session_->project().name_of(*last_output_)))
                                     : tr("%1 failed: %2")
                                           .arg(program, rec ? qstr(rec->log_tail).right(300) : panel->lastError()));
                        updateState();
                        if (last_run_) emit runFinished(*last_run_, ok);
                    });
    gslib_running_ = true;
    if (!panel->run()) {
        disconnect(*conn);
        gslib_running_ = false;
        setStatus(tr("%1 did not start: %2").arg(program, panel->lastError()));
        updateState();
        return false;
    }
    last_run_ = panel->currentRun();
    last_output_.reset();
    setStatus(tr("Running GSLIB %1…").arg(program));
    updateState();
    return true;
}

bool SimulateDialog::waitForFinished(int timeout_ms) {
    if (runner_->isRunning()) return runner_->waitForFinished(timeout_ms);
    if (gslib_running_) {
        GslibRunner* r = toolbox_ ? toolbox_->runner(gslibProgram()) : nullptr;
        if (!r || !r->waitForFinished(timeout_ms)) return false;
        for (int i = 0; i < 50 && gslib_running_; ++i) QCoreApplication::processEvents();
        return !gslib_running_;
    }
    return true;
}

QString SimulateDialog::statusText() const { return status_->text(); }
void SimulateDialog::setStatus(const QString& text) { status_->setText(text); }

// ---- PostsimDialog ---------------------------------------------------------------------------

PostsimDialog::PostsimDialog(Session* session, QWidget* parent) : QDialog(parent), session_(session) {
    setWindowTitle(tr("Postsim"));
    setObjectName(QStringLiteral("postsimDialog"));
    runner_ = new NativeSimRunner(session_, this);
    auto* layout = new QVBoxLayout(this);
    auto* f = new QFormLayout();
    stack_box_ = new QComboBox(this);
    stack_box_->setObjectName(QStringLiteral("stackBox"));
    output_box_ = new QComboBox(this);
    output_box_->setObjectName(QStringLiteral("outputBox"));
    output_box_->addItem(tr("E-type mean and variance"), static_cast<int>(PostsimOutput::EtypeVariance));
    output_box_->addItem(tr("Probability above a cutoff, conditional means"), static_cast<int>(PostsimOutput::Probability));
    output_box_->addItem(tr("Quantile"), static_cast<int>(PostsimOutput::Quantile));
    output_box_->addItem(tr("Probability interval"), static_cast<int>(PostsimOutput::Interval));
    param_spin_ = new QDoubleSpinBox(this);
    param_spin_->setObjectName(QStringLiteral("paramSpin"));
    param_spin_->setRange(-1e12, 1e12);
    param_spin_->setDecimals(6);
    f->addRow(tr("Realizations"), stack_box_);
    f->addRow(tr("Output"), output_box_);
    f->addRow(tr("Cutoff / cdf value / probability"), param_spin_);
    layout->addLayout(f);
    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("statusLabel"));
    status_->setWordWrap(true);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(this);
    run_button_ = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    run_button_->setObjectName(QStringLiteral("runButton"));
    open_button_ = buttons->addButton(tr("Open result"), QDialogButtonBox::ActionRole);
    open_button_->setObjectName(QStringLiteral("openButton"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(run_button_, &QPushButton::clicked, this, [this] { run(); });
    connect(open_button_, &QPushButton::clicked, this, [this] {
        if (last_output_) emit openRequested(*last_output_);
    });
    connect(output_box_, &QComboBox::currentIndexChanged, this, [this] { updateState(); });
    connect(runner_, &NativeSimRunner::finished, this, [this](ObjectId run, bool ok) {
        last_run_ = run;
        last_output_ = runner_->lastOutput();
        status_->setText(ok ? tr("Finished: %1").arg(qstr(session_->project().name_of(*last_output_)))
                            : tr("Failed: %1").arg(runner_->lastError()));
        updateState();
        emit runFinished(run, ok);
    });
    connect(session_, &Session::projectReplaced, this, [this] {
        last_run_.reset();
        last_output_.reset();
        reloadChoices();
    });
    reloadChoices();
}

PostsimDialog::~PostsimDialog() = default;

void PostsimDialog::reloadChoices() {
    const Project& p = session_->project();
    const auto keep = current_id(stack_box_);
    stack_box_->clear();
    for (ObjectId id : p.list(ObjectKind::GridStack)) stack_box_->addItem(qstr(p.name_of(id)), idString(id));
    if (!(keep && select_id(stack_box_, *keep)) && stack_box_->count() > 0)
        stack_box_->setCurrentIndex(stack_box_->count() - 1);
    updateState();
}

bool PostsimDialog::setStack(ObjectId id) { return select_id(stack_box_, id); }

void PostsimDialog::setOutput(PostsimOutput output, double param) {
    output_box_->setCurrentIndex(output_box_->findData(static_cast<int>(output)));
    param_spin_->setValue(param);
}

std::optional<ObjectId> PostsimDialog::stack() const { return current_id(stack_box_); }

void PostsimDialog::updateState() {
    const auto out = static_cast<PostsimOutput>(output_box_->currentData().toInt());
    param_spin_->setEnabled(out != PostsimOutput::EtypeVariance);
    run_button_->setEnabled(!isRunning() && NativeSimRunner::postsimAvailable());
    open_button_->setEnabled(last_output_.has_value());
}

bool PostsimDialog::run() {
    const auto s = stack();
    if (!s) {
        status_->setText(tr("Choose a realization stack"));
        return false;
    }
    PostsimRequest r;
    r.stack = *s;
    r.output = static_cast<PostsimOutput>(output_box_->currentData().toInt());
    r.param = param_spin_->value();
    auto run = runner_->startPostsim(r);
    if (!run) {
        status_->setText(runner_->lastError());
        return false;
    }
    last_run_ = *run;
    last_output_.reset();
    status_->setText(tr("Running postsim…"));
    updateState();
    return true;
}

bool PostsimDialog::isRunning() const { return runner_->isRunning(); }
bool PostsimDialog::waitForFinished(int timeout_ms) { return runner_->waitForFinished(timeout_ms); }
QString PostsimDialog::statusText() const { return status_->text(); }

}  // namespace gw::ui::sim
