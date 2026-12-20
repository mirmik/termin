#pragma once

#include "atmosphere_field.hpp"

#include <termin/render/cloud_shadow_pass.hpp>

namespace termin::atmosphere_detail {
    struct Sunlight {
        float local_step_size;
        int show_sample_count;
        int padding;
        int sun;
        float light_distance;
        int light_steps;
        int stage;
        int skip_empty;
    };
    static_assert(sizeof(Sunlight) == 32);

    // Per-view snapshot. The shadow map and coverage texture are borrowed
    // from the CloudShadowPass also connected to the transparent pass.
    struct SurfaceAtmosphere {
        float orthographic_axis[3], max_distance;
        float step_size, padding[3];
        Sunlight sun;
        Field field;
    };
    static_assert(sizeof(SurfaceAtmosphere) == 432);

    class SurfaceAtmosphereResource final : public FrameGraphResource {
    public:
        SurfaceAtmosphere params{};
        const CloudShadowResource* clouds = nullptr;
        const char* resource_type() const override {
            return "sunlit_atmosphere";
        }
    };
} // namespace termin::atmosphere_detail
