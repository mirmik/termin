#include "frame_cadence.hpp"

#include <cmath>
#include <iostream>

namespace {

    bool close_to(double left, double right) {
        return std::abs(left - right) < 1e-9;
    }

} // namespace

int main() {
    using termin::engine_detail::observe_frame_start;
    using termin::engine_detail::PresentationCadence;

    const auto first = observe_frame_start(100.0, 0.0, 100.0, 16.0, false);
    if (!close_to(first.interval_ms, 0.0) || !close_to(first.deadline_lateness_ms, 0.0) ||
        !close_to(first.next_scheduled_start_ms, 116.0)) {
        std::cerr << "first cadence observation is not neutral\n";
        return 1;
    }

    const auto on_time = observe_frame_start(116.0, 100.0, 116.0, 16.0, true);
    if (!close_to(on_time.interval_ms, 16.0) || on_time.missed_intervals != 0 ||
        !close_to(on_time.next_scheduled_start_ms, 132.0)) {
        std::cerr << "on-time cadence observation is incorrect\n";
        return 1;
    }

    auto deadline = on_time.next_scheduled_start_ms;
    for (int i = 0; i < 1000; ++i) {
        const auto wake = observe_frame_start(deadline + 0.1, deadline - 15.9, deadline, 16.0, true);
        if (!close_to(wake.deadline_lateness_ms, 0.1) ||
            !close_to(wake.next_scheduled_start_ms, 132.0 + (i + 1) * 16.0)) {
            std::cerr << "small wake-up delays accumulated into the next deadline\n";
            return 1;
        }
        deadline = wake.next_scheduled_start_ms;
    }

    const auto stalled = observe_frame_start(147.0, 116.0, 132.0, 16.0, true);
    if (!close_to(stalled.next_scheduled_start_ms, 163.0) || !close_to(stalled.interval_ms, 31.0)) {
        std::cerr << "a stall would produce a catch-up tick\n";
        return 1;
    }

    const auto late = observe_frame_start(151.0, 116.0, 132.0, 16.0, true);
    if (!close_to(late.interval_ms, 35.0) || !close_to(late.deadline_lateness_ms, 19.0) || late.missed_intervals != 1 ||
        !close_to(late.next_scheduled_start_ms, 167.0)) {
        std::cerr << "late cadence observation did not preserve pre-resync lateness\n";
        return 1;
    }

    const auto unlimited = observe_frame_start(151.5, 151.0, 151.5, 0.0, true);
    if (!close_to(unlimited.interval_ms, 0.5) || !close_to(unlimited.target_interval_ms, 0.0) ||
        unlimited.missed_intervals != 0 || !close_to(unlimited.next_scheduled_start_ms, 151.5)) {
        std::cerr << "unlimited cadence should not invent a frame deadline\n";
        return 1;
    }
    constexpr double refresh = 1.0 / 120.0;
    constexpr double target = 2 * refresh;
    PresentationCadence phase;
    for (int i = 0; i < 2; ++i) {
        if (phase.adjust(target, refresh, target) != 0) {
            std::cerr << "unexpected adjustment on a stable cadence\n";
            return 1;
        }
    }
    for (double slip : {-refresh, refresh}) {
        phase = {};
        phase.adjust(target, refresh, target);
        double total = phase.adjust(target, refresh, target + slip);
        if (total * slip >= 0.0) {
            std::cerr << "incorrect direction after a missed refresh\n";
            return 1;
        }
        total += phase.adjust(target, refresh, target - slip);
        for (int i = 0; i < 120; ++i) {
            const double adjustment = phase.adjust(target, refresh, target);
            if (std::abs(adjustment) > 0.05 * refresh) {
                std::cerr << "excessive correction to a single frame\n";
                return 1;
            }
            total += adjustment;
        }
        if (std::abs(total + 0.5 * slip) > 0.001 * refresh) {
            std::cerr << "complementary slip cancelled the phase correction\n";
            return 1;
        }
    }
    phase = {};
    phase.adjust(target, refresh, target);
    double total = 0;
    for (int i = 0; i < 600; ++i) {
        // The compositor reports integer milliseconds, here at 119.88 Hz.
        const auto stamp = [](int frame) { return std::round(frame * 2000.0 / 119.88); };
        total += phase.adjust(target, refresh, (stamp(i + 1) - stamp(i)) * 0.001);
    }
    if (std::abs(total - 0.010) > 0.001) {
        std::cerr << "did not track display clock drift\n";
        return 1;
    }
    for (const double period : {0.0, target, 1.0 / 144}) {
        phase.adjust(target, period, target);
        if (phase.adjust(target, period, target + 0.001) != 0) {
            std::cerr << "unexpected correction without an integral refresh ratio\n";
            return 1;
        }
    }
    return 0;
}
