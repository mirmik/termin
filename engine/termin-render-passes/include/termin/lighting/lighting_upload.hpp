#pragma once

#include <cstdint>
#include "termin/lighting/shadow.hpp"

namespace termin {
    // Separate physical sampler count from virtual maps in termin_shadow_data.slang.
    constexpr int MAX_SHADOW_TEXTURES = 16;
    constexpr int MAX_SHADOW_MAPS = 128;
    constexpr int MAX_CASCADES = 4;
    constexpr int SHADOW_MAP_TEXTURE_UNIT_START = 8;
    constexpr uint32_t SHADOW_BLOCK_STD140_SIZE = 32u + 112u * MAX_SHADOW_MAPS + 64u * sizeof(int);
    static_assert(SHADOW_BLOCK_STD140_SIZE <= 16384);
} // namespace termin
