#include "sim/sim_runner.hpp"

#include "gw/app/native_ops.hpp"
#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#if GW_UI_HAVE_ESTIM
#include "gw/estim/sim.hpp"
#endif

#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>

#include <cmath>
#include <filesystem>
#include <functional>

namespace gw::ui::sim {

namespace {

// Fix round B: the parameters / bindings of gwb simulate and re-run (gw_app).
app::SimJob job_of(const SimRequest& r) {
    app::SimJob j;
    j.dataset = r.dataset;
    j.grid = r.grid;
    j.model = r.model;
    j.indicator_models = r.indicator_models;
    j.transform = r.transform;
    j.variable = r.variable;
    j.service = r.service;
    j.params = r.params;
    return j;
}

const char* postsim_name(PostsimOutput o) {
    switch (o) {
        case PostsimOutput::EtypeVariance: return "etype";
        case PostsimOutput::Probability: return "probability";
        case PostsimOutput::Quantile: return "quantile";
        case PostsimOutput::Interval: return "interval";
    }
    return "?";
}

}  // namespace

struct NativeSimRunner::Job {
    ObjectId run;
    QString output_name;
    std::optional<ObjectId> replace;   // re-run: object updated in place
    std::vector<Dependency> deps;
    JobContext ctx;
    // Work done on the thread; returns the output object (or an error).
    std::function<Result<ObjectValue>(JobContext&)> compute;
    std::function<std::vector<std::string>()> notes_of;
    std::function<std::optional<engines::BackendRun>()> backend_of;
    std::optional<engines::BackendRun> backend;
    std::optional<Result<ObjectValue>> result;
    std::vector<std::string> notes;
    double seconds = 0;
    QString summary;   // "<service>: …" prefix for the log tail
    // Keep-alive of snapshots / the service used by compute.
    std::shared_ptr<const Dataset> data;
    std::shared_ptr<const VariogramModel> model;
    std::shared_ptr<const IndicatorModelSet> indicators;
    std::shared_ptr<const TransformTable> transform;
    std::shared_ptr<const GridDef> grid;
    std::shared_ptr<const GridStack> stack;
    std::shared_ptr<engines::ISimulator> simulator;
    // A simulation (fix/leftovers item 4): the gw_app steps; no record until the commit.
    std::optional<app::SimSnapshot> sim;
    app::SimOutput sim_out;
};

NativeSimRunner::NativeSimRunner(Session* session, QObject* parent) : QObject(parent), session_(session) {
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] { abandon(); });
}

NativeSimRunner::~NativeSimRunner() {
    if (thread_) {
        job_->ctx.request_cancel();
        thread_->wait();
        delete thread_;
        thread_ = nullptr;
        if (job_ && job_->sim) app::discard_simulation(session_->project(), *job_->sim);
    }
}

bool NativeSimRunner::postsimAvailable() noexcept {
#if GW_UI_HAVE_ESTIM
    return true;
#else
    return false;
#endif
}

bool NativeSimRunner::start(const SimRequest& request) {
    last_error_.clear();
    if (thread_) {
        last_error_ = tr("A simulation or postsim run is in progress");
        return false;
    }
    Project& project = session_->project();
    SimRequest req = request;
    if (req.params.realizations < 1) {
        last_error_ = tr("At least one realization is needed");
        return false;
    }
    {
        const auto data = project.snapshot(Ref<Dataset>{req.dataset});
        if (data && req.params.weight_set && !data->weight_set(*req.params.weight_set)) {
            last_error_ = tr("The dataset has no weight set %1").arg(qstr(*req.params.weight_set));
            return false;
        }
    }
    app::SimJob sj = job_of(req);
    sj.output_name = req.output_name.isEmpty()
                         ? stdstr(QStringLiteral("%1 %2 ×%3").arg(qstr(req.variable), qstr(req.service)).arg(req.params.realizations))
                         : stdstr(req.output_name);
    auto snap = app::snapshot_simulation(project, session_->services(), sj, req.replace);
    if (!snap) {
        last_error_ = qstr(snap.error().message);
        return false;
    }
    // Fix round B: the Project's seed mode (fixed seed or the seed sequence),
    // drawn once the request is valid.
    if (req.project_seed) {
        snap->job.params.seed = project.draw_seed();
        snap->parameters = app::sim_parameters_json(snap->job);
    }
    auto job = std::make_unique<Job>();
    job->sim = std::move(*snap);
    job->summary = qstr(req.service);
    Job* j = job.get();
    j->compute = [j](JobContext& ctx) -> Result<ObjectValue> {
        j->sim_out = app::compute_simulation(*j->sim, ctx);
        return ObjectValue{GridDef{}};   // unused: the commit reads sim_out
    };
    j->notes_of = [j] { return j->sim_out.service_notes; };
    return launch(std::move(job)).has_value();
}

