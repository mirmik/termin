#ifndef TC_RENDER_ITEM_H
#define TC_RENDER_ITEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "geom/tc_aabb.h"

#include "tgfx/resources/tc_material.h"
#include "tgfx/resources/tc_mesh_registry.h"
#include "tgfx/resources/tc_texture.h"

#ifdef __cplusplus
extern "C" {
#endif

struct tc_shader;

typedef enum tc_render_item_kind {
    TC_RENDER_ITEM_KIND_INVALID = 0,
    TC_RENDER_ITEM_KIND_MESH = 1,
    TC_RENDER_ITEM_KIND_LINE_BATCH = 2,
    TC_RENDER_ITEM_KIND_TEXT_BATCH = 3,
    TC_RENDER_ITEM_KIND_FOLIAGE_BATCH = 4,
    TC_RENDER_ITEM_KIND_WORLD_QUAD = 5,
} tc_render_item_kind;

typedef enum tc_render_item_flags {
    TC_RENDER_ITEM_FLAG_NONE = 0,
    TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX = 1u << 0,
    TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE = 1u << 1,
    TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES = 1u << 2,
    TC_RENDER_ITEM_FLAG_HAS_OVERRIDE_COLOR = 1u << 3,
    TC_RENDER_ITEM_FLAG_HAS_INLINE_UNIFORM = 1u << 4,
    TC_RENDER_ITEM_FLAG_STATIC_BATCH_ELIGIBLE = 1u << 5,
    TC_RENDER_ITEM_FLAG_BATCHED_GEOMETRY = 1u << 6,
    /* Producer guarantees undeformed mesh positions bound this item. Passes
       must also require a vertex transform contract that preserves bounds. */
    TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS = 1u << 7,
    /* Explicit approximate culling policy for skinned meshes: use undeformed
       submesh positions and the model matrix, ignoring the bone pose. This
       does not guarantee containment of the animated geometry. */
    TC_RENDER_ITEM_FLAG_UNDEFORMED_SKINNED_MESH_BOUNDS = 1u << 8,
    /* This instance has a second UV set named lightmap_uv, mapped into
       the active scene's baked diffuse atlas. */
    TC_RENDER_ITEM_FLAG_LIGHTMAPPED = 1u << 9,
    /* Mesh and foliage producers can derive pass eligibility from the
       layout of the captured version. Other producers use their live mask. */
    TC_RENDER_ITEM_FLAG_HAS_COMPONENT_PHASES = 1u << 10,
    /* Undeformed geometry whose shadow depends only on the captured mesh,
       model matrix and shadow camera. Independent of camera visibility. */
    TC_RENDER_ITEM_FLAG_STATIC_SHADOW_CASTER = 1u << 11,
} tc_render_item_flags;

typedef enum tc_render_item_bounds_state {
    TC_RENDER_ITEM_BOUNDS_MISSING = 0,
    TC_RENDER_ITEM_BOUNDS_VALID = 1,
    TC_RENDER_ITEM_BOUNDS_UNSUPPORTED = 2,
    TC_RENDER_ITEM_BOUNDS_INVALID = 3,
} tc_render_item_bounds_state;

typedef enum tc_render_item_source_domain {
    TC_RENDER_ITEM_SOURCE_DOMAIN_NONE = 0,
    TC_RENDER_ITEM_SOURCE_DOMAIN_SCENE = 1,
    /* Further domain ids are owned by render-item source adapters. */
} tc_render_item_source_domain;

typedef struct tc_render_item_source {
    /* Stable identity interpreted by the source adapter. */
    uint64_t domain_id;
    uint64_t namespace_id;
    uint64_t object_id;
    uint32_t generation;
    uint32_t subobject_id;
    /* Frame-snapshot-local adapter metadata. Generic render code must not
       interpret this value. */
    uintptr_t adapter_data;
} tc_render_item_source;

#define TC_RENDER_ITEM_INLINE_UNIFORM_NAME_CAPACITY 64u
#define TC_RENDER_ITEM_INLINE_UNIFORM_DATA_CAPACITY 256u

typedef struct tc_render_item_inline_uniform {
    char name[TC_RENDER_ITEM_INLINE_UNIFORM_NAME_CAPACITY];
    uint32_t size;
    uint8_t data[TC_RENDER_ITEM_INLINE_UNIFORM_DATA_CAPACITY];
} tc_render_item_inline_uniform;

typedef enum tc_render_item_collect_flags {
    TC_RENDER_ITEM_COLLECT_FLAG_NONE = 0,
    TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE = 1u << 0,
} tc_render_item_collect_flags;

typedef struct tc_render_item_vec3 {
    double x;
    double y;
    double z;
} tc_render_item_vec3;

typedef struct tc_render_item_vec4 {
    double x;
    double y;
    double z;
    double w;
} tc_render_item_vec4;

typedef struct tc_render_item_mesh_payload {
    tc_mesh_handle mesh_handle;
    size_t submesh_index;
    const float* skinning_matrices;
    uint32_t skinning_matrix_count;
    /* Borrowed during emit. RenderItemCollection retains this exact version
       for the lifetime of the frame. Clear when changing mesh_handle. */
    const tc_mesh* geometry;
    tc_phase_mask component_phases;
} tc_render_item_mesh_payload;

typedef struct tc_render_item_line_batch_payload {
    /* Borrowed unless the item is stored in termin::RenderItemCollection. */
    const tc_render_item_vec3* points;
    size_t point_count;
    float width;
    int32_t tube_sides;
} tc_render_item_line_batch_payload;

typedef struct tc_render_item_text_batch_payload {
    /* Borrowed unless the item is stored in termin::RenderItemCollection. */
    const char* text;
    /* Borrowed unless the item is stored in termin::RenderItemCollection. */
    const char* font_path;
    tc_render_item_vec3 local_offset;
    tc_render_item_vec3 plane_normal;
    tc_render_item_vec3 text_up;
    tc_render_item_vec4 color;
    float size;
    uint32_t anchor;
    uint32_t orientation;
} tc_render_item_text_batch_payload;

typedef struct tc_render_item_foliage_batch_payload {
    tc_mesh_handle prototype_mesh_handle;
    /* Borrowed unless the item is stored in termin::RenderItemCollection. */
    const char* foliage_uuid;
    /* Same ownership as mesh.geometry, for prototype_mesh_handle. */
    const tc_mesh* geometry;
    tc_phase_mask component_phases;
} tc_render_item_foliage_batch_payload;

typedef enum tc_world_quad_sampling {
    TC_WORLD_QUAD_SAMPLING_LINEAR = 0,
    TC_WORLD_QUAD_SAMPLING_NEAREST = 1,
} tc_world_quad_sampling;

typedef struct tc_render_item_world_quad_payload {
    /* Borrowed during emit, retained by the collection. Handle-only producers
       leave this NULL so the sink selects the current image at emission. */
    const tc_texture* texture;
    tc_texture_handle texture_handle;
    /* Local XZ rectangle. The quad front faces world -Y. */
    float min_x;
    float min_z;
    float max_x;
    float max_z;
    /* Normalized UV rectangle, using Termin's canonical top-left content origin. */
    float u0;
    float v0;
    float u1;
    float v1;
    tc_render_item_vec4 tint;
    int32_t sorting_layer;
    int32_t order_in_layer;
    double spatial_depth;
    uint64_t stable_tie_breaker;
    uint32_t sampling;
} tc_render_item_world_quad_payload;

typedef union tc_render_item_payload {
    tc_render_item_mesh_payload mesh;
    tc_render_item_line_batch_payload line_batch;
    tc_render_item_text_batch_payload text_batch;
    tc_render_item_foliage_batch_payload foliage_batch;
    tc_render_item_world_quad_payload world_quad;
} tc_render_item_payload;

/* Exact image and sampler publications, indexed like the captured phase.
   The collection owns both this table and its non-null entries. */
typedef struct tc_render_item_textures {
    const tc_texture* slots[TC_MATERIAL_MAX_TEXTURES];
} tc_render_item_textures;

typedef struct tc_render_item {
    uint32_t kind;
    uint32_t flags;
    tc_render_item_source source;
    int geometry_id;
    // A producer borrows a phase until emit returns. The collection retains
    // that exact publication, even after the record or phase index disappears.
    // Stand-alone phases without an owner must outlive the collection.
    const tc_material_phase* material_phase;
    // Borrowed during emit. The collection retains this exact publication of
    // material_phase->shader, or selects it at emission if omitted.
    const struct tc_shader* material_shader;
    const tc_render_item_textures* material_textures;
    tc_material_handle material;
    size_t material_phase_index;
    float model_matrix[16];
    tc_aabb world_bounds;
    uint32_t bounds_state;
    tc_render_item_vec4 override_color;
    tc_render_item_inline_uniform inline_uniform;
    tc_render_item_payload payload;
} tc_render_item;

typedef struct tc_render_item_collect_context {
    // Single requested phase, or TC_PHASE_NONE for a pass-neutral snapshot.
    tc_phase_mask phase;
    uint32_t flags;
    uint64_t layer_mask;
    uint64_t render_category_mask;
    const char* debug_pass_name;
    const void* pass_contract;
    const void* scene;
    const void* camera;
    void* user_context;
} tc_render_item_collect_context;

typedef bool (*tc_render_item_emit_fn)(const tc_render_item* item, void* user_data);

typedef struct tc_render_item_sink {
    tc_render_item_emit_fn emit;
    void* user_data;
} tc_render_item_sink;

#ifdef __cplusplus
}
#endif

#endif
