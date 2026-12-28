#include "checks/reproduction_panel.hpp"

#include "gw/ui/shell/angle_display.hpp"
#include "gw/ui/shell/project_events.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"
#include "gw/ui/shell/settings.hpp"

#include "gw/app/vario_ops.hpp"

#include "gui/charts/VariogramChartView.h"

#include <QComboBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QtCharts/QChart>
#include <QtCharts/QChartView>
#include <QtCharts/QLineSeries>
#include <QtCharts/QScatterSeries>
#include <QtCharts/QValueAxis>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gw::ui::checks {

namespace {

std::optional<ObjectId> current_id(const QComboBox* box) {
    if (!box || box->currentIndex() < 0) return std::nullopt;
    const QString s = box->currentData().toString();
    if (s.isEmpty()) return std::nullopt;
    return parseId(s);
}

bool select_id(QComboBox* box, ObjectId id) {
    const int i = box->findData(idString(id));
    if (i < 0) return false;
    box->setCurrentIndex(i);
    return true;
}

// Review UI L4: the angle follows the Project setting azimuth_angles.
QString curve_label(const DirectionalCurve& c, bool azimuth_angles) {
    if (c.dir.az_tol >= 90.0 && c.dir.dip_tol >= 90.0) return QObject::tr("omnidirectional");
    return QObject::tr("%1 dip %2").arg(angleText(azimuth_angles, c.dir.azimuth)).arg(c.dir.dip, 0, 'g', 4);
}

QString fmt(double v, int prec = 3) { return std::isfinite(v) ? QString::number(v, 'g', prec) : QStringLiteral("–"); }

// Bins at lag 0 (BinLayout::CentredOnMultiples: pairs closer than the lag tolerance) carry no
// envelope; gw::is_zero_lag gives the same answer for every engine (D-04).
ExperimentalVariogram drop_zero_lags(ExperimentalVariogram ev) {
    for (auto& c : ev.curves)
        c.lags.erase(std::remove_if(c.lags.begin(), c.lags.end(),
                                    [](const LagBin& b) { return is_zero_lag(b) || !(b.lag_center > 0.0); }),
                     c.lags.end());
    return ev;
}

// Leftovers (services L4): the engines tried for the data variogram along the grid
// axes, created on the UI thread: the user's default engine (Settings), then the
// registry's default.
std::vector<std::unique_ptr<engines::IExperimentalEngine>> data_variogram_engines(const engines::ServiceRegistry& reg) {
    std::vector<std::string> ids;
    if (const std::string pref = stdstr(AppSettings::defaultEngine()); app::service_runnable(reg, pref)) ids.push_back(pref);
    if (auto d = reg.default_id(engines::ServiceKind::ExperimentalEngine);
        d && app::service_runnable(reg, *d) && (ids.empty() || ids.front() != *d))
        ids.push_back(*d);
    std::vector<std::unique_ptr<engines::IExperimentalEngine>> out;
    for (const auto& id : ids)
        if (auto e = reg.create<engines::IExperimentalEngine>(id)) out.push_back(std::move(e));
    return out;
}

// Worker thread: the data variogram along the grid axes with one engine.
Result<ExperimentalVariogram> data_variogram_with(engines::IExperimentalEngine& eng, const Dataset& ds,
                                                  const GridDef& g, const std::string& variable, int nlags,
                                                  JobContext& ctx) {
    std::vector<engines::gridded::GridStep> steps = engines::gridded::axis_steps(g);
    if (!ds.is3d())
        steps.erase(std::remove_if(steps.begin(), steps.end(), [](const auto& s) { return s.dz != 0; }), steps.end());
    ExperimentalVariogram out;
    for (const auto& s : steps) {
        if (ctx.is_cancelled()) return make_error(ErrorCode::Cancelled, "reproduction check cancelled");
        engines::ExpVarParams p;
        p.variables = {{variable, variable, Estimator::Semivariogram, 0.0}};
        Direction3 d = engines::gridded::step_direction(g, s);
        d.az_tol = 22.5;
        d.dip_tol = 22.5;
        d.bandh = d.bandv = 1e21;
        p.directions = {d};
        p.lag_spacing = engines::gridded::step_length(g, s);
        p.lag_tol = 0.5 * p.lag_spacing;
        p.nlags = nlags;
        auto ev = eng.compute(ds, p, ctx);
        if (!ev) return ev.error();
        if (out.curves.empty()) {
            out = *ev;
            out.curves.clear();
        }
        for (auto& c : ev->curves) out.curves.push_back(std::move(c));
    }
    return drop_zero_lags(std::move(out));
}

// Worker thread: the first engine whose lags sit at multiples of the grid step
// (the realizations' gridded variograms do); one that bins otherwise
// (gs.polar_grid) or refuses (3D steps) gives way to the next.
Result<ExperimentalVariogram> data_variogram_along_grid(
    const std::vector<std::unique_ptr<engines::IExperimentalEngine>>& engines, const Dataset& ds, const GridDef& g,
    const std::string& variable, int nlags, JobContext& ctx) {
    Result<ExperimentalVariogram> first = make_error(ErrorCode::InvalidArgument, "no experimental variogram engine is registered");
    for (std::size_t k = 0; k < engines.size(); ++k) {
        auto ev = data_variogram_with(*engines[k], ds, g, variable, nlags, ctx);
        if (!ev && ev.error().code == ErrorCode::Cancelled) return ev;
        if (ev && (ev->bin_layout == BinLayout::CentredOnMultiples || k + 1 == engines.size())) return ev;
        if (k == 0 && !ev) first = std::move(ev);
    }
    return first;
}

}  // namespace

