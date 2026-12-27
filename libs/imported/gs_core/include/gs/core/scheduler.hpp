#pragma once
// =============================================================================
//  gs_core/scheduler.hpp — JobScheduler: bounded C++20 thread pool that backs
//  parallel_for and fire-and-forget jobs (Doc 02 §4.1).
//
//  gs_core has NO TBB dependency: the pool is built on std::thread and a
//  condition-variable work queue. The pool size (max_threads) is a hard cap on
//  parallel worker concurrency, mirroring a TBB arena capped at
//  Options::max_processors.
// =============================================================================

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

namespace gs::core {

class JobScheduler;

// Handle to a job submitted with JobScheduler::submit(). Copyable; all copies
// refer to the same underlying job.
class JobHandle {
public:
    struct State {
        explicit State(uint32_t threads) : ctx(threads) {}

        JobContext ctx;
        mutable std::mutex mu;
        mutable std::condition_variable cv;
        bool finished{false};
        std::exception_ptr error;
    };

    JobHandle() = default;

    [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }
    [[nodiscard]] bool is_finished() const noexcept;
    [[nodiscard]] bool is_cancelled() const noexcept;
    void request_cancel() noexcept;

    // Blocks until the job has finished (normal completion, cancellation or
    // exception).
    void wait() const;
    // Returns true when the job finished within the timeout.
    [[nodiscard]] bool wait_for(std::chrono::milliseconds timeout) const;

    // Blocks until finished, then returns:
    //   Ok            — the job ran to completion uncancelled,
    //   Cancelled     — the job observed cancellation,
    //   (rethrows)    — the job body threw an exception.
    [[nodiscard]] Result<void> result() const;

private:
    explicit JobHandle(std::shared_ptr<State> state) : state_(std::move(state)) {}

    std::shared_ptr<State> state_;
    friend class JobScheduler;
};

class JobScheduler {
public:
    // Called with [begin, end) for each chunk. Must be safe to call
    // concurrently on distinct ranges and must observe ctx.is_cancelled().
    using ChunkFn = std::function<void(uint64_t begin, uint64_t end, JobContext& ctx)>;

    // max_threads == 0 -> std::thread::hardware_concurrency() (at least 1).
    explicit JobScheduler(uint32_t max_threads = 0);
    ~JobScheduler();

    JobScheduler(const JobScheduler&) = delete;
    JobScheduler& operator=(const JobScheduler&) = delete;

    [[nodiscard]] static uint32_t default_max_threads() noexcept;
    [[nodiscard]] uint32_t max_threads() const noexcept;

    // Splits [0, count) into chunks of grain_size (0 = automatic) and runs them
    // on the pool. Returns early (without throwing) when ctx is cancelled; the
    // caller is responsible for inspecting ctx.is_cancelled() afterwards.
    // Exceptions thrown by fn are captured and rethrown in the caller thread.
    void parallel_for(uint64_t count, uint64_t grain_size, JobContext& ctx, const ChunkFn& fn);
    void parallel_for(uint64_t count, uint64_t grain_size, const ChunkFn& fn);
    void parallel_for(uint64_t begin, uint64_t end, uint64_t grain_size, JobContext& ctx,
                      const ChunkFn& fn);

    // Queues a job on the pool and returns immediately. The job receives a
    // JobContext whose max_threads() equals this scheduler's max_threads().
    JobHandle submit(std::function<void(JobContext&)> task);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gs::core
