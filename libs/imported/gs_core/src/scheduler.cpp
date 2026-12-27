// =============================================================================
//  gs_core/src/scheduler.cpp — bounded std::thread pool + parallel_for + jobs.
//  No TBB dependency: TBB parity is provided by a hard worker cap.
// =============================================================================

#include <gs/core/scheduler.hpp>

#include <algorithm>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <utility>

namespace gs::core {

namespace {

thread_local bool t_is_scheduler_worker = false;

// Shared state of one parallel_for invocation.
struct Group {
    JobScheduler::ChunkFn fn;
    uint64_t base{0};
    uint64_t count{0};
    uint64_t grain{1};
    uint64_t num_chunks{0};
    JobContext* ctx{nullptr};

    std::atomic<uint64_t> next{0};
    std::atomic<uint32_t> tokens{0};   // available worker slots (<= max_threads)
    std::atomic<uint32_t> running{0};  // chunk executors currently active
    std::atomic<bool> failed{false};
    std::atomic<bool> stopped{false};

    std::mutex mu;
    std::condition_variable cv;
    std::mutex err_mu;
    std::exception_ptr error;

    [[nodiscard]] bool exhausted() const noexcept {
        return stopped.load(std::memory_order_relaxed) ||
               next.load(std::memory_order_relaxed) >= num_chunks;
    }
};

void drain_group(Group& g) {
    for (;;) {
        if (g.stopped.load(std::memory_order_relaxed)) return;
        if (g.ctx != nullptr && g.ctx->is_cancelled()) {
            g.stopped.store(true, std::memory_order_relaxed);
            return;
        }
        if (g.next.load(std::memory_order_relaxed) >= g.num_chunks) return;

        const uint64_t idx = g.next.fetch_add(1, std::memory_order_relaxed);
        if (idx >= g.num_chunks) return;

        const uint64_t b = g.base + idx * g.grain;
        const uint64_t e = std::min(g.base + g.count, b + g.grain);
        try {
            g.fn(b, e, *g.ctx);
        } catch (...) {
            std::lock_guard<std::mutex> lk(g.err_mu);
            if (!g.error) g.error = std::current_exception();
            g.failed.store(true, std::memory_order_relaxed);
            g.stopped.store(true, std::memory_order_relaxed);
            return;
        }
        if (g.failed.load(std::memory_order_relaxed)) return;
    }
}

// Execute one chunk slot: acquire a concurrency token, drain the group, release.
void run_group_slot(Group& g) {
    {
        std::unique_lock<std::mutex> lk(g.mu);
        g.cv.wait(lk, [&g] {
            return g.tokens.load(std::memory_order_relaxed) > 0 || g.exhausted();
        });
        if (g.exhausted()) return;
        g.tokens.fetch_sub(1, std::memory_order_relaxed);
        g.running.fetch_add(1, std::memory_order_relaxed);
    }
    drain_group(g);
    {
        std::lock_guard<std::mutex> lk(g.mu);
        g.running.fetch_sub(1, std::memory_order_relaxed);
        g.tokens.fetch_add(1, std::memory_order_relaxed);
    }
    g.cv.notify_all();
}

} // namespace

// --- JobHandle ---------------------------------------------------------------

bool JobHandle::is_finished() const noexcept {
    if (!state_) return true;
    std::lock_guard<std::mutex> lk(state_->mu);
    return state_->finished;
}

bool JobHandle::is_cancelled() const noexcept {
    return state_ && state_->ctx.is_cancelled();
}

void JobHandle::request_cancel() noexcept {
    if (state_) state_->ctx.request_cancel();
}

void JobHandle::wait() const {
    if (!state_) return;
    std::unique_lock<std::mutex> lk(state_->mu);
    state_->cv.wait(lk, [this] { return state_->finished; });
}

bool JobHandle::wait_for(std::chrono::milliseconds timeout) const {
    if (!state_) return true;
    std::unique_lock<std::mutex> lk(state_->mu);
    return state_->cv.wait_for(lk, timeout, [this] { return state_->finished; });
}

Result<void> JobHandle::result() const {
    if (!state_) {
        return make_unexpected(ErrorCode::InvalidArgument, "JobHandle is empty");
    }
    wait();
    std::exception_ptr err;
    {
        std::lock_guard<std::mutex> lk(state_->mu);
        err = state_->error;
    }
    if (err) std::rethrow_exception(err);
    if (state_->ctx.is_cancelled()) {
        return make_unexpected(ErrorCode::Cancelled, "Job was cancelled");
    }
    return {};
}

// --- JobScheduler ------------------------------------------------------------

struct JobScheduler::Impl {
    uint32_t max_concurrency{1};
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::function<void()>> queue;
    std::vector<std::thread> workers;
    bool stopping{false};

    explicit Impl(uint32_t threads) : max_concurrency(threads) {
        workers.reserve(threads);
        for (uint32_t i = 0; i < threads; ++i) {
            workers.emplace_back([this] { worker_loop(); });
        }
    }

    ~Impl() { shutdown(); }

    void shutdown() noexcept {
        {
            std::lock_guard<std::mutex> lk(mu);
            if (stopping) return;
            stopping = true;
        }
        cv.notify_all();
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }
    }