std::optional<ObjectId> NativeSimRunner::startPostsim(const PostsimRequest& request) {
    last_error_.clear();
    if (thread_) {
        last_error_ = tr("A simulation or postsim run is in progress");
        return std::nullopt;
    }
#if !GW_UI_HAVE_ESTIM
    (void)request;
    last_error_ = tr("postsim is not available in this build");
    return std::nullopt;
#else
    Project& project = session_->project();
    auto job = std::make_unique<Job>();
    job->stack = project.snapshot(Ref<GridStack>{request.stack});
    if (!job->stack) {
        last_error_ = tr("Choose a realization stack");
        return std::nullopt;
    }
    job->deps = {session_->dependencyOn(request.stack)};
    RunRecord rec;
    rec.operation = kPostsimOperation;
    rec.backend = RunRecord::Backend::Native;
    rec.backend_version = "geostat-workbench native";
    rec.parameters = {{"output", postsim_name(request.output)},
                      {"param", request.param},
                      {"tmin", request.tmin},
                      {"tmax", request.tmax}};
    rec.bindings["stack"] = {{"role", "grid_stack"},
                             {"source", request.stack.to_string()},
                             {"rev", project.revision_of(request.stack)},
                             {"overridden", false},
                             {"notes", nlohmann::json::array()}};
    job->run = project.begin_run(std::move(rec));
    const QString base = qstr(project.name_of(request.stack));
    QString what;
    switch (request.output) {
        case PostsimOutput::EtypeVariance: what = tr("E-type"); break;
        case PostsimOutput::Probability: what = tr("P[z > %1]").arg(request.param); break;
        case PostsimOutput::Quantile: what = tr("quantile %1").arg(request.param); break;
        case PostsimOutput::Interval: what = tr("%1 interval").arg(request.param); break;
    }
    job->output_name = request.output_name.isEmpty() ? QStringLiteral("%1 %2").arg(base, what) : request.output_name;
    job->summary = QString::fromLatin1(kPostsimOperation);
    job->replace = request.replace;
    estim::PostsimParams pp;
    pp.output = static_cast<estim::PostsimParams::Output>(static_cast<int>(request.output));
    pp.param = request.param;
    pp.tmin = request.tmin;
    pp.tmax = request.tmax;
    Job* j = job.get();
    j->compute = [j, pp](JobContext& ctx) -> Result<ObjectValue> {
        auto g = estim::postsim(*j->stack, pp, ctx);
        if (!g) return g.error();
        return ObjectValue{std::move(*g)};
    };
    j->notes_of = [] { return std::vector<std::string>{}; };
    return launch(std::move(job));
#endif
}

std::optional<ObjectId> NativeSimRunner::launch(std::unique_ptr<Job> job) {
    last_run_ = job->sim ? std::nullopt : std::optional<ObjectId>(job->run);
    last_output_.reset();
    job_ = std::move(job);
    Job* j = job_.get();
    j->ctx.set_progress_callback([this](double f, std::string_view) {
        QMetaObject::invokeMethod(this, [this, f] { emit progress(f); }, Qt::QueuedConnection);
    });
    thread_ = QThread::create([j] {
        QElapsedTimer t;
        t.start();
        j->result = j->compute(j->ctx);
        j->notes = j->notes_of();
        if (j->backend_of) j->backend = j->backend_of();
        j->seconds = static_cast<double>(t.elapsed()) / 1000.0;
    });
    connect(thread_, &QThread::finished, this, [this] { commit(); }, Qt::QueuedConnection);
    emit started(j->run);
    thread_->start();
    return j->run;
}