std::vector<std::int64_t> parse_realization_list(const QString& text, std::int64_t nreal) {
    std::vector<std::int64_t> out;
    for (const QString& part0 : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString part = part0.trimmed();
        bool ok1 = false, ok2 = false;
        const qsizetype dash = part.indexOf(QLatin1Char('-'));
        long long a = 0, b = 0;
        if (dash > 0) {
            a = part.left(dash).trimmed().toLongLong(&ok1);
            b = part.mid(dash + 1).trimmed().toLongLong(&ok2);
        } else {
            a = b = part.toLongLong(&ok1);
            ok2 = ok1;
        }
        if (!ok1 || !ok2 || a < 1 || b < a || b > nreal) return {};
        for (long long i = a; i <= b; ++i)
            if (std::find(out.begin(), out.end(), i - 1) == out.end()) out.push_back(i - 1);
    }
    return out;
}

struct ReproductionPanel::Job {
    std::shared_ptr<const ObjectValue> stack_value;
    std::shared_ptr<const Dataset> data;
    std::optional<ExperimentalVariogram> data_ev;
    bool computed_data_ev = false;   // data_ev computed by the panel (not a chosen object)
    // Leftovers: the data variogram along the grid axes is computed on the worker.
    std::vector<std::unique_ptr<engines::IExperimentalEngine>> data_engines;
    std::string data_variable;
    int data_nlags = 0;
    engines::reproduction::CheckInputs in;
    std::vector<Dependency> deps;
    QString name;
    JobContext ctx;
    std::optional<Result<ReproductionCheck>> result;
};