    void enqueue(std::function<void()> task) {
        {
            std::lock_guard<std::mutex> lk(mu);
            if (stopping) return;
            queue.push_back(std::move(task));
        }
        cv.notify_one();
    }

    void worker_loop() noexcept {
        t_is_scheduler_worker = true;
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [this] { return stopping || !queue.empty(); });
                if (queue.empty()) {
                    if (stopping) return;
                    continue;
                }
                task = std::move(queue.front());
                queue.pop_front();
            }
            try {
                task();
            } catch (...) {
                // Tasks wrap their own exception handling; never let one kill a worker.
            }
        }
    }

    void parallel_for(uint64_t base, uint64_t count, uint64_t grain_size, JobContext& ctx,
                      const JobScheduler::ChunkFn& fn) {
        if (count == 0) return;
        if (ctx.is_cancelled()) return;

        const uint32_t effective_threads =
            (ctx.max_threads() > 0)
                ? std::min(max_concurrency, ctx.max_threads())
                : max_concurrency;

        uint64_t grain = grain_size;
        if (grain == 0) {
            const uint64_t split = std::max<uint64_t>(1, uint64_t(effective_threads) * 4);
            grain = std::max<uint64_t>(1, count / split);
        }
        if (grain > count) grain = count;

        auto g = std::make_shared<Group>();
        g->fn = fn;
        g->base = base;
        g->count = count;
        g->grain = grain;
        g->num_chunks = count / grain + (count % grain != 0 ? 1 : 0);
        g->ctx = &ctx;

        const uint64_t slots =
            std::min<uint64_t>(g->num_chunks, uint64_t(effective_threads));
        g->tokens.store(static_cast<uint32_t>(slots), std::memory_order_relaxed);

        for (uint64_t i = 0; i < slots; ++i) {
            enqueue([g] { run_group_slot(*g); });
        }

        // The calling thread participates in the work when the pool is busy,
        // bounded by the same token budget.
        for (;;) {
            bool acquired = false;
            {
                std::unique_lock<std::mutex> lk(g->mu);
                if (g->exhausted()) break;
                if (g->tokens.load(std::memory_order_relaxed) > 0) {
                    g->tokens.fetch_sub(1, std::memory_order_relaxed);
                    g->running.fetch_add(1, std::memory_order_relaxed);
                    acquired = true;
                } else {
                    g->cv.wait(lk, [&g] {
                        return g->exhausted() ||
                               g->tokens.load(std::memory_order_relaxed) > 0;
                    });
                }
            }
            if (acquired) {
                drain_group(*g);
                {
                    std::lock_guard<std::mutex> lk(g->mu);
                    g->running.fetch_sub(1, std::memory_order_relaxed);
                    g->tokens.fetch_add(1, std::memory_order_relaxed);
                }
                g->cv.notify_all();
            }
        }

        // Wait for any worker that is still inside a chunk.
        {
            std::unique_lock<std::mutex> lk(g->mu);
            g->cv.wait(lk, [&g] { return g->running.load(std::memory_order_relaxed) == 0; });
        }

        // Release slots held by helper tasks that have not run yet.
        g->stopped.store(true, std::memory_order_relaxed);
        g->cv.notify_all();

        if (g->error) {
            std::rethrow_exception(g->error);
        }
    }
};

uint32_t JobScheduler::default_max_threads() noexcept {
    const unsigned hw = std::thread::hardware_concurrency();
    return hw == 0 ? 1u : static_cast<uint32_t>(hw);
}

JobScheduler::JobScheduler(uint32_t max_threads)
    : impl_(std::make_unique<Impl>(max_threads == 0 ? default_max_threads() : max_threads)) {}

JobScheduler::~JobScheduler() = default;

uint32_t JobScheduler::max_threads() const noexcept {
    return impl_->max_concurrency;
}

void JobScheduler::parallel_for(uint64_t count, uint64_t grain_size, JobContext& ctx,
                                const ChunkFn& fn) {
    impl_->parallel_for(0, count, grain_size, ctx, fn);
}

void JobScheduler::parallel_for(uint64_t count, uint64_t grain_size, const ChunkFn& fn) {
    JobContext ctx(impl_->max_concurrency);
    impl_->parallel_for(0, count, grain_size, ctx, fn);
}

void JobScheduler::parallel_for(uint64_t begin, uint64_t end, uint64_t grain_size,
                                JobContext& ctx, const ChunkFn& fn) {
    if (end <= begin) return;
    impl_->parallel_for(begin, end - begin, grain_size, ctx, fn);
}

JobHandle JobScheduler::submit(std::function<void(JobContext&)> task) {
    auto state = std::make_shared<JobHandle::State>(impl_->max_concurrency);
    impl_->enqueue([state, fn = std::move(task)]() mutable {
        if (!state->ctx.is_cancelled()) {
            try {
                fn(state->ctx);
            } catch (...) {
                std::lock_guard<std::mutex> lk(state->mu);
                state->error = std::current_exception();
            }
        }
        {
            std::lock_guard<std::mutex> lk(state->mu);
            state->finished = true;
        }
        state->cv.notify_all();
    });
    return JobHandle(std::move(state));
}

} // namespace gs::core
