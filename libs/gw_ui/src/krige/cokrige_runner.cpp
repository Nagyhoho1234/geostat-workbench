#include "krige/cokrige_runner.hpp"

#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QEventLoop>
#include <QThread>
#include <QTimer>

namespace gw::ui::krige {

struct CokrigeRunner::Job {
    app::CokrigeSnapshot snapshot;   // UI thread (start)
    std::optional<ObjectId> replace;
    JobContext ctx;
    app::CokrigeOutput output;       // worker thread (compute)
};

CokrigeRunner::CokrigeRunner(Session* session, QObject* parent) : QObject(parent), session_(session) {
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] { abandon(); });
}

CokrigeRunner::~CokrigeRunner() {
    if (thread_) {
        job_->ctx.request_cancel();
        thread_->wait();
        delete thread_;
        thread_ = nullptr;
    }
}

bool CokrigeRunner::start(const app::CokrigeJob& request, std::optional<ObjectId> replace) {
    last_error_.clear();
    if (thread_) {
        last_error_ = tr("A cokriging run is in progress");
        return false;
    }
    auto snap = app::snapshot_cokrige(session_->project(), session_->services(), request);
    if (!snap) {
        last_error_ = qstr(snap.error().message);
        return false;
    }
    auto job = std::make_unique<Job>();
    job->snapshot = std::move(*snap);
    job->replace = replace;
    last_run_.reset();
    last_output_.reset();
    last_notes_.clear();
    job_ = std::move(job);
    Job* j = job_.get();
    j->ctx.set_progress_callback([this](double f, std::string_view) {
        QMetaObject::invokeMethod(this, [this, f] { emit progress(f); }, Qt::QueuedConnection);
    });
    thread_ = QThread::create([j] { j->output = app::compute_cokrige(j->snapshot, j->ctx); });
    connect(thread_, &QThread::finished, this, [this] { commit(); }, Qt::QueuedConnection);
    emit started();
    thread_->start();
    return true;
}

void CokrigeRunner::cancel() {
    if (job_) job_->ctx.request_cancel();
}

bool CokrigeRunner::waitForFinished(int timeout_ms) {
    if (!thread_) return true;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &CokrigeRunner::finished, &loop, &QEventLoop::quit);
    timer.start(timeout_ms);
    loop.exec();
    return thread_ == nullptr;
}

void CokrigeRunner::commit() {
    if (!thread_ || !job_) return;
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    std::unique_ptr<Job> job = std::move(job_);
    for (const auto& n : job->output.service_notes) last_notes_ << qstr(n);
    if (job->ctx.is_cancelled() || (!job->output.value && job->output.value.error().code == ErrorCode::Cancelled)) {
        last_error_ = tr("Cancelled");
        emit finished(ObjectId{}, false);   // a cancelled run leaves no record
        return;
    }
    Session* s = session_;
    app::ReplaceSpec replace;
    if (job->replace) replace.outputs = {*job->replace};
    const app::Executor exec = [s](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
        if (s->execute(std::move(c))) return {};
        return make_error(ErrorCode::InvalidArgument, stdstr(s->lastError()));
    };
    const app::NativeRun r =
        app::commit_native(s->project(), job->snapshot.job.service,
                           app::finish_cokrige(s->project(), job->snapshot, std::move(job->output), replace), exec,
                           job->snapshot.parameters);
    last_run_ = r.run;
    if (r.ok && !r.outputs.empty()) {
        last_output_ = r.outputs.front();
    } else {
        last_error_ = qstr(r.message);
    }
    emit finished(r.run.value_or(ObjectId{}), r.ok);
}

void CokrigeRunner::abandon() {
    if (!thread_ || !job_) return;
    job_->ctx.request_cancel();
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    job_.reset();
    last_error_ = tr("Cancelled: the project was replaced");
    emit finished(ObjectId{}, false);
}

}  // namespace gw::ui::krige
