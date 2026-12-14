// tc_scene_render_state.h - Render scene state extension (lighting, skybox, background)
#ifndef TC_SCENE_RENDER_STATE_H
#define TC_SCENE_RENDER_STATE_H

#include "core/tc_entity_pool.h"
#include "core/tc_scene_extension.h"
#include "core/tc_scene_lighting.h"
#include "core/tc_scene_pool.h"
#include "core/tc_scene_skybox.h"
#include <geom/tc_color.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Derived lighting is owned by the scene, separate from the authored settings.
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
} tc_sky_visibility;

// Input borrowed for one call. UVs are float2 per corner, in draw order of
// all nonempty sections. The source mesh and its UV0 remain unchanged.
typedef struct tc_lightmap_binding {
    tc_entity_handle entity;
    tc_mesh_handle mesh;
    const float* uvs;
    size_t corner_count;
} tc_lightmap_binding;

typedef struct tc_scene_render_state {
    tc_scene_lighting lighting;
    tc_scene_skybox skybox;
    tc_srgb_color background_color;
    tc_sky_visibility sky_visibility;
    struct tc_scene_lightmaps* lightmaps;
} tc_scene_render_state;

// Register builtin render-state extension type in scene-extension registry.
// Safe to call multiple times.
TC_API void tc_scene_render_state_extension_init(void);

// Access render-state extension instance from scene.
TC_API tc_scene_render_state* tc_scene_render_state_get(tc_scene_handle scene);

// Ensure render-state extension is attached to scene.
TC_API bool tc_scene_render_state_ensure(tc_scene_handle scene);

// Getter borrows until scene destruction or replacement. Setter copies the field
// and assigns a process-wide revision. Pass NULL to detach a previous bake.
TC_API const tc_sky_visibility* tc_scene_get_sky_visibility(tc_scene_handle h);
TC_API bool tc_scene_set_sky_visibility(tc_scene_handle h, const tc_sky_visibility* field);
// Atomically replace probes, atlas and all instance meshes. Failure leaves the previous bake intact.
TC_API bool tc_scene_set_sky_visibility_with_lightmaps(tc_scene_handle h,
                                                       const tc_sky_visibility* field,
                                                       const tc_lightmap_binding* bindings,
                                                       size_t binding_count);
// Borrowed render-only mesh. Invalid on a missing or stale binding. On success
// the section index is remapped if the source included empty sections.
TC_API tc_mesh_handle tc_scene_get_lightmap_mesh_version(tc_entity_handle entity, tc_mesh_handle source,
                                                         uint32_t version, size_t* submesh_index);
TC_API tc_mesh_handle tc_scene_get_lightmap_mesh(tc_entity_handle entity,
                                                 tc_mesh_handle source,
                                                 size_t* submesh_index);

// Render-state scene API (moved from tc_scene.h)
TC_API void tc_scene_set_background_srgb_color(tc_scene_handle h, tc_srgb_color color);
TC_API void tc_scene_get_background_srgb_color(tc_scene_handle h, tc_srgb_color* out_color);

TC_API tc_scene_skybox* tc_scene_get_skybox(tc_scene_handle h);
TC_API void tc_scene_set_skybox_type(tc_scene_handle h, int type);
TC_API int tc_scene_get_skybox_type(tc_scene_handle h);
TC_API void tc_scene_set_skybox_srgb_color(tc_scene_handle h, tc_srgb_color color);
TC_API void tc_scene_get_skybox_srgb_color(tc_scene_handle h, tc_srgb_color* out_color);
TC_API void tc_scene_set_skybox_top_srgb_color(tc_scene_handle h, tc_srgb_color color);
TC_API void tc_scene_get_skybox_top_srgb_color(tc_scene_handle h, tc_srgb_color* out_color);
TC_API void tc_scene_set_skybox_horizon_srgb_color(tc_scene_handle h, tc_srgb_color color);
TC_API void tc_scene_get_skybox_horizon_srgb_color(tc_scene_handle h, tc_srgb_color* out_color);
TC_API void tc_scene_set_skybox_bottom_srgb_color(tc_scene_handle h, tc_srgb_color color);
TC_API void tc_scene_get_skybox_bottom_srgb_color(tc_scene_handle h, tc_srgb_color* out_color);
TC_API void tc_scene_set_skybox_top_exponent(tc_scene_handle h, float exponent);
TC_API float tc_scene_get_skybox_top_exponent(tc_scene_handle h);
TC_API void tc_scene_set_skybox_bottom_exponent(tc_scene_handle h, float exponent);
TC_API float tc_scene_get_skybox_bottom_exponent(tc_scene_handle h);
TC_API void tc_scene_set_skybox_mesh(tc_scene_handle h, tc_mesh_handle mesh);
TC_API tc_mesh_handle tc_scene_get_skybox_mesh(tc_scene_handle h);
TC_API void tc_scene_set_skybox_material(tc_scene_handle h, tc_material_handle material);
// The scene owns the material. The getter returns a weak handle.
TC_API tc_material_handle tc_scene_get_skybox_material(tc_scene_handle h);

TC_API tc_scene_lighting* tc_scene_get_lighting(tc_scene_handle h);
TC_API void tc_scene_set_ambient_srgb_color(tc_scene_handle h, tc_srgb_color color, float intensity);
TC_API void tc_scene_set_shadow_settings(tc_scene_handle h, int method, float softness, float bias);

#ifdef __cplusplus
}
#endif

#endif // TC_SCENE_RENDER_STATE_H
