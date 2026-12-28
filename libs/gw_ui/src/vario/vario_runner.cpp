#include "vario_runner.hpp"

#include "gw/ui/shell/qt_types.hpp"
#include "gw/ui/shell/session.hpp"

#include <QEventLoop>
#include <QThread>
#include <QTimer>

namespace gw::ui::vario {

struct StudioRunner::Job {
    gs::core::JobContext ctx;
    Work work;
    Done done;
    QPointer<QObject> context;
    QString what;
};

StudioRunner::StudioRunner(Session* session, QObject* parent) : QObject(parent), session_(session) {
    // The job's result belongs to the project it was started on: commit (as
    // cancelled) while that project is still current.
    connect(session_, &Session::projectAboutToBeReplaced, this, [this] {
        if (!job_) return;
        job_->ctx.request_cancel();
        finish(serial_);
    });
}

StudioRunner::~StudioRunner() {
    if (thread_) {
        job_->ctx.request_cancel();
        thread_->wait();
        delete thread_;
        thread_ = nullptr;
    }
}

bool StudioRunner::start(const QString& what, QObject* context, Work work, Done done) {
    if (thread_) return false;
    job_ = std::make_unique<Job>();
    job_->work = std::move(work);
    job_->done = std::move(done);
    job_->context = context;
    job_->what = what;
    Job* j = job_.get();
    const quint64 serial = ++serial_;
    j->ctx.set_progress_callback([this](double f, std::string_view) {
        QMetaObject::invokeMethod(this, [this, f] { emit progress(f); }, Qt::QueuedConnection);
    });
    // The gslib.* services run their process loop (QEventLoop) on this thread.
    thread_ = QThread::create([j] { j->work(j->ctx); });
    connect(thread_, &QThread::finished, this, [this, serial] { finish(serial); }, Qt::QueuedConnection);
    thread_->start();
    emit busyChanged(true);
    return true;
}

void StudioRunner::cancel() {
    if (job_) job_->ctx.request_cancel();
}

QString StudioRunner::what() const { return job_ ? job_->what : QString(); }

bool StudioRunner::waitForFinished(int timeout_ms) {
    if (!thread_) return true;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &StudioRunner::finished, &loop, &QEventLoop::quit);
    timer.start(timeout_ms);
    loop.exec();
    return thread_ == nullptr;
}

void StudioRunner::finish(quint64 serial) {
    if (!thread_ || !job_ || serial != serial_) return;
    thread_->wait();
    delete thread_;
    thread_ = nullptr;
    std::unique_ptr<Job> job = std::move(job_);
    const bool cancelled = job->ctx.is_cancelled();
    emit busyChanged(false);
    if (job->context && job->done) job->done(cancelled);
    emit finished();
}

bool startVarioJob(StudioRunner* runner, Session* session, const QString& what, QObject* context,
                   std::unique_ptr<app::VarioJob> job, std::function<void(const VarioOutcome&)> done) {
    struct State {
        std::unique_ptr<app::VarioJob> job;
        Result<void> computed;
    };
    auto state = std::make_shared<State>();
    state->job = std::move(job);
    return runner->start(
        what, context, [state](gs::core::JobContext& ctx) { state->computed = state->job->compute(ctx); },
        [state, session, done = std::move(done)](bool cancelled) {
            VarioOutcome out;
            out.cancelled = cancelled || (!state->computed && state->computed.error().code == ErrorCode::Cancelled);
            if (out.cancelled) {
                done(out);
                return;
            }
            if (!state->computed) {
                out.error = state->computed.error();
                done(out);
                return;
            }
            Project& p = session->project();
            auto prepared = state->job->finish(p);
            if (!prepared) {
                out.error = prepared.error();
                done(out);
                return;
            }
            out.notes = prepared->notes;
            const auto exec = [session](std::unique_ptr<gs::core::ICommand> c) -> Result<void> {
                if (session->execute(std::move(c))) return {};
                return make_error(ErrorCode::InvalidArgument, stdstr(session->lastError()));
            };
            out.run = app::commit_native(p, state->job->service(), std::move(prepared), exec,
                                         state->job->fallback_parameters());
            done(out);
        });
}

}  // namespace gw::ui::vario
