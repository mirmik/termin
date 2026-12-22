#pragma once

#include "tcplot/scientific_data.h"
#include "tcplot/scientific_data.hpp"

#include <limits>
#include <stdexcept>

namespace tcplot {

    template <class T>
    std::span<const T> checked_plot_span(const T* data, std::size_t count) {
        if ((count != 0 && !data) || count > std::numeric_limits<std::ptrdiff_t>::max() / sizeof(T))
            throw std::invalid_argument("invalid plot array pointer or length");
        return {data, count};
    }

    inline GridView grid_view(const tc_plot_grid_view& view) {
        if (view.rows == 0 || view.columns == 0 || view.count / view.rows != view.columns ||
            view.count % view.rows != 0)
            throw std::invalid_argument("plot grid dimensions do not match the number of values");
        return {checked_plot_span(view.x, view.columns), checked_plot_span(view.y, view.rows),
                checked_plot_span(view.z, view.count)};
    }

    inline ProfileSelection profile_selection(const tc_plot_profile_selection& view) {
        if (view.axis > 1)
            throw std::invalid_argument("invalid profile axis");
        return {static_cast<ProfileAxis>(view.axis), view.step, checked_plot_span(view.indices, view.index_count),
                checked_plot_span(view.coordinates, view.coordinate_count)};
    }

} // namespace tcplot