ReproductionPanel::ReproductionPanel(Session* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("reproductionPanel"));
    auto* layout = new QHBoxLayout(this);
    auto* split = new QSplitter(Qt::Horizontal, this);
    layout->addWidget(split);

    auto* setup = new QWidget(split);
    auto* sl = new QVBoxLayout(setup);
    auto* box = new QGroupBox(tr("Realizations and data"), setup);
    auto* f = new QFormLayout(box);
    stack_box_ = new QComboBox(box);
    stack_box_->setObjectName(QStringLiteral("stackBox"));
    count_spin_ = new QSpinBox(box);
    count_spin_->setObjectName(QStringLiteral("countSpin"));
    count_spin_->setRange(0, 1000000);
    count_spin_->setSpecialValueText(tr("all"));
    list_edit_ = new QLineEdit(box);
    list_edit_->setObjectName(QStringLiteral("realizationList"));
    list_edit_->setPlaceholderText(tr("e.g. 1-10, 15 (overrides the count)"));
    dataset_box_ = new QComboBox(box);
    dataset_box_->setObjectName(QStringLiteral("datasetBox"));
    variable_box_ = new QComboBox(box);
    variable_box_->setObjectName(QStringLiteral("variableBox"));
    weight_box_ = new QComboBox(box);
    weight_box_->setObjectName(QStringLiteral("weightBox"));
    ev_box_ = new QComboBox(box);
    ev_box_->setObjectName(QStringLiteral("variogramBox"));
    model_box_ = new QComboBox(box);
    model_box_->setObjectName(QStringLiteral("modelBox"));
    lags_spin_ = new QSpinBox(box);
    lags_spin_->setObjectName(QStringLiteral("lagsSpin"));
    lags_spin_->setRange(1, 500);
    lags_spin_->setValue(10);
    f->addRow(tr("Realization stack"), stack_box_);
    f->addRow(tr("Realizations (first N)"), count_spin_);
    f->addRow(tr("Realization list"), list_edit_);
    f->addRow(tr("Dataset"), dataset_box_);
    f->addRow(tr("Variable"), variable_box_);
    f->addRow(tr("Declustering weights"), weight_box_);
    f->addRow(tr("Data variogram"), ev_box_);
    f->addRow(tr("Lags (computed variogram)"), lags_spin_);
    f->addRow(tr("Model"), model_box_);
    sl->addWidget(box);
    run_button_ = new QPushButton(tr("Check reproduction"), setup);
    run_button_->setObjectName(QStringLiteral("runButton"));
    sl->addWidget(run_button_);
    cancel_button_ = new QPushButton(tr("Cancel"), setup);
    cancel_button_->setObjectName(QStringLiteral("cancelButton"));
    cancel_button_->setEnabled(false);
    sl->addWidget(cancel_button_);
    status_ = new QLabel(setup);
    status_->setObjectName(QStringLiteral("statusLabel"));
    status_->setWordWrap(true);
    sl->addWidget(status_);
    stats_view_ = new QTextBrowser(setup);
    stats_view_->setObjectName(QStringLiteral("statsView"));
    sl->addWidget(stats_view_, 1);

    auto* results = new QWidget(split);
    auto* rl = new QVBoxLayout(results);
    curve_box_ = new QComboBox(results);
    curve_box_->setObjectName(QStringLiteral("curveBox"));
    rl->addWidget(curve_box_);
    vario_chart_ = new VariogramChartView(results);
    rl->addWidget(vario_chart_, 1);
    hist_chart_ = new QChartView(results);
    hist_chart_->setObjectName(QStringLiteral("histogramChart"));
    hist_chart_->setRenderHint(QPainter::Antialiasing);
    rl->addWidget(hist_chart_, 1);
    split->setStretchFactor(1, 2);

    connect(run_button_, &QPushButton::clicked, this, [this] { run(); });
    connect(cancel_button_, &QPushButton::clicked, this, &ReproductionPanel::cancel);
    connect(stack_box_, &QComboBox::currentIndexChanged, this, [this] { if (!reloading_) onStackChanged(); });
    connect(dataset_box_, &QComboBox::currentIndexChanged, this, [this] { if (!reloading_) onDatasetChanged(); });
    connect(curve_box_, &QComboBox::currentIndexChanged, this, [this] { redraw(); });
    connect(session_->events(), &ProjectEvents::changed, this, [this](const QList<ChangeEvent>& ev) {
        bool structural = false;
        for (const auto& e : ev)
            structural = structural || e.change == ChangeKind::Added || e.change == ChangeKind::Removed;
        if (structural && !isRunning()) reloadChoices();
    });
    connect(session_->events(), &ProjectEvents::settingsChanged, this, [this] {
        // Review UI L4: show the check again with the angles in the new convention.
        if (!shown_ || !check_id_) return;
        const int cur = curve_box_->currentIndex();
        if (showCheck(*check_id_) && cur >= 0 && cur < curve_box_->count()) curve_box_->setCurrentIndex(cur);
    });
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] {
        if (thread_) {
            job_->ctx.request_cancel();
            thread_->wait();
            delete thread_;
            thread_ = nullptr;
            job_.reset();
            // N-62: onCommit() will not run for the killed job, so re-enable here.
            run_button_->setEnabled(true);
            cancel_button_->setEnabled(false);
            emit checkFinished(ObjectId{}, false);
        }
        check_id_.reset();
        shown_.reset();
        shown_model_.reset();
        stats_ = {};
    });
    connect(session_, &Session::projectReplaced, this, [this] {
        reloadChoices();
        redraw();
    });
    reloadChoices();
}

ReproductionPanel::~ReproductionPanel() {
    if (thread_) {
        job_->ctx.request_cancel();
        thread_->wait();
        delete thread_;
    }
}

