#pragma once

#include <cstddef>

namespace tc::detail {
    // Borrow the registry's keys directly, never a temporary kinds() vector.
    template <class Map>
    size_t list_names(const Map& kinds, const char** out_names, size_t max_count) {
        if (out_names && max_count) {
            size_t index = 0;
            for (const auto& entry : kinds) {
                out_names[index++] = entry.first.c_str();
                if (index == max_count)
                    break;
            }
        }
        return kinds.size();
    }
}