void NativeSimRunner::cancel() {
    if (job_) job_->ctx.request_cancel();
}

bool NativeSimRunner::waitForFinished(int timeout_ms) {
    if (!thread_) return true;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &NativeSimRunner::finished, &loop, &QEventLoop::quit);
    timer.start(timeout_ms);
    loop.exec();
    return thread_ == nullptr;
}

void NativeSimRunner::commit() {
    if (!thread_ || !job_) return;
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    std::unique_ptr<Job> job = std::move(job_);
    Project& project = session_->project();
    if (job->sim) {
        // fix/leftovers item 4: begin_staged_run + add/replace + finish_run, or nothing.
        last_notes_.clear();
        for (const auto& n : job->sim_out.service_notes) last_notes_ << qstr(n);
        Session* s = session_;
        const app::NativeRun r = app::commit_simulation(
            project, *job->sim, std::move(job->sim_out), [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
                if (s->execute(std::move(c))) return {};
                return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
            });
        last_run_ = r.run;
        if (r.ok && !r.outputs.empty()) {
            last_output_ = r.outputs.front();
        } else {
            last_error_ = qstr(r.message);
        }
        emit finished(r.run.value_or(ObjectId{}), r.ok);
        return;
    }
    Project::RunCompletion done;
    done.notes = job->notes;
    last_notes_.clear();
    for (const auto& n : job->notes) last_notes_ << qstr(n);
    if (job->backend) {
        done.par_text = job->backend->par_text;
        done.backend_values = job->backend->values;
        if (!job->backend->backend_version.empty()) done.backend_version = job->backend->backend_version;
        done.exit_code = job->backend->exit_code;
    }
    bool ok = false;
    if (!job->result || !*job->result) {
        const Error e = job->result ? job->result->error() : make_error(ErrorCode::InvalidArgument, "no result");
        done.state = e.code == ErrorCode::Cancelled ? RunRecord::State::Cancelled : RunRecord::State::Failed;
        done.log_tail = e.message + (e.detail.empty() ? std::string{} : " (" + e.detail + ")");
        last_error_ = qstr(done.log_tail);
    } else {
        ObjectValue value = std::move(job->result->value());
        QString what;
        if (const auto* st = std::get_if<GridStack>(&value))
            what = tr("%1 realizations of %2 nodes").arg(st->realizations()).arg(st->def().cell_count());
        else if (const auto* g = std::get_if<Grid>(&value))
            what = tr("%1 bands of %2 nodes").arg(g->bands.size()).arg(g->def.cell_count());
        std::optional<ObjectId> id;
        const auto old = project.info(job->replace.value_or(ObjectId{}));
        if (job->replace && old && old->kind == kind_of(value)) {
            if (session_->execute(replace_object(project, *job->replace, std::move(value), job->deps))) id = *job->replace;
        } else {
            id = session_->addObject(std::move(value), job->output_name, job->deps);
        }
        if (!id) {
            done.state = RunRecord::State::Failed;
            done.log_tail = "could not add the result: " + stdstr(session_->lastError());
            last_error_ = session_->lastError();
        } else {
            ok = true;
            last_output_ = *id;
            done.outputs = {*id};
            done.log_tail = stdstr(QStringLiteral("%1: %2 in %3 s").arg(job->summary, what).arg(job->seconds, 0, 'f', 2));
        }
    }
    if (auto r = project.finish_run(job->run, std::move(done)); !r) last_error_ = qstr(r.error().message);
    emit finished(job->run, ok);
}

void NativeSimRunner::abandon() {
    if (!thread_ || !job_) return;
    job_->ctx.request_cancel();
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    std::unique_ptr<Job> job = std::move(job_);
    if (job->sim) {
        // No record was begun: the staging directory goes, nothing is recorded.
        app::discard_simulation(session_->project(), *job->sim);
        last_run_.reset();
        emit finished(ObjectId{}, false);
        return;
    }
    Project::RunCompletion done;
    done.state = RunRecord::State::Cancelled;
    done.log_tail = "cancelled: the project was replaced";
    (void)session_->project().finish_run(job->run, std::move(done));
    emit finished(job->run, false);
}

}  // namespace gw::ui::sim
