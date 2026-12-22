// axes.cpp - Tick placement / formatting.

#include "tcplot/axes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace tcplot {
    namespace axes {

        std::vector<double> nice_ticks(double lo, double hi, int max_ticks) {
            std::vector<double> out;
            if (hi <= lo) {
                out.push_back(lo);
                return out;
            }

            const double span = hi - lo;
            const double rough_step = span / std::max(max_ticks - 1, 1);

            // Round step to a nice multiple of a power of ten.
            const double exp = std::floor(std::log10(rough_step));
            const double base = std::pow(10.0, exp);
            if (!(base > 0) || !std::isfinite(base))
                return {lo, hi};
            const double normalized = rough_step / base;

            double nice_step;
            if (normalized <= 1.0) {
                nice_step = base;
            } else if (normalized <= 2.0) {
                nice_step = 2.0 * base;
            } else if (normalized <= 5.0) {
                nice_step = 5.0 * base;
            } else {
                nice_step = 10.0 * base;
            }

            if (!std::isfinite(nice_step) || lo + nice_step == lo || hi - nice_step == hi)
                return {lo, hi};
            const double start = std::floor(lo / nice_step) * nice_step;
            const double eps = nice_step * 0.001;

            double v = start;
            // The Python version iterates until `v <= hi + eps`; mirror that.
            // Use a bounded loop to protect against accidental infinite
            // iteration on pathological inputs (NaN, huge span).
            int safety = 0;
            while (std::isfinite(v) && v <= hi + eps && safety < 100000) {
                if (v >= lo - eps) {
                    // Preserve small steps and avoid scaling a large epoch
                    // through a larger, less precise intermediate.
                    if (nice_step >= 1e-12 && std::abs(v) < 1e4)
                        out.push_back(std::round(v * 1e12) / 1e12);
                    else
                        out.push_back(v);
                }
                v += nice_step;
                safety++;
            }
            return out;
        }

        std::string format_tick(double value) {
            return format_tick(value, 0);
        }

        std::string format_tick(double value, double spacing) {
            if (value == 0.0) {
                return "0";
            }
            const double abs_val = std::abs(value);
            char buf[64];
            const bool scientific = abs_val >= 1e6 || abs_val < 1e-3;
            if (spacing > 0 && std::isfinite(spacing) && std::isfinite(abs_val)) {
                const int digits = static_cast<int>(std::floor(std::log10(abs_val)) -
                                                    std::floor(std::log10(spacing))) + 1;
                if (digits > (scientific ? 3 : 6)) {
                    std::snprintf(buf, sizeof(buf), "%.*g",
                                  std::min(digits, std::numeric_limits<double>::max_digits10), value);
                    return buf;
                }
            }
            if (scientific) {
                std::snprintf(buf, sizeof(buf), "%.2e", value);
                return buf;
            }
            // "%.6g" matches Python's f"{value:.6g}" — includes trimming of
            // insignificant trailing zeros in the mantissa.
            std::snprintf(buf, sizeof(buf), "%.6g", value);
            return buf;
        }

    } // namespace axes
} // namespace tcplot
