#include "toolbox/gslib_toolbox_services.hpp"

#include "gw/gslib/operation.hpp"
#include "gw/model/project.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QThread>

namespace gw::ui {

namespace {

std::string program_key(const ProgramSchema& schema) {
    const bool native = schema.backend == QStringLiteral("native");
    return (native ? std::string("native.") : std::string()) + schema.program.toStdString();
}

std::string refusal_text(const Error& e) {
    const std::string code(detail_code(e));
    if (code.empty()) return e.message;
    // E41: point to the form switch that resolves the refusal.
    const std::string hint = gslib::refusal_hint(code, false);
    const std::string tail = hint.empty() ? std::string() : " — " + hint;
    if (e.message.rfind(code, 0) == 0) return e.message + tail;
    return code + ": " + e.message + tail;
}

}  // namespace

// ---- GslibBinder ---------------------------------------------------------------------------

GslibBinder::GslibBinder(std::filesystem::path schemas_dir)
    : schemas_dir_(schemas_dir.empty() ? gslib::default_schemas_dir() : std::move(schemas_dir)) {}

Result<gslib::Operation> GslibBinder::operation(const ProgramSchema& schema) {
    const std::string key = program_key(schema);
    if (auto it = ops_.find(key); it != ops_.end()) return it->second;
    auto op = gslib::find_operation(schemas_dir_, key);
    if (!op) return op.error();
    ops_.emplace(key, *op);
    return std::move(*op);
}

gslib::BindingContext GslibBinder::context(const Project& project) const {
    gslib::BindingContext ctx = gslib::BindingContext::from_active(project);
    if (hook_) hook_(ctx, project);
    return ctx;
}

gslib::BindingContext GslibBinder::context(const Project& project, const ProgramSchema& schema) const {
    gslib::BindingContext ctx = context(project);
    if (auto it = stacks_.find(program_key(schema)); it != stacks_.end())
        if (const auto info = project.info(it->second); info && info->kind == ObjectKind::GridStack) {
            ctx.realizations_input = Ref<GridStack>{it->second};
            ctx.realizations_input_is_default = false;
        }
    if (auto it = grid_inputs_.find(program_key(schema)); it != grid_inputs_.end())
        for (const auto& [slot, src] : it->second)
            if (project.contains(src.object)) ctx.grid_inputs[slot] = src;
    return ctx;
}

void GslibBinder::setGridInput(const ProgramSchema& schema, const std::string& slot,
                               std::optional<gslib::GridInputSource> src) {
    auto& m = grid_inputs_[program_key(schema)];
    if (src) m[slot] = std::move(*src);
    else m.erase(slot);
}

std::optional<gslib::GridInputSource> GslibBinder::gridInput(const ProgramSchema& schema, const std::string& slot) const {
    auto it = grid_inputs_.find(program_key(schema));
    if (it == grid_inputs_.end()) return std::nullopt;
    auto s = it->second.find(slot);
    if (s == it->second.end()) return std::nullopt;
    return s->second;
}

void GslibBinder::setRealizationsInput(const ProgramSchema& schema, std::optional<ObjectId> stack) {
    if (stack) stacks_[program_key(schema)] = *stack;
    else stacks_.erase(program_key(schema));
}

std::optional<ObjectId> GslibBinder::realizationsInput(const ProgramSchema& schema) const {
    auto it = stacks_.find(program_key(schema));
    if (it == stacks_.end()) return std::nullopt;
    return it->second;
}

BoundParameters GslibBinder::convert(const gslib::BoundParameters& g) {
    BoundParameters out;
    out.values = g.values;
    out.warnings = g.warnings;
    for (const auto& b : g.bindings) {
        FieldBinding f;
        f.field = b.field;
        f.role = b.role;
        f.source = b.source;
        f.rev = b.rev;
        f.overridden = b.overridden;
        f.notes = b.notes;
        out.bindings.push_back(std::move(f));
    }
    for (const auto& r : g.refusals) out.refusals.push_back({refusal_text(r.error), r.fields});
    return out;
}

Result<gslib::BoundParameters> GslibBinder::bindGslib(const ProgramSchema& schema, const Project& project,
                                                      const QVariantMap& user_values,
                                                      const std::set<std::string>& overrides) {
    auto op = operation(schema);
    if (!op) return op.error();
    return binder_.bind(*op, context(project, schema), project, user_values, overrides);
}

Result<BoundParameters> GslibBinder::bind(const ProgramSchema& schema, const Project& project,
                                          const QVariantMap& user_values, const std::set<std::string>& overrides) {
    auto g = bindGslib(schema, project, user_values, overrides);
    if (!g) return g.error();
    return convert(*g);
}

// ---- GslibRunner ---------------------------------------------------------------------------

GslibRunner::GslibRunner(GslibBinder& binder, gslib::GslibEnvironment env, QObject* parent)
    : IRunner(parent), binder_(binder), orch_(std::move(env)) {}

GslibRunner::~GslibRunner() { abortAndWait(); }

Result<ObjectId> GslibRunner::start(Project& project, const ProgramSchema& schema, const BoundParameters& bound,
                                    std::optional<ObjectId> parameter_set) {
    last_error_.clear();
    if (running_)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.ui.toolbox.busy", "a run is already in progress");
    auto op = binder_.operation(schema);
    if (!op) return op.error();
    // Re-bind what the form shows: overridden fields keep their values.
    std::set<std::string> pinned;
    for (const auto& b : bound.bindings)
        if (b.overridden) pinned.insert(b.field);
    auto g = binder_.bindGslib(schema, project, bound.values, pinned);
    if (!g) return g.error();
    auto prep = orch_.prepare(project, *op, *g, parameter_set);   // refusals → error, no RunRecord
    if (!prep) {
        Error e = prep.error();
        if (auto hint = gslib::refusal_hint(detail_code(e), false); !hint.empty()) e.message += " — " + hint;
        return e;
    }
    return startPrepared(project, std::move(*prep));
}

Result<ObjectId> GslibRunner::startPrepared(Project& project, gslib::PreparedRun prep) {
    last_error_.clear();
    if (running_) {
        // The record was begun by prepare(); never leave it Running.
        (void)project.finish_run(prep.run, RunRecord::State::Cancelled, {}, "another run of this program is in progress");
        return make_gw_error(ErrorCode::InvalidArgument, "gw.ui.toolbox.busy", "a run is already in progress");
    }
    project_ = &project;
    prepared_ = std::make_unique<gslib::PreparedRun>(std::move(prep));
    job_ = std::make_shared<JobContext>();
    outcome_ = std::make_shared<gslib::ProcessOutcome>();
    running_ = true;
    const ObjectId run = prepared_->run;

    const gslib::PreparedRun* prepared = prepared_.get();
    auto job = job_;
    auto outcome = outcome_;
    QPointer<GslibRunner> self(this);
    thread_ = QThread::create([this, prepared, job, outcome, self]() {
        *outcome = orch_.execute(*prepared, *job, [self](std::string_view line) {
            const QString text = QString::fromUtf8(line.data(), static_cast<qsizetype>(line.size()));
            if (self)
                QMetaObject::invokeMethod(self.data(), [self, text] {
                    if (self) emit self->outputLine(text, false);
                }, Qt::QueuedConnection);
        });
    });
    // finished() of the thread is queued behind every line posted by the worker.
    connect(thread_, &QThread::finished, this, &GslibRunner::onProcessDone, Qt::QueuedConnection);
    thread_->start();
    return run;
}

void GslibRunner::onProcessDone() {
    if (!running_ || !thread_) return;
    thread_->wait();   // finished() is emitted just before the thread ends
    delete thread_;
    thread_ = nullptr;
    // Lines posted by the worker before it ended are still queued; deliver them first.
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    const ObjectId run = prepared_->run;
    RunRecord::State state = RunRecord::State::Failed;
    auto r = orch_.complete(*project_, std::move(*prepared_), std::move(*outcome_));
    prepared_.reset();
    if (r) {
        state = r->state;
        last_result_ = std::move(*r);
    } else {
        last_error_ = QString::fromStdString(r.error().message);
        last_result_.reset();
        // Never leave the record in Running.
        if (const auto* rec = project_->get(Ref<RunRecord>{run}); rec && !rec->is_terminal())
            (void)project_->finish_run(run, RunRecord::State::Failed, {}, r.error().message);
    }
    running_ = false;
    project_ = nullptr;
    job_.reset();
    outcome_.reset();
    emit finished(run, state);
}

void GslibRunner::cancel() {
    if (running_ && job_) job_->request_cancel();
}

bool GslibRunner::waitForFinished(int timeout_ms) {
    QElapsedTimer clock;
    clock.start();
    while (running_) {
        if (clock.elapsed() > timeout_ms) return false;
        if (thread_ && thread_->isFinished()) onProcessDone();
        else QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return true;
}

void GslibRunner::abortAndWait() {
    if (!running_) return;
    cancel();
    if (thread_) thread_->wait();
    onProcessDone();
}

}  // namespace gw::ui
