#pragma once

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace termin::bake {

    template <class Query> void parallel_probes(size_t count, int samples, Query query) {
        const size_t chunk = std::max(16, 4096 / samples);
        const size_t workers = std::min<size_t>(std::thread::hardware_concurrency(), 1 + count / (4 * chunk));
        std::atomic<size_t> next{0};
        auto work = [&] {
            for (;;) {
                const size_t first = next.fetch_add(chunk, std::memory_order_relaxed);
                if (first >= count)
                    break;
                const size_t end = std::min(count, first + chunk);
                for (size_t i = first; i < end; ++i)
                    query(i);
            }
        };
        std::vector<std::jthread> threads;
        for (size_t i = 1; i < workers; ++i)
            threads.emplace_back(work);
        work();
    }

} // namespace termin::bake
