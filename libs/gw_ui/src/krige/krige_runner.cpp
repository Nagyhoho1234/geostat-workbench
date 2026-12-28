#include "krige/krige_runner.hpp"

#include "gw/app/native_ops.hpp"

#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>

#include <cmath>

namespace gw::ui::krige {

namespace {

const char* type_name(engines::KrigeParams::Type t) {
    using T = engines::KrigeParams::Type;
    switch (t) {
        case T::Simple: return "simple";
        case T::Ordinary: return "ordinary";
        case T::NonStationarySimple: return "non-stationary simple";
        case T::ExternalDrift: return "external drift";
        case T::UniversalDrift: return "universal drift";
    }
    return "?";
}

nlohmann::json params_json(const KrigeRequest& r) {
    const auto& p = r.params;
    nlohmann::json j;
    j["variable"] = r.variable;
    j["type"] = type_name(p.type);
    j["simple_mean"] = p.simple_mean;
    j["search"] = {{"radii", {p.search.radii[0], p.search.radii[1], p.search.radii[2]}},
                   {"angles", {p.search.angles[0], p.search.angles[1], p.search.angles[2]}},
                   {"min_data", p.search.min_data},
                   {"max_data", p.search.max_data},
                   {"max_per_octant", p.search.max_per_octant}};
    j["block_discretization"] = {p.block_discretization[0], p.block_discretization[1], p.block_discretization[2]};
    j["block_rule"] = app::block_rule_name(p.block_rule);
    j["tmin"] = p.tmin;
    j["tmax"] = p.tmax;
    j["output_variance"] = p.output_variance;
    j["report_stddev"] = p.report_stddev;
    j["variance_includes_error_nugget"] = p.variance_includes_error_nugget;
    return j;
}

}  // namespace

struct NativeKrigeRunner::Job {
    KrigeRequest request;
    ObjectId run;
    std::shared_ptr<const Dataset> data;
    std::shared_ptr<const VariogramModel> model;
    std::shared_ptr<const GridDef> grid;
    std::vector<Dependency> deps;
    std::unique_ptr<engines::IEstimator> estimator;
    JobContext ctx;
    std::optional<Result<Grid>> result;
    std::vector<std::string> notes;
    double seconds = 0;
};

NativeKrigeRunner::NativeKrigeRunner(Session* session, QObject* parent) : QObject(parent), session_(session) {
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] { abandon(); });
}

NativeKrigeRunner::~NativeKrigeRunner() {
    if (thread_) {
        job_->ctx.request_cancel();
        thread_->wait();
        delete thread_;
        thread_ = nullptr;
    }
}

std::optional<ObjectId> NativeKrigeRunner::start(const KrigeRequest& request) {
    last_error_.clear();
    if (thread_) {
        last_error_ = tr("A kriging run is in progress");
        return std::nullopt;
    }
    Project& project = session_->project();
    auto job = std::make_unique<Job>();
    job->request = request;
    job->request.params.variable = request.variable;
    job->data = project.snapshot(Ref<Dataset>{request.dataset});
    job->model = project.snapshot(Ref<VariogramModel>{request.model});
    job->grid = project.snapshot(Ref<GridDef>{request.grid});
    if (!job->data) last_error_ = tr("Choose a dataset");
    else if (!job->data->column(request.variable)) last_error_ = tr("The dataset has no column %1").arg(qstr(request.variable));
    else if (!job->model) last_error_ = tr("Choose a variogram model");
    else if (!job->grid) last_error_ = tr("Choose a grid definition");
    if (!last_error_.isEmpty()) return std::nullopt;
    job->estimator = session_->services().create<engines::IEstimator>(request.service);
    if (!job->estimator) {
        last_error_ = tr("Estimator %1 is not available in this build").arg(qstr(request.service));
        return std::nullopt;
    }
    job->deps = app::krige_dataset_dependencies(session_->project(), request.dataset, request.variable,
                                                request.params);   // review UI H1
    job->deps.push_back(session_->dependencyOn(request.model));
    job->deps.push_back(session_->dependencyOn(request.grid));

    RunRecord rec;
    rec.operation = request.service;
    rec.backend = RunRecord::Backend::Native;
    rec.backend_version = "geostat-workbench native";
    rec.parameters = params_json(job->request);
    auto bind = [&](const char* role, ObjectId id) {
        return nlohmann::json{{"role", role}, {"source", id.to_string()}, {"rev", project.revision_of(id)},
                              {"overridden", false}, {"notes", nlohmann::json::array()}};
    };
    rec.bindings["data"] = bind("dataset", request.dataset);
    rec.bindings["variogram"] = bind("variogram_model", request.model);
    rec.bindings["grid"] = bind("grid", request.grid);
    job->run = project.begin_run(std::move(rec));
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
        j->result = j->estimator->run(*j->data, *j->model, j->request.params, *j->grid, j->ctx);
        j->notes = j->estimator->run_notes();
        j->seconds = static_cast<double>(t.elapsed()) / 1000.0;
    });
    connect(thread_, &QThread::finished, this, [this] { commit(); }, Qt::QueuedConnection);
    emit started(j->run);
    thread_->start();
    return j->run;
}