void ReproductionPanel::reloadChoices() {
    const Project& p = session_->project();
    const auto keep_s = current_id(stack_box_), keep_d = current_id(dataset_box_), keep_e = current_id(ev_box_),
               keep_m = current_id(model_box_);
    const QString keep_v = variable_box_->currentText(), keep_w = weight_box_->currentText();
    reloading_ = true;
    auto fill = [&](QComboBox* b, ObjectKind kind, const QString& none) {
        b->clear();
        if (!none.isEmpty()) b->addItem(none, QString());
        for (ObjectId id : p.list(kind)) b->addItem(qstr(p.name_of(id)), idString(id));
    };
    fill(stack_box_, ObjectKind::GridStack, {});
    fill(dataset_box_, ObjectKind::Dataset, {});
    fill(ev_box_, ObjectKind::ExperimentalVariogram, tr("compute along the grid axes"));
    fill(model_box_, ObjectKind::VariogramModel, tr("none"));
    const ActiveSelection& a = p.active();
    if (!(keep_s && select_id(stack_box_, *keep_s)) && stack_box_->count() > 0)
        stack_box_->setCurrentIndex(stack_box_->count() - 1);
    if (!(keep_d && select_id(dataset_box_, *keep_d)) && !(a.dataset && select_id(dataset_box_, a.dataset->id)) &&
        dataset_box_->count() > 0)
        dataset_box_->setCurrentIndex(0);
    if (keep_e) select_id(ev_box_, *keep_e);
    if (!(keep_m && select_id(model_box_, *keep_m)) && a.model) select_id(model_box_, a.model->id);
    reloading_ = false;
    onDatasetChanged();
    if (!keep_v.isEmpty()) setVariable(keep_v);
    if (!keep_w.isEmpty()) weight_box_->setCurrentIndex(std::max(0, weight_box_->findText(keep_w)));
    onStackChanged();
}

void ReproductionPanel::onStackChanged() {
    const auto id = current_id(stack_box_);
    const GridStack* st = id ? session_->project().get(Ref<GridStack>{*id}) : nullptr;
    count_spin_->setMaximum(st ? static_cast<int>(st->realizations()) : 0);
}

void ReproductionPanel::onDatasetChanged() {
    const Project& p = session_->project();
    variable_box_->clear();
    weight_box_->clear();
    weight_box_->addItem(tr("none"));
    const auto id = current_id(dataset_box_);
    const Dataset* ds = id ? p.get(Ref<Dataset>{*id}) : nullptr;
    if (!ds) return;
    auto vars = ds->roles.find(ColumnRole::Variable);
    std::vector<std::size_t> order;
    if (vars != ds->roles.end()) order = vars->second;
    for (std::size_t i = 0; i < ds->columns.size(); ++i)
        if (std::find(order.begin(), order.end(), i) == order.end()) order.push_back(i);
    for (std::size_t i : order)
        if (i < ds->columns.size()) variable_box_->addItem(qstr(ds->columns[i].name));
    for (const auto& w : ds->weights) weight_box_->addItem(qstr(w.name));
    if (p.active().dataset && p.active().dataset->id == *id) {
        if (!p.active().variables.empty()) setVariable(qstr(p.active().variables.front()));
        if (p.active().weight_set) setWeightSet(qstr(*p.active().weight_set));
    }
}

bool ReproductionPanel::setStack(ObjectId id) {
    if (!select_id(stack_box_, id)) return false;
    onStackChanged();
    return true;
}
void ReproductionPanel::setRealizationCount(int n) { count_spin_->setValue(n); }
void ReproductionPanel::setRealizationList(const QString& text) { list_edit_->setText(text); }
bool ReproductionPanel::setDataset(ObjectId id) {
    if (!select_id(dataset_box_, id)) return false;
    onDatasetChanged();
    return true;
}
bool ReproductionPanel::setVariable(const QString& c) {
    const int i = variable_box_->findText(c);
    if (i < 0) return false;
    variable_box_->setCurrentIndex(i);
    return true;
}
bool ReproductionPanel::setWeightSet(const QString& name) {
    if (name.isEmpty()) {
        weight_box_->setCurrentIndex(0);
        return true;
    }
    const int i = weight_box_->findText(name);
    if (i <= 0) return false;
    weight_box_->setCurrentIndex(i);
    return true;
}
bool ReproductionPanel::setDataVariogram(std::optional<ObjectId> id) {
    if (!id) {
        ev_box_->setCurrentIndex(0);
        return true;
    }
    return select_id(ev_box_, *id);
}
bool ReproductionPanel::setModel(std::optional<ObjectId> id) {
    if (!id) {
        model_box_->setCurrentIndex(0);
        return true;
    }
    return select_id(model_box_, *id);
}
void ReproductionPanel::setLags(int n) { lags_spin_->setValue(n); }

