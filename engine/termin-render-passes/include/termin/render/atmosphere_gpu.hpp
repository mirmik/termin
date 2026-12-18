#pragma once

#include <core/tc_atmosphere.h>

namespace termin::atmosphere_detail {
    struct Layer {
        float bottom, top, feather, density;
        float inverse_scale, coverage, shift_x, shift_y;
    };

    struct Region {
        float center[3], feather;
        float radii[3];
        uint32_t flags; // Layer mask for the gap, shape for local volumes.
    };
    static_assert(sizeof(Layer) == 32 && sizeof(Region) == 32);

    struct Volume {
        Region region;
        float scattering[3], density;
        float emission[3], min_step;
    };
    static_assert(sizeof(Volume) == 64);

    // Mirrors TerminAtmosphere in termin_atmosphere.slang. Wind phase is
    // reduced once in double precision for every consumer of this field.
    struct Field {
        float scattering_color[3];
        uint32_t volume_count;
        Layer lower, upper;
        Region gap;
        Volume volumes[TC_ATMOSPHERE_MAX_VOLUMES];
    };
    static_assert(sizeof(Field) == 368);
} // namespace termin::atmosphere_detail
