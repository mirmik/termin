#include <tc_profiler.h>
#include <tcbase/profiler_scope.hpp>
#include <termin/engine/engine_core.hpp>

#include <array>
#include <cstdio>
#include <memory>

int main() {
    using Capture = std::unique_ptr<tc_profiler_capture, decltype(&tc_profiler_capture_destroy)>;
    Capture ring(tc_profiler_capture_create(8), tc_profiler_capture_destroy);
    if (!ring) return 1;
    tc_profiler_capture_set_active(ring.get(), true);
    tc_profiler_capture_set_profiling(ring.get(), true);

    // Explicit host timestamps in ms. CPU work still uses the real clock.
    termin::EngineHostFrameCadenceTracker clock;
    for (double start : std::array{100.0, 112.5, 137.5, 147.5, 900.0}) {
        if (start == 900.0) clock.reset();
        termin::EngineHostFrameScope frame(clock.observe(start, 10.0));
        tc::ProfilerScope batch("Batch");
        for (int i = 0; i < 2; ++i) {
            tc::ProfilerScope item("Item");
        }
    }

    tc_profiler_capture_set_active(ring.get(), false);
    if (tc_profiler_capture_count(ring.get()) != 5) return 2;
    for (int i = 0; i < 5; ++i) {
        tc_profiler_frame_summary sample{};
        const auto* frame = tc_profiler_capture_at(ring.get(), i);
        if (!frame || !tc_profiler_capture_summary_at(ring.get(), i, 1.25, &sample)) return 3;
        if (frame->section_count != 2 || frame->sections[1].call_count != 2) return 4;
        std::printf("%.1f  %.1f  %.1f  %d  %s\n",
                    sample.start_time_ms, sample.interval_ms, sample.deadline_lateness_ms,
                    sample.missed_intervals, sample.hitch ? "hitch" : "-");
    }
    tc_profiler_statistics stats{};
    if (!tc_profiler_capture_statistics(ring.get(), -1, -1, 1.25, &stats)) return 5;
    std::printf("frames %d   p50 %.2f   p95 %.2f   p99 %.2f\n",
                stats.frame_count, stats.interval_p50_ms, stats.interval_p95_ms, stats.interval_p99_ms);
    return stats.hitch_count == 1 && stats.interval_p50_ms == 12.5 ? 0 : 6;
}
