#pragma once

#include "core/tc_baked_lighting.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tc_baked_lighting_file {
    tc_sky_visibility field;
    tc_lightmap_binding* bindings;
    size_t binding_count;
    unsigned char digest[32]; // SHA-256 of the complete file as stored on disk.
} tc_baked_lighting_file;

// On success the caller owns the arrays, UUIDs and UVs. If the optional
// 32-byte digest matches the complete file, succeed with an empty output.
bool tc_baked_lighting_file_read(const char* path, tc_baked_lighting_file* out, const unsigned char* previous_digest);
void tc_baked_lighting_file_free(tc_baked_lighting_file* file);

// Shared by the file reader and the in-memory constructor after checking grid dimensions.
bool tc_baked_lighting_valid_bsp(const tc_sky_visibility* field);
bool tc_baked_lighting_valid_volume_bounds(const tc_probe_volume* volume);

#ifdef __cplusplus
}
#endif