std::vector<std::int64_t> ReproductionPanel::chosenRealizations() const {
    const auto id = current_id(stack_box_);
    const GridStack* st = id ? session_->project().get(Ref<GridStack>{*id}) : nullptr;
    if (!st) return {};
    if (!list_edit_->text().trimmed().isEmpty()) return parse_realization_list(list_edit_->text(), st->realizations());
    const std::int64_t n = count_spin_->value() > 0 ? std::min<std::int64_t>(count_spin_->value(), st->realizations())
                                                    : st->realizations();
    std::vector<std::int64_t> out;
    for (std::int64_t i = 0; i < n; ++i) out.push_back(i);
    return out;
}

bool ReproductionPanel::run() {
    if (thread_) {
        setStatus(tr("A check is running"));
        return false;
    }
    const Project& p = session_->project();
    const auto sid = current_id(stack_box_);
    auto job = std::make_unique<Job>();
    job->stack_value = sid ? p.snapshot(*sid) : nullptr;
    const GridStack* st = job->stack_value ? std::get_if<GridStack>(job->stack_value.get()) : nullptr;
    if (!st) {
        setStatus(tr("Choose a realization stack"));
        return false;
    }
    const auto reals = chosenRealizations();
    if (reals.empty()) {
        setStatus(tr("Choose at least one realization (list: 1-based numbers up to %1)").arg(st->realizations()));
        return false;
    }
    job->deps.push_back(session_->dependencyOn(*sid));
    const auto did = current_id(dataset_box_);
    job->data = did ? p.snapshot(Ref<Dataset>{*did}) : nullptr;
    if (job->data) job->deps.push_back(session_->dependencyOn(*did));
    const auto eid = current_id(ev_box_);
    if (eid) {
        const auto* ev = p.get(Ref<ExperimentalVariogram>{*eid});
        if (!ev) {
            setStatus(tr("The data variogram is missing"));
            return false;
        }
        job->data_ev = drop_zero_lags(*ev);
        job->deps.push_back(session_->dependencyOn(*eid));
    } else if (job->data && !variable_box_->currentText().isEmpty()) {
        job->data_engines = data_variogram_engines(session_->services());
        if (job->data_engines.empty()) {
            setStatus(tr("Data variogram: no experimental variogram engine is available"));
            return false;
        }
        job->data_variable = stdstr(variable_box_->currentText());
        job->data_nlags = lags_spin_->value();
        job->computed_data_ev = true;
    }
    if (const auto mid = current_id(model_box_)) job->deps.push_back(session_->dependencyOn(*mid));

    auto& in = job->in;
    in.stack = st;
    in.realizations = reals;
    in.data = job->data.get();
    in.variable = job->data ? stdstr(variable_box_->currentText()) : std::string{};
    if (weight_box_->currentIndex() > 0) in.weight_set = stdstr(weight_box_->currentText());
    in.data_variogram = job->data_ev ? &*job->data_ev : nullptr;
    in.gridded.nlags = lags_spin_->value();
    in.gridded.variable = in.variable.empty() ? std::string("value") : in.variable;
    job->name = tr("Reproduction: %1 (%2 realizations)").arg(stack_box_->currentText()).arg(reals.size());
    job_ = std::move(job);
    Job* j = job_.get();
    j->in.data_variogram = j->data_ev ? &*j->data_ev : nullptr;   // after the move
    thread_ = QThread::create([j] {
        if (!j->data_engines.empty()) {
            auto ev = data_variogram_along_grid(j->data_engines, *j->data, j->in.stack->def(), j->data_variable,
                                                j->data_nlags, j->ctx);
            if (!ev) {
                Error e = ev.error();
                if (e.code != ErrorCode::Cancelled) e.message = "data variogram: " + e.message;
                j->result = e;
                return;
            }
            j->data_ev = std::move(*ev);
            j->in.data_variogram = &*j->data_ev;
        }
        j->result = engines::reproduction::build_check(j->in, j->ctx);
    });
    connect(thread_, &QThread::finished, this, [this] { onCommit(); }, Qt::QueuedConnection);
    thread_->start();
    run_button_->setEnabled(false);
    cancel_button_->setEnabled(true);
    setStatus(j->data_engines.empty()
                  ? tr("Computing gridded variograms of %1 realizations…").arg(reals.size())
                  : tr("Computing the data variogram and gridded variograms of %1 realizations…").arg(reals.size()));
    return true;
}

