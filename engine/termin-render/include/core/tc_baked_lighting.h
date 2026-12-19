#pragma once

#include <tc_types.h>
#include <tcbase/tc_binding_types.h>
#include <tcbase/tc_resource_store.h>

#ifdef __cplusplus
extern "C" {
#endif

TC_DEFINE_HANDLE(tc_baked_lighting_handle)
typedef struct tc_baked_lighting tc_baked_lighting;
typedef struct tc_probe_volume tc_probe_volume;

// The descriptors share the 16 KiB lighting block with clusters and contacts.
#define TC_MAX_LIGHT_PROBE_VOLUMES 8

// In local unit-cell coordinates the negative child is selected when
// dot(plane.xyz, p) + plane.w < 0. A reference below 256 is a corner mask
// (bit x + 2*y + 4*z), otherwise it selects node (reference - 256).
// Child nodes precede their parent. A traversal visits at most 16 nodes.
typedef struct tc_probe_bsp_node {
    float plane[4];
    uint32_t negative, positive;
} tc_probe_bsp_node;

// Sky visibility is UNORM8, x contiguous, then y, then z. Origin is the first probe.
// Optional diffuse light, including Lambertian 1/pi before receiver albedo and
// AO, is either a linear RGB triplet (indirect) or four linear RGB triplets
// per probe (sh). The SH order is DC, X, Y, Z in world space. All components
// must be finite. Only the directional X, Y, Z coefficients may be negative.
typedef struct tc_sky_visibility {
    const uint8_t* values;
    uint32_t size_x, size_y, size_z;
    float origin[3];
    float spacing;
    uint64_t revision;
    const float* indirect;
    const float* sh;
    // Optional [height, width, 4] float32. Visibility, then full linear diffuse RGB.
    const float* lightmap;
    uint32_t lightmap_width, lightmap_height;
    // Optional SH visibility masks. Roots use the same indexing as values.
    // Uncut cells and unused boundary entries have all eight bits set.
    const uint32_t* bsp_roots;
    const tc_probe_bsp_node* bsp_nodes;
    uint32_t bsp_node_count;
    // Optional SH grids in decreasing priority, finest first. Each local
    // grid has its own visibility tree and no lightmap or nested volumes.
    const tc_probe_volume* volumes;
    uint32_t volume_count;
} tc_sky_visibility;

struct tc_probe_volume {
    tc_sky_visibility grid;
    float lower[3], upper[3]; // full weight inside this world-space box
    float blend_distance;     // smooth fade outside the box, in metres
};

// Manual creation copies the UUID and float2 UVs in draw order of nonempty sections.
// No live entity or mesh is needed to install a binding.
typedef struct tc_lightmap_binding {
    const char* entity_uuid;
    const float* uvs;
    size_t corner_count;
} tc_lightmap_binding;

// As with other resource stores, serialize shutdown against registry operations.
// Detached reads remain valid across shutdown and initialization of a new epoch.
TC_API void tc_baked_lighting_init(void);
TC_API void tc_baked_lighting_shutdown(void);

// Each successful create/load owns one record reference. Loading the same
// absolute path shares the live record. Changed files publish a new version.
// A missing file returns an invalid handle and sets *missing without logging.
TC_API tc_baked_lighting_handle tc_baked_lighting_load_file(const char* path, bool* missing);
TC_API tc_baked_lighting_handle tc_baked_lighting_create(const tc_sky_visibility* field,
                                                         const tc_lightmap_binding* bindings,
                                                         size_t count);
TC_API bool tc_baked_lighting_acquire(tc_baked_lighting_handle handle);
TC_API void tc_baked_lighting_release(tc_baked_lighting_handle handle);
TC_API bool tc_baked_lighting_info(tc_baked_lighting_handle handle, tc_resource_record_info* out);
TC_API size_t tc_baked_lighting_count(void);
// Diagnostics only. The visitor sees a metadata copy valid during this call.
// No store lock is held during the callback. Records can disappear between visits.
typedef void (*tc_baked_lighting_visitor)(const tc_resource_record_info* info, void* user);
TC_API void tc_baked_lighting_inspect(tc_baked_lighting_visitor visit, void* user);

// The field, bindings and all their arrays are borrowed from an immutable read.
// No live scene, file, mesh or record is required to keep a read alive.
TC_API const tc_baked_lighting* tc_baked_lighting_read(tc_baked_lighting_handle handle);
TC_API const tc_baked_lighting* tc_baked_lighting_read_retain(const tc_baked_lighting* data);
TC_API void tc_baked_lighting_read_release(const tc_baked_lighting* data);
TC_API const tc_sky_visibility* tc_baked_lighting_field(const tc_baked_lighting* data);
TC_API const tc_lightmap_binding* tc_baked_lighting_bindings(const tc_baked_lighting* data, size_t* count);

#ifdef __cplusplus
}
#endif
