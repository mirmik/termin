#pragma once

#include <tc_types.h>

#ifdef __cplusplus
extern "C" {
#endif

// World Z is up. Horizontal offset is the displacement of the pattern at
// t=0 in metres. Velocity is in m/s, noise_scale is the repeat period in m.
// Coverage 0 and 1 are exactly empty and uniform. Density is extinction in 1/m.
typedef struct tc_cloud_layer {
    float bottom, top;
    float feather; // Fraction of each half-height reserved for the edge fade, [0,1].
    float coverage;
    float density;
    float noise_scale;
    float offset[2];
    float velocity[2];
} tc_cloud_layer;

typedef struct tc_atmosphere_region {
    float center[3];
    float radii[3];
    float feather; // Fraction of each radius reserved for the edge fade, [0,1].
} tc_atmosphere_region;

enum {
    TC_ATMOSPHERE_LOWER = 1,
    TC_ATMOSPHERE_UPPER = 2,
};

// Pure scene data. No implicit clock, view-specific quality settings or GPU handles.
typedef struct tc_atmosphere {
    double time_seconds;
    float scattering_color[3]; // Linear RGB, the limiting radiance at infinite optical depth.
    tc_cloud_layer lower;
    tc_cloud_layer upper;
    tc_atmosphere_region local_fog;
    float local_density;
    float local_emission[3]; // Linear radiance per metre, independent of local_density and sunlight.
    tc_atmosphere_region gap;
    uint32_t gap_layers; // Bit mask. The gap never removes local fog.
} tc_atmosphere;

// Defaults are valid and transparent.
TC_API void tc_atmosphere_init(tc_atmosphere* atmosphere);
TC_API bool tc_atmosphere_validate(const tc_atmosphere* atmosphere);

#ifdef __cplusplus
}
#endif