void ReproductionPanel::cancel() {
    if (job_) job_->ctx.request_cancel();
    cancel_button_->setEnabled(false);
}

bool ReproductionPanel::waitForFinished(int timeout_ms) {
    if (!thread_) return true;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &ReproductionPanel::checkFinished, &loop, &QEventLoop::quit);
    timer.start(timeout_ms);
    loop.exec();
    return thread_ == nullptr;
}

void ReproductionPanel::onCommit() {
    if (!thread_ || !job_) return;
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    std::unique_ptr<Job> job = std::move(job_);
    run_button_->setEnabled(true);
    cancel_button_->setEnabled(false);
    if (job->ctx.is_cancelled()) {   // a result that finished anyway is discarded
        setStatus(tr("Cancelled; nothing was added."));
        emit checkFinished(ObjectId{}, false);
        return;
    }
    if (!job->result || !*job->result) {
        setStatus(job->result ? tr("Failed: %1").arg(formatError(job->result->error())) : tr("Failed"));
        emit checkFinished(ObjectId{}, false);
        return;
    }
    // Services L4: say which engine computed the data variogram (when the panel computed it).
    QString engineNote;
    if (job->data_ev && job->computed_data_ev)
        if (const auto e = app::engine_service_id(job->data_ev->engine); !e.empty())
            engineNote = tr(" (data variogram: %1)").arg(qstr(e));
    auto id = session_->addObject(ObjectValue{std::move(job->result->value())}, job->name, job->deps);
    if (!id) {
        setStatus(tr("Could not add the check: %1").arg(session_->lastError()));
        emit checkFinished(ObjectId{}, false);
        return;
    }
    showCheck(*id);
    setStatus(tr("Added %1").arg(job->name) + engineNote);
    emit checkFinished(*id, true);
}

bool ReproductionPanel::showCheck(ObjectId id) {
    const Project& p = session_->project();
    shown_ = p.snapshot(Ref<ReproductionCheck>{id});
    if (!shown_) return false;
    check_id_ = id;
    shown_model_.reset();
    for (const auto& d : p.dependencies_of(id))
        if (const auto* m = p.get(Ref<VariogramModel>{d.id})) shown_model_ = *m;
    stats_ = engines::reproduction::summarize(*shown_, shown_model_ ? &*shown_model_ : nullptr);
    {
        const QSignalBlocker block(curve_box_);
        curve_box_->clear();
        for (const auto& c : shown_->data_variogram.curves) curve_box_->addItem(curve_label(c, showsAzimuths(p)));
    }
    // Stats table.
    QString html = QStringLiteral("<b>%1</b><br/>%2 realizations<br/>").arg(qstr(p.name_of(id)).toHtmlEscaped()).arg(stats_.realizations);
    html += QStringLiteral("<table border=1 cellspacing=0 cellpadding=2><tr><th>curve</th><th>lags</th><th>data in P05–P95</th>"
                           "<th>|P50−data|/sill</th><th>RMS(P50−model)/sill</th></tr>");
    const auto& data_curves = shown_->data_variogram.curves;
    for (std::size_t i = 0; i < stats_.curves.size(); ++i) {
        const auto& c = stats_.curves[i];
        // Review UI L4: the summary's label is a GSLIB azimuth; show the Project's convention.
        const QString label = i < data_curves.size() && stats_.curves.size() == data_curves.size()
                                  ? curve_label(data_curves[i], showsAzimuths(p))
                                  : qstr(c.label);
        html += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td></tr>")
                    .arg(label)
                    .arg(c.lags)
                    .arg(fmt(c.inside_fraction))
                    .arg(fmt(c.mean_abs_rel_dev))
                    .arg(fmt(c.model_rms));
    }
    html += QStringLiteral("</table><br/>Histogram: data quantiles inside the realization P05–P95: %1; "
                           "max |median − data| / (q95 − q05): %2; median data %3, realizations %4")
                .arg(fmt(stats_.hist_inside_fraction))
                .arg(fmt(stats_.hist_max_abs_dev))
                .arg(fmt(stats_.data_median, 5))
                .arg(fmt(stats_.realization_median, 5));
    stats_view_->setHtml(html);
    redraw();
    return true;
}