void NativeKrigeRunner::cancel() {
    if (job_) job_->ctx.request_cancel();
}

bool NativeKrigeRunner::waitForFinished(int timeout_ms) {
    if (!thread_) return true;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &NativeKrigeRunner::finished, &loop, &QEventLoop::quit);
    timer.start(timeout_ms);
    loop.exec();
    return thread_ == nullptr;
}

void NativeKrigeRunner::commit() {
    if (!thread_ || !job_) return;
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    std::unique_ptr<Job> job = std::move(job_);
    Project& project = session_->project();
    Project::RunCompletion done;
    // Wave 4 (E-D-2): the std-dev convention is always recorded first.
    done.notes.push_back(app::stddev_convention_note(job->request.params, *job->model));
    if (auto n = app::block_rule_note(job->request.params, job->request.service); !n.empty())
        done.notes.push_back(std::move(n));
    done.notes.insert(done.notes.end(), job->notes.begin(), job->notes.end());
    bool ok = false;
    if (!job->result || !*job->result) {
        const Error e = job->result ? job->result->error() : make_error(ErrorCode::InvalidArgument, "no result");
        done.state = e.code == ErrorCode::Cancelled ? RunRecord::State::Cancelled : RunRecord::State::Failed;
        done.log_tail = e.message + (e.detail.empty() ? std::string{} : " (" + e.detail + ")");
        last_error_ = qstr(done.log_tail);
    } else {
        Grid grid = std::move(job->result->value());
        std::size_t finite = 0;
        if (!grid.bands.empty())
            for (double v : grid.bands.front()) finite += std::isfinite(v) ? 1 : 0;
        const QString name = job->request.output_name.isEmpty()
                                 ? QStringLiteral("%1 kriged (%2)").arg(qstr(job->request.variable), qstr(job->request.service))
                                 : job->request.output_name;
        std::optional<ObjectId> id;
        if (job->request.replace && project.get(Ref<Grid>{*job->request.replace})) {
            if (session_->execute(replace_object(project, *job->request.replace, ObjectValue{std::move(grid)}, job->deps)))
                id = *job->request.replace;
        } else {
            id = session_->addObject(ObjectValue{std::move(grid)}, name, job->deps);
        }
        if (!id) {
            done.state = RunRecord::State::Failed;
            done.log_tail = "could not add the result: " + stdstr(session_->lastError());
            last_error_ = session_->lastError();
        } else {
            ok = true;
            last_output_ = *id;
            done.outputs = {*id};
            done.log_tail = stdstr(QStringLiteral("%1: %2 of %3 nodes estimated in %4 s")
                                       .arg(qstr(job->request.service))
                                       .arg(finite)
                                       .arg(job->grid->cell_count())
                                       .arg(job->seconds, 0, 'f', 2));
        }
    }
    if (auto r = project.finish_run(job->run, std::move(done)); !r) last_error_ = qstr(r.error().message);
    emit finished(job->run, ok);
}

void NativeKrigeRunner::abandon() {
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

}  // namespace gw::ui::krige
