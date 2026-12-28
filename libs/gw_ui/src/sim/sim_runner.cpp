#include "sim/sim_runner.hpp"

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

const char* type_name(engines::KrigeParams::Type t) {
    return t == engines::KrigeParams::Type::Simple ? "simple" : "ordinary";
}

nlohmann::json tail_json(const TransformTable::Tail& t) { return {{"option", t.option}, {"param", t.param}}; }

nlohmann::json params_json(const SimRequest& r) {
    const auto& p = r.params;
    nlohmann::json j;
    j["variable"] = r.variable;
    j["method"] = p.method == engines::SimParams::Method::SequentialGaussian ? "sequential gaussian"
                                                                             : "sequential indicator";
    j["kriging_type"] = type_name(p.kriging.type);
    j["simple_mean"] = p.kriging.simple_mean;
    const auto& s = p.kriging.search;
    j["search"] = {{"radii", {s.radii[0], s.radii[1], s.radii[2]}},
                   {"angles", {s.angles[0], s.angles[1], s.angles[2]}},
                   {"min_data", s.min_data},
                   {"max_data", s.max_data},
                   {"max_per_octant", s.max_per_octant}};
    j["realizations"] = p.realizations;
    j["seed"] = p.seed;
    j["assign_data_to_nodes"] = p.assign_data_to_nodes;
    j["multiple_grid_levels"] = p.multiple_grid_levels;
    j["back_transform"] = p.back_transform;
    // contracts-v4 fields
    j["max_previous_nodes"] = p.max_previous_nodes;
    j["categorical"] = p.categorical;
    j["global_distribution"] = p.global_distribution;
    j["zmin"] = p.zmin ? nlohmann::json(*p.zmin) : nlohmann::json(nullptr);
    j["zmax"] = p.zmax ? nlohmann::json(*p.zmax) : nlohmann::json(nullptr);
    j["lower_tail"] = tail_json(p.lower_tail);
    j["middle_tail"] = tail_json(p.middle_tail);
    j["upper_tail"] = tail_json(p.upper_tail);
    j["weight_set"] = p.weight_set ? nlohmann::json(*p.weight_set) : nlohmann::json(nullptr);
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
    }
}

bool NativeSimRunner::postsimAvailable() noexcept {
#if GW_UI_HAVE_ESTIM
    return true;
#else
    return false;
#endif
}

std::optional<ObjectId> NativeSimRunner::start(const SimRequest& request) {
    last_error_.clear();
    if (thread_) {
        last_error_ = tr("A simulation or postsim run is in progress");
        return std::nullopt;
    }
    Project& project = session_->project();
    auto job = std::make_unique<Job>();
    SimRequest req = request;
    req.params.kriging.variable = req.variable;
    const bool sgs = req.params.method == engines::SimParams::Method::SequentialGaussian;
    job->data = project.snapshot(Ref<Dataset>{req.dataset});
    job->grid = project.snapshot(Ref<GridDef>{req.grid});
    if (req.model) job->model = project.snapshot(Ref<VariogramModel>{*req.model});
    if (req.indicator_models) job->indicators = project.snapshot(Ref<IndicatorModelSet>{*req.indicator_models});
    if (req.transform) job->transform = project.snapshot(Ref<TransformTable>{*req.transform});
    if (!job->data) last_error_ = tr("Choose a dataset");
    else if (!job->data->column(req.variable)) last_error_ = tr("The dataset has no column %1").arg(qstr(req.variable));
    else if (sgs && !job->model) last_error_ = tr("Choose a variogram model");
    else if (!sgs && !job->indicators) last_error_ = tr("Choose an indicator model set");
    else if (!job->grid) last_error_ = tr("Choose a grid definition");
    else if (req.transform && !job->transform) last_error_ = tr("The transform table is not in the project");
    else if (req.params.realizations < 1) last_error_ = tr("At least one realization is needed");
    else if (req.params.weight_set && !job->data->weight_set(*req.params.weight_set))
        last_error_ = tr("The dataset has no weight set %1").arg(qstr(*req.params.weight_set));
    if (!last_error_.isEmpty()) return std::nullopt;
    auto sim = session_->services().create<engines::ISimulator>(req.service);
    if (!sim) {
        last_error_ = tr("Simulator %1 is not available in this build").arg(qstr(req.service));
        return std::nullopt;
    }
    job->simulator = std::shared_ptr<engines::ISimulator>(std::move(sim));
    if (req.project_seed) req.params.seed = project.next_seed();

    job->deps = {session_->dependencyOn(req.dataset), session_->dependencyOn(req.grid)};
    if (sgs) job->deps.push_back(session_->dependencyOn(*req.model));
    else job->deps.push_back(session_->dependencyOn(*req.indicator_models));
    if (req.transform && sgs) job->deps.push_back(session_->dependencyOn(*req.transform));

    RunRecord rec;
    rec.operation = req.service;
    rec.backend = RunRecord::Backend::Native;
    rec.backend_version = "geostat-workbench native";
    rec.parameters = params_json(req);
    rec.seeds = {req.params.seed};
    auto bind = [&](const char* role, ObjectId id) {
        return nlohmann::json{{"role", role}, {"source", id.to_string()}, {"rev", project.revision_of(id)},
                              {"overridden", false}, {"notes", nlohmann::json::array()}};
    };
    rec.bindings["data"] = bind("dataset", req.dataset);
    rec.bindings["grid"] = bind("grid", req.grid);
    if (sgs) rec.bindings["variogram"] = bind("variogram_model", *req.model);
    else rec.bindings["indicator_models"] = bind("indicator_model_set", *req.indicator_models);
    if (req.transform && sgs) rec.bindings["transform"] = bind("transform_table", *req.transform);
    job->run = project.begin_run(std::move(rec));

    const std::filesystem::path dir = project.runs_root() / job->run.to_string();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path storage = dir / "realizations.gwgrid";
    job->output_name = req.output_name.isEmpty()
                           ? QStringLiteral("%1 %2 ×%3").arg(qstr(req.variable), qstr(req.service)).arg(req.params.realizations)
                           : req.output_name;
    job->summary = qstr(req.service);
    job->replace = req.replace;
    Job* j = job.get();
    const engines::SimParams params = req.params;
    j->compute = [j, params, storage](JobContext& ctx) -> Result<ObjectValue> {
        engines::SimInputs in;
        in.data = j->data.get();
        in.model = j->model.get();
        in.indicator_models = j->indicators.get();
        in.transform = j->transform.get();
        auto st = j->simulator->run(in, params, *j->grid, storage, ctx);
        if (!st) return st.error();
        return ObjectValue{std::move(*st)};
    };
    j->notes_of = [j] { return j->simulator->run_notes(); };   // contracts-v4 notes channel
    return launch(std::move(job));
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
    last_run_ = job->run;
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
    Project::RunCompletion done;
    done.notes = job->notes;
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
    Project::RunCompletion done;
    done.state = RunRecord::State::Cancelled;
    done.log_tail = "cancelled: the project was replaced";
    (void)session_->project().finish_run(job->run, std::move(done));
    emit finished(job->run, false);
}

}  // namespace gw::ui::sim
