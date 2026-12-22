#pragma once

#include <cmath>

namespace tcplot::detail {

    // a and b are finite and distinct. Halving first keeps opposite extremes
    // representable on platforms where long double is also binary64.
    inline double axis_fraction(double value, double a, double b) {
        const double span = b - a;
        const double offset = value - a;
        if (std::isfinite(span) && std::isfinite(offset))
            return offset / span;
        return (value * 0.5 - a * 0.5) / (b * 0.5 - a * 0.5);
    }

} // namespace tcplot::detail
