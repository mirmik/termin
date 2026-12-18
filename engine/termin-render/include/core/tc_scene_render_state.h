// tc_scene_render_state.h - Render scene state extension (lighting, skybox, background)
#ifndef TC_SCENE_RENDER_STATE_H
#define TC_SCENE_RENDER_STATE_H

#include "core/tc_atmosphere.h"
#include "core/tc_baked_lighting.h"
#include "core/tc_entity_pool.h"
#include "core/tc_scene_extension.h"
#include "core/tc_scene_lighting.h"
#include "core/tc_scene_pool.h"
#include "core/tc_scene_skybox.h"
#include <geom/tc_color.h>
#include <stdint.h>
#include <tgfx/resources/tc_mesh.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tc_scene_render_state {
    tc_scene_lighting lighting;
    tc_scene_skybox skybox;
    tc_srgb_color background_color;
    tc_baked_lighting_handle baked_lighting;
    const tc_baked_lighting* baked_version;
    struct tc_scene_lightmaps* lightmaps;
    bool has_atmosphere;
    tc_atmosphere atmosphere;
} tc_scene_render_state;

// Register builtin render-state extension type in scene-extension registry.
// Safe to call multiple times.
TC_API void tc_scene_render_state_extension_init(void);

// Access render-state extension instance from scene.
TC_API tc_scene_render_state* tc_scene_render_state_get(tc_scene_handle scene);

// Ensure render-state extension is attached to scene.
TC_API bool tc_scene_render_state_ensure(tc_scene_handle scene);

// Borrowed until the next scene edit. Setter copies validated data, NULL detaches.
TC_API const tc_atmosphere* tc_scene_get_atmosphere(tc_scene_handle scene);
TC_API bool tc_scene_set_atmosphere(tc_scene_handle scene, const tc_atmosphere* atmosphere);
// Explicit application time. Seeking backwards and negative times are supported.
TC_API bool tc_scene_set_atmosphere_time(tc_scene_handle scene, double seconds);

// The scene owns the record and pins the version selected at attachment.
// Reattach to pick up a reimport. The getter returns a weak record handle.
// The read returns an independent snapshot, released by tc_baked_lighting_read_release.
TC_API bool tc_scene_set_baked_lighting(tc_scene_handle scene, tc_baked_lighting_handle handle);
TC_API tc_baked_lighting_handle tc_scene_get_baked_lighting(tc_scene_handle scene);
TC_API const tc_baked_lighting* tc_scene_baked_lighting_read(tc_scene_handle scene);

// Getter borrows until scene destruction or replacement. Setter copies the field
// and assigns a process-wide revision. Pass NULL to detach a previous bake.
TC_API const tc_sky_visibility* tc_scene_get_sky_visibility(tc_scene_handle h);
TC_API bool tc_scene_set_sky_visibility(tc_scene_handle h, const tc_sky_visibility* field);
// Atomically replace probes, atlas and UV bindings. Failure leaves the previous bake intact.
TC_API bool tc_scene_set_sky_visibility_with_lightmaps(tc_scene_handle h,
                                                       const tc_sky_visibility* field,
                                                       const tc_lightmap_binding* bindings,
                                                       size_t binding_count);

// Owner: pin resident inputs for uncached static receivers. NULL filter accepts
// all resident sources. No loads are initiated. NULL plan means no work.
typedef struct tc_lightmap_plan tc_lightmap_plan;
TC_API tc_lightmap_plan* tc_scene_plan_lightmaps(tc_scene_handle scene,
                                                  bool (*include_mesh)(tc_mesh_handle, void*), void* user);
// Worker: single use, never touches the scene. Cancellation discards the batch.
TC_API bool tc_lightmap_plan_build(tc_lightmap_plan* plan, bool (*cancelled)(void*), void* user);
// Owner: adopt only still-current results. Returns the number of updated cache
// entries, including incompatible inputs. Free the plan even after publication.
TC_API size_t tc_lightmap_plan_publish(tc_lightmap_plan* plan);
TC_API void tc_lightmap_plan_free(tc_lightmap_plan* plan);

// Owner: visit cached UV meshes whose source version is still current.
// Both handles are borrowed. Does not load or build missing geometry.
TC_API void tc_scene_visit_lightmap_meshes(tc_scene_handle scene,
                                            void (*visit)(tc_mesh_handle source, tc_mesh_handle derived, void*),
                                            void* user);

// During serial scene collection, resolve UVs for the exact geometry held by
// the caller. A missing or incompatible binding leaves the section unchanged.
// The derived mesh is borrowed until this receiver changes geometry or the
// scene replaces the bake. Retain its data when emitting a frame item.
TC_API tc_mesh_handle tc_scene_get_lightmap_mesh_for_geometry(tc_entity_handle entity,
                                                              const tc_mesh* geometry,
                                                              size_t* submesh_index);
// Convenience for the current resident version. Does not initiate loading.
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
