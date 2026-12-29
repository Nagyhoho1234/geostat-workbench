#include "krige/krige_runner.hpp"

#include "gw/app/native_ops.hpp"

#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QThread>
#include <QTimer>

namespace gw::ui::krige {

namespace {

// Fix round B (UI L2) / review M7: the request as the gw_app job (gwb krige and
// re-run build the same one).
app::KrigeJob job_of(const KrigeRequest& r) {
    app::KrigeJob job;
    job.dataset = r.dataset;
    job.model = r.model;
    job.grid = r.grid;
    job.variable = r.variable;
    job.service = r.service;
    job.params = r.params;
    job.output_name = stdstr(r.output_name);
    job.drift = r.drift;
    job.drift_band = r.drift_band;
    return job;
}

}  // namespace

// Review M7: the three gw_app steps. The run is begun only in commit (after the
// compute), so a cancelled or failed compute leaves no half-begun RunRecord.
struct NativeKrigeRunner::Job {
    app::KrigeSnapshot snapshot;   // UI thread (start)
    std::optional<ObjectId> replace;
    JobContext ctx;
    app::KrigeOutput output;       // worker thread (compute)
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

bool NativeKrigeRunner::start(const KrigeRequest& request) {
    last_error_.clear();
    if (thread_) {
        last_error_ = tr("A kriging run is in progress");
        return false;
    }
    // Snapshot (UI thread): inputs, estimator, parameters, bindings, dependencies.
    auto snap = app::snapshot_krige(session_->project(), session_->services(), job_of(request));
    if (!snap) {
        last_error_ = qstr(snap.error().message);
        return false;
    }
    auto job = std::make_unique<Job>();
    job->snapshot = std::move(*snap);
    job->replace = request.replace;
    last_run_.reset();
    last_output_.reset();
    last_notes_.clear();
    job_ = std::move(job);

    Job* j = job_.get();
    j->ctx.set_progress_callback([this](double f, std::string_view) {
        QMetaObject::invokeMethod(this, [this, f] { emit progress(f); }, Qt::QueuedConnection);
    });
    // Compute (worker thread): touches no Project.
    thread_ = QThread::create([j] { j->output = app::compute_krige(j->snapshot, j->ctx); });
    connect(thread_, &QThread::finished, this, [this] { commit(); }, Qt::QueuedConnection);
    emit started();
    thread_->start();
    return true;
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
    for (const auto& n : job->output.service_notes) last_notes_ << qstr(n);
    // Commit (UI thread): begin_run + add/replace + finish_run (app::commit_krige).
    Session* s = session_;
    app::ReplaceSpec replace;
    if (job->replace) replace.outputs = {*job->replace};
    const app::NativeRun r = app::commit_krige(
        s->project(), job->snapshot, std::move(job->output),
        [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
            if (s->execute(std::move(c))) return {};
            return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
        },
        replace);
    last_run_ = r.run;
    if (r.ok && !r.outputs.empty()) {
        last_output_ = r.outputs.front();
    } else {
        last_error_ = qstr(r.message);
    }
    emit finished(r.run.value_or(ObjectId{}), r.ok);
}

void NativeKrigeRunner::abandon() {
    if (!thread_ || !job_) return;
    job_->ctx.request_cancel();
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    // Nothing was begun on the old project: no record is written.
    job_.reset();
    last_error_ = tr("Cancelled: the project was replaced");
    emit finished(ObjectId{}, false);
}

}  // namespace gw::ui::krige
