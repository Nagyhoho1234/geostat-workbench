#include "rerun/rerun_tools.hpp"

#include "checks/analysis_tools.hpp"
#include "krige/krige_runner.hpp"
#include "sim/sim_runner.hpp"
#include "toolbox/gslib_toolbox_services.hpp"
#include "toolbox/toolbox_page.hpp"

#include "gw/gslib/rerun.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/project_tree.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QAction>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMenu>
#include <QMenuBar>

namespace gw::ui::rerun {

namespace {

QString short_id(ObjectId id) { return qstr(id.to_string()).left(8); }

}  // namespace

RerunTools* RerunTools::of(MainWindow* window) {
    return window ? window->findChild<RerunTools*>(QStringLiteral("rerunTools"), Qt::FindDirectChildrenOnly) : nullptr;
}

RerunTools* RerunTools::install(MainWindow* window) {
    if (auto* existing = of(window)) return existing;
    return new RerunTools(window);
}

RerunTools::RerunTools(MainWindow* window) : QObject(window), window_(window) {
    setObjectName(QStringLiteral("rerunTools"));
    Session* s = window_->session();
    krige_ = new krige::NativeKrigeRunner(s, this);
    sim_ = new sim::NativeSimRunner(s, this);
    connect(krige_, &krige::NativeKrigeRunner::finished, this, [this](ObjectId run, bool ok) {
        // Review M7: run is null when no record was written (project replaced).
        if (current_) done(*current_, run.is_null() ? std::nullopt : std::optional(run), ok,
                           ok ? QString() : krige_->lastError());
    });
    connect(sim_, &sim::NativeSimRunner::finished, this, [this](ObjectId run, bool ok) {
        // fix/leftovers item 4: run is null when a failed or cancelled simulation recorded nothing.
        if (current_) done(*current_, run.is_null() ? std::nullopt : std::optional(run), ok,
                           ok ? QString() : sim_->lastError());
    });

    all_act_ = new QAction(tr("Re-run all &stale"), this);
    all_act_->setObjectName(QStringLiteral("rerunAllStaleAction"));
    connect(all_act_, &QAction::triggered, this, [this] { rerunAllStale(); });
    if (auto* analysis = checks::AnalysisTools::of(window_); analysis && analysis->menu()) {
        QAction* before = nullptr;
        const auto acts = analysis->menu()->actions();
        for (int i = 0; i < acts.size(); ++i)
            if (acts[i] == analysis->postsimAction() && i + 1 < acts.size()) before = acts[i + 1];
        analysis->menu()->insertAction(before, all_act_);
        connect(analysis->menu(), &QMenu::aboutToShow, this, [this] { updateAllAction(); });
    } else {
        own_menu_ = new QMenu(tr("&Results"), window_);
        own_menu_->addAction(all_act_);
        window_->menuBar()->addMenu(own_menu_);
        connect(own_menu_, &QMenu::aboutToShow, this, [this] { updateAllAction(); });
    }
    window_->projectTree()->addContextMenuHook(
        [this](QMenu& menu, ObjectId id, ObjectKind kind) { addTreeEntries(menu, id, kind); });
    connect(s, &Session::projectAboutToBeReplaced, this, [this] { reset(); });
    updateAllAction();
}

RerunTools::~RerunTools() { shutdown(); }

void RerunTools::shutdown() {
    queue_.clear();
    current_.reset();
    busy_ = false;
    if (gslib_) {
        gslib_->disconnect(this);   // no done() -> window_/session use
        gslib_->abortAndWait();     // completes the record on the live project
        gslib_.reset();             // holds the Toolbox's binder by reference
    }
}

app::RerunPlan RerunTools::planFor(ObjectId object) const {
    Session* s = window_->session();
    return app::plan_rerun_for(s->project(), s->services(), object);
}

void RerunTools::updateAllAction() {
    const auto runs = app::stale_runs(window_->session()->project());
    all_act_->setEnabled(!runs.empty() && !isBusy());
    all_act_->setText(runs.empty() ? tr("Re-run all stale") : tr("Re-run all stale (%n run(s))", nullptr, static_cast<int>(runs.size())));
}

void RerunTools::addTreeEntries(QMenu& menu, ObjectId id, ObjectKind kind) {
    if (kind == ObjectKind::RunRecord || kind == ObjectKind::ParameterSet) return;
    const Project& p = window_->session()->project();
    if (!p.is_stale(id)) return;
    menu.setToolTipsVisible(true);
    const app::RerunPlan plan = planFor(id);
    QAction* a = menu.addAction(tr("Re-run"));
    a->setObjectName(QStringLiteral("rerunAction"));
    if (plan.supported) {
        a->setToolTip(tr("Repeat the %1 run %2 with its recorded parameters on the current inputs and replace this result")
                          .arg(qstr(plan.operation), short_id(*plan.run)));
        connect(a, &QAction::triggered, this, [this, id] { rerunObject(id); });
    } else {
        a->setEnabled(false);
        a->setToolTip(tr("Cannot re-run: %1").arg(qstr(plan.reason)));
    }
    if (isBusy()) a->setEnabled(false);
    updateAllAction();
    QAction* all = menu.addAction(all_act_->text());
    all->setObjectName(QStringLiteral("rerunAllAction"));
    all->setEnabled(all_act_->isEnabled());
    connect(all, &QAction::triggered, this, [this] { rerunAllStale(); });
}

bool RerunTools::rerunObject(ObjectId object) {
    last_error_.clear();
    const app::RerunPlan plan = planFor(object);
    if (!plan.supported) {
        last_error_ = tr("Cannot re-run: %1").arg(qstr(plan.reason));
        return false;
    }
    enqueue(*plan.run);
    return true;
}

int RerunTools::rerunAllStale() {
    last_error_.clear();
    Session* s = window_->session();
    int n = 0;
    QStringList skipped;
    for (ObjectId run : app::stale_runs(s->project())) {
        const auto plan = app::plan_rerun(s->project(), s->services(), run);
        if (!plan.supported) {
            skipped << tr("%1 run %2: %3").arg(qstr(plan.operation), short_id(run), qstr(plan.reason));
            continue;
        }
        if (std::find(queue_.begin(), queue_.end(), run) != queue_.end() || current_ == run) continue;
        enqueue(run);
        ++n;
    }
    if (!skipped.isEmpty()) {
        last_error_ = tr("Not re-run: %1").arg(skipped.join(QStringLiteral("; ")));
        s->reportMessage(last_error_);
    }
    return n;
}

void RerunTools::enqueue(ObjectId run) {
    queue_.push_back(run);
    if (!busy_) next();
}

void RerunTools::next() {
    if (busy_) return;
    if (queue_.empty()) {
        current_.reset();
        updateAllAction();
        emit idle();
        return;
    }
    const ObjectId run = queue_.front();
    queue_.pop_front();
    current_ = run;
    busy_ = true;
    (void)startOne(run);   // done() (now or when the runner finishes) schedules the next one
}

bool RerunTools::startOne(ObjectId run) {
    Session* s = window_->session();
    Project& p = s->project();
    const app::RerunPlan plan = app::plan_rerun(p, s->services(), run);
    if (!plan.supported) {
        done(run, std::nullopt, false, qstr(plan.reason));
        return false;
    }
    const RunRecord rec = *p.get(Ref<RunRecord>{run});
    const std::optional<ObjectId> old = plan.outputs.empty() ? std::nullopt : std::optional(plan.outputs.front());
    switch (plan.kind) {
        case app::RerunKind::NativeOperation: {
            JobContext ctx;
            auto r = app::rerun_native_operation(p, s->services(), run,
                                                 [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
                                                     if (s->execute(std::move(c))) return {};
                                                     return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
                                                 },
                                                 ctx);
            done(run, r.run, r.ok, qstr(r.message));
            return false;
        }
        case app::RerunKind::NativeKrige: {
            auto job = app::krige_job_from_run(rec);
            if (!job) break;
            krige::KrigeRequest req;
            req.dataset = job->dataset;
            req.variable = job->variable;
            req.model = job->model;
            req.grid = job->grid;
            req.service = job->service;
            req.params = job->params;
            req.drift = job->drift;   // services M10: re-read the drift source
            req.drift_band = job->drift_band;
            req.replace = old;
            if (krige_->start(req)) return true;
            done(run, std::nullopt, false, krige_->lastError());
            return false;
        }
        case app::RerunKind::NativeSimulation: {
            auto job = app::sim_job_from_run(rec);
            if (!job) break;
            sim::SimRequest req;
            req.dataset = job->dataset;
            req.variable = job->variable;
            req.model = job->model;
            req.indicator_models = job->indicator_models;
            req.transform = job->transform;
            req.grid = job->grid;
            req.service = job->service;
            req.params = job->params;
            req.project_seed = false;   // the recorded seed
            req.replace = old;
            if (sim_->start(req)) return true;
            done(run, std::nullopt, false, sim_->lastError());
            return false;
        }
        case app::RerunKind::NativePostsim: {
            auto job = app::postsim_job_from_run(rec);
            if (!job) break;
            sim::PostsimRequest req;
            req.stack = job->stack;
            req.output = static_cast<sim::PostsimOutput>(job->output);
            req.param = job->param;
            req.tmin = job->tmin;
            req.tmax = job->tmax;
            req.replace = old;
            if (sim_->startPostsim(req)) return true;
            done(run, std::nullopt, false, sim_->lastError());
            return false;
        }
        case app::RerunKind::Gslib: {
            ToolboxPage* tb = window_->toolbox();
            if (!tb) {
                done(run, std::nullopt, false, tr("the GSLIB Toolbox is not available"));
                return false;
            }
            auto op = gslib::find_operation(tb->binder().schemasDir(), rec.operation);
            if (!op) {
                done(run, std::nullopt, false, qstr(op.error().message));
                return false;
            }
            if (!gslib_) {
                gslib_ = std::make_unique<GslibRunner>(tb->binder(), tb->environment());
                connect(gslib_.get(), &IRunner::finished, this, [this](ObjectId new_run, RunRecord::State st) {
                    const bool ok = st == RunRecord::State::Succeeded;
                    QString msg;
                    if (!ok)
                        if (const auto* r = window_->session()->project().get(Ref<RunRecord>{new_run}))
                            msg = qstr(r->log_tail).trimmed().section(QLatin1Char('\n'), -1);
                    if (current_) done(*current_, new_run, ok, msg);
                });
            }
            auto prep = gslib::prepare_rerun(p, run, *op, gslib_->orchestrator());
            if (!prep) {
                QString msg = qstr(prep.error().message);
                if (auto hint = gslib::refusal_hint(detail_code(prep.error()), false); !hint.empty())
                    msg += QStringLiteral(" — ") + qstr(hint);
                done(run, std::nullopt, false, msg);
                return false;
            }
            auto started = gslib_->startPrepared(p, std::move(*prep));
            if (started) return true;
            done(run, std::nullopt, false, qstr(started.error().message));
            return false;
        }
        case app::RerunKind::None: break;
    }
    done(run, std::nullopt, false, tr("the run record cannot be read back"));
    return false;
}

void RerunTools::done(ObjectId run, std::optional<ObjectId> new_run, bool ok, const QString& message) {
    Session* s = window_->session();
    const RunRecord* rec = s->project().get(Ref<RunRecord>{run});
    const QString op = rec ? qstr(rec->operation) : short_id(run);
    const QString line = ok ? tr("Re-run of %1 (run %2) succeeded").arg(op, short_id(run))
                            : tr("Re-run of %1 (run %2) failed: %3").arg(op, short_id(run), message);
    log_ << line;
    if (ok) s->reportMessage(line);
    else {
        last_error_ = line;
        s->reportMessage(line);
    }
    busy_ = false;
    current_.reset();
    emit rerunFinished(run, new_run, ok);
    // Continue outside the runner's signal emission.
    QMetaObject::invokeMethod(this, [this] { next(); }, Qt::QueuedConnection);
}

bool RerunTools::waitForIdle(int timeout_ms) {
    QElapsedTimer t;
    t.start();
    while (isBusy()) {
        if (t.elapsed() > timeout_ms) return false;
        if (gslib_ && gslib_->isRunning()) {
            gslib_->waitForFinished(std::max(1, timeout_ms - static_cast<int>(t.elapsed())));
            continue;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QCoreApplication::processEvents();
    return true;
}

void RerunTools::reset() {
    queue_.clear();
    if (gslib_) gslib_->abortAndWait();
    busy_ = false;
    current_.reset();
}

}  // namespace gw::ui::rerun
