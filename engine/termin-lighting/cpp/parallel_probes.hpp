#pragma once

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace termin::bake {

    inline size_t probe_workers(size_t count, size_t chunk) {
        // Scratch storage is sized once for a whole sequence of batches.
        static const size_t available = std::max(1u, std::thread::hardware_concurrency());
        return std::min(available, 1 + count / (4 * chunk));
    }

    template <class Query> void parallel_for_probes(size_t count, size_t chunk, Query query) {
        const size_t workers = probe_workers(count, chunk);
        std::atomic<size_t> next{0};
        std::once_flag failed;
        std::exception_ptr error;
        auto work = [&](size_t worker) {
            try {
                for (;;) {
                    const size_t first = next.fetch_add(chunk, std::memory_order_relaxed);
                    if (first >= count)
                        break;
                    const size_t end = std::min(count, first + chunk);
                    for (size_t i = first; i < end; ++i)
                        query(i, worker);
                }
            } catch (...) {
                next.store(count, std::memory_order_relaxed);
                std::call_once(failed, [&] { error = std::current_exception(); });
            }
        };
        std::vector<std::jthread> threads;
        for (size_t i = 1; i < workers; ++i)
            threads.emplace_back(work, i);
        work(0);
        threads.clear();
        if (error)
            std::rethrow_exception(error);
    }

    template <class Query> void parallel_probes(size_t count, int samples, Query query) {
        parallel_for_probes(count, std::max(16, 4096 / samples), [&](size_t i, size_t) { query(i); });
    }

} // namespace termin::bake
