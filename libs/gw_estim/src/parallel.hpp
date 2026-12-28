#pragma once
// Fixed-chunk parallel loop used by the estimators. Work items are split into
// chunks of a fixed size (independent of the thread count); threads take the
// next chunk from an atomic counter. Every item is computed by a pure function
// of its index, so the output does not depend on the number of threads or on
// scheduling. Progress is reported only from the calling thread; cancellation
// is polled by every worker before each chunk.
#include "gw/model/ids.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace gw::estim::detail {

[[nodiscard]] inline std::size_t worker_count(const JobContext& ctx, std::size_t nchunks) {
    std::size_t t = ctx.max_threads();
    if (t == 0) t = std::max(1u, std::thread::hardware_concurrency());
    return std::max<std::size_t>(1, std::min(t, nchunks));
}

// body(begin, end, worker) processes items [begin, end) with the scratch of 'worker'.
template <class Body>
Result<void> parallel_chunks(std::size_t n, std::size_t chunk, std::size_t workers, JobContext& ctx,
                             std::string_view stage, Body&& body) {
    chunk = std::max<std::size_t>(1, chunk);
    const std::size_t nchunks = (n + chunk - 1) / chunk;
    std::atomic<std::size_t> next{0}, done{0};
    std::atomic<bool> failed{false};
    std::exception_ptr error;
    std::atomic_flag error_set = ATOMIC_FLAG_INIT;

    auto loop = [&](std::size_t w, bool reporter) {
        try {
            for (;;) {
                if (failed.load(std::memory_order_relaxed) || ctx.is_cancelled()) return;
                const std::size_t c = next.fetch_add(1, std::memory_order_relaxed);
                if (c >= nchunks) return;
                const std::size_t b = c * chunk, e = std::min(n, b + chunk);
                body(b, e, w);
                const std::size_t d = done.fetch_add(e - b, std::memory_order_relaxed) + (e - b);
                if (reporter) ctx.report_progress(static_cast<double>(d) / static_cast<double>(n), stage);
            }
        } catch (...) {
            if (!error_set.test_and_set()) error = std::current_exception();
            failed.store(true);
        }
    };

    {
        std::vector<std::jthread> pool;
        pool.reserve(workers > 0 ? workers - 1 : 0);
        for (std::size_t w = 1; w < workers; ++w) pool.emplace_back(loop, w, false);
        loop(0, true);
    }   // joins
    if (failed.load()) {
        try {
            std::rethrow_exception(error);
        } catch (const std::bad_alloc&) {
            return gs::core::make_error(ErrorCode::OutOfMemory, "out of memory during kriging");
        } catch (const std::exception& ex) {
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.internal", ex.what());
        } catch (...) {
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.internal", "unknown error during kriging");
        }
    }
    if (ctx.is_cancelled()) return gs::core::make_error(ErrorCode::Cancelled, "cancelled");
    ctx.report_progress(1.0, stage);
    return {};
}

}  // namespace gw::estim::detail
