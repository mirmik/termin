#pragma once

#include <algorithm>
#include <cmath>

namespace termin::engine_detail {

    struct FrameCadenceObservation {
        double start_time_ms = 0.0;
        double interval_ms = 0.0;
        double target_interval_ms = 0.0;
        double deadline_lateness_ms = 0.0;
        int missed_intervals = 0;
        double next_scheduled_start_ms = 0.0;
    };

    inline FrameCadenceObservation observe_frame_start(double start_time_ms,
                                                       double previous_start_time_ms,
                                                       double scheduled_start_time_ms,
                                                       double target_interval_ms,
                                                       bool has_previous) {
        FrameCadenceObservation result;
        result.start_time_ms = start_time_ms;
        result.target_interval_ms = target_interval_ms;
        if (!has_previous) {
            result.next_scheduled_start_ms = start_time_ms + target_interval_ms;
            return result;
        }

        result.interval_ms = std::max(0.0, start_time_ms - previous_start_time_ms);
        result.deadline_lateness_ms = std::max(0.0, start_time_ms - scheduled_start_time_ms);
        if (target_interval_ms > 0.0) {
            result.missed_intervals = static_cast<int>(std::floor(result.deadline_lateness_ms / target_interval_ms));
        }
        // Keep small scheduler overruns from accumulating. Never replay a
        // missed tick or schedule a near-zero interval after a long stall.
        const double resynchronized_start = result.deadline_lateness_ms >= target_interval_ms * 0.5
                                                ? start_time_ms : scheduled_start_time_ms;
        result.next_scheduled_start_ms = resynchronized_start + target_interval_ms;
        return result;
    }

    // Follow the compositor's clock using differences only. Callback delivery
    // may itself be delayed by the event pump, so never use its arrival time.
    class PresentationCadence {
    public:
        double adjust(double target, double refresh, double ready_interval) {
            if (refresh != refresh_ || target != target_ || !(ready_interval > 0.0)) {
                *this = {};
                refresh_ = refresh;
                target_ = target;
                return 0.0;
            }
            if (!(refresh > 0.0))
                return 0.0;
            const double cycles = std::round(target / refresh);
            // At or above display rate the readiness gate paces the host.
            // Non-integral ratios have no single stable submission phase.
            if (cycles < 2.0 || std::abs(target - cycles * refresh) > 0.01 * refresh)
                return 0.0;

            const double slip = std::round((ready_interval - target) / refresh);
            const double drift = ready_interval - target - slip * refresh;
            if (std::abs(slip) > 1 || std::abs(drift) > 0.25 * refresh) {
                *this = {};
                return 0.0;
            }
            // Count whole refreshes separately from clock drift. A one-cycle
            // slip marks a submission boundary. Move towards the middle of
            // the slot, ignoring the complementary slip while settling.
            if (slip != 0 && std::abs(error_) < 0.15 * refresh)
                error_ = -slip * 0.5 * refresh;
            else
                error_ = std::clamp(error_ + drift, -0.5 * refresh, 0.5 * refresh);
            const double correction = std::clamp(0.08 * error_, -0.04 * refresh, 0.04 * refresh);
            error_ -= correction;
            return correction;
        }

    private:
        double refresh_ = 0.0;
        double target_ = 0.0;
        double error_ = 0.0;
    };

} // namespace termin::engine_detail