void ReproductionPanel::redraw() {
    if (!shown_) {
        vario_chart_->setVariogramSeries(tr("Variogram reproduction"), {});
        QChart* old = hist_chart_->chart();
        hist_chart_->setChart(new QChart());
        delete old;
        return;
    }
    const auto& chk = *shown_;
    const int c = std::max(0, curve_box_->currentIndex());
    QVector<VariogramChartView::Series> series;
    if (c < static_cast<int>(chk.data_variogram.curves.size())) {
        const auto& dc = chk.data_variogram.curves[static_cast<std::size_t>(c)];
        VariogramChartView::Series pts{tr("data"), {}, false};
        VariogramChartView::Series s05{tr("P05"), {}, true}, s50{tr("P50"), {}, true}, s95{tr("P95"), {}, true};
        double hmax = 0;
        for (std::size_t l = 0; l < dc.lags.size(); ++l) {
            const auto& b = dc.lags[l];
            const double h = b.pairs > 0 && b.mean_distance > 0 ? b.mean_distance : b.lag_center;
            hmax = std::max(hmax, h);
            if (b.pairs > 0 && std::isfinite(b.value)) pts.points.append({h, b.value});
            auto add = [&](VariogramChartView::Series& s, const std::vector<std::vector<double>>& env) {
                if (static_cast<std::size_t>(c) < env.size() && l < env[static_cast<std::size_t>(c)].size() &&
                    std::isfinite(env[static_cast<std::size_t>(c)][l]))
                    s.points.append({h, env[static_cast<std::size_t>(c)][l]});
            };
            add(s05, chk.p05);
            add(s50, chk.p50);
            add(s95, chk.p95);
        }
        series << pts << s05 << s50 << s95;
        if (shown_model_ && hmax > 0) {
            VariogramChartView::Series m{tr("model"), {}, true};
            const double a = dc.dir.azimuth * std::numbers::pi / 180.0, d = dc.dir.dip * std::numbers::pi / 180.0;
            for (int k = 0; k <= 60; ++k) {
                const double h = hmax * k / 60.0;
                m.points.append({h, shown_model_->gamma(h * std::sin(a) * std::cos(d), h * std::cos(a) * std::cos(d),
                                                        h * std::sin(d))});
            }
            series << m;
        }
        vario_chart_->setVariogramSeries(tr("Variogram reproduction — %1").arg(curve_label(dc, showsAzimuths(session_->project()))), series);
    }

    // Histogram reproduction: cumulative distributions.
    auto* chart = new QChart();
    chart->setTitle(tr("Histogram reproduction (cumulative distribution)"));
    const auto& lv = chk.quantile_levels;
    auto* q05 = new QLineSeries();
    auto* q50 = new QLineSeries();
    auto* q95 = new QLineSeries();
    q05->setName(tr("realizations P05"));
    q50->setName(tr("realizations P50"));
    q95->setName(tr("realizations P95"));
    std::vector<double> col;
    for (std::size_t k = 0; k < lv.size(); ++k) {
        col.clear();
        for (const auto& rq : chk.realization_quantiles)
            if (k < rq.size() && std::isfinite(rq[k])) col.push_back(rq[k]);
        if (col.empty()) continue;
        std::sort(col.begin(), col.end());
        q05->append(engines::gridded::sorted_quantile(col, 0.05), lv[k]);
        q50->append(engines::gridded::sorted_quantile(col, 0.5), lv[k]);
        q95->append(engines::gridded::sorted_quantile(col, 0.95), lv[k]);
    }
    chart->addSeries(q05);
    chart->addSeries(q50);
    chart->addSeries(q95);
    if (!chk.data_quantiles.empty()) {
        auto* dq = new QScatterSeries();
        dq->setName(tr("data (declustered)"));
        dq->setMarkerSize(7);
        for (std::size_t k = 0; k < lv.size() && k < chk.data_quantiles.size(); ++k)
            if (std::isfinite(chk.data_quantiles[k])) dq->append(chk.data_quantiles[k], lv[k]);
        chart->addSeries(dq);
    }
    chart->createDefaultAxes();
    QChart* old = hist_chart_->chart();
    hist_chart_->setChart(chart);
    delete old;
}

QString ReproductionPanel::statusText() const { return status_->text(); }
QString ReproductionPanel::statsText() const { return stats_view_->toPlainText(); }
void ReproductionPanel::setStatus(const QString& t) { status_->setText(t); }

}  // namespace gw::ui::checks
