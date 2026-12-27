// tc_mesh.h - Mesh data structures with flexible vertex layouts
#pragma once

#include "tgfx/tgfx_api.h"
#include <geom/tc_aabb.h>
#include <stdbool.h>
#include <stdint.h>
#include <tcbase/tc_binding_types.h>
#include <tcbase/tc_resource.h>
#include <tcbase/types/geom_types.h>
#include <tgfx/tgfx_types.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Mesh handle - safe reference to mesh in pool
// ============================================================================

TC_DEFINE_HANDLE(tc_mesh_handle)

// ============================================================================
// Vertex layout types — typedef from tgfx
// ============================================================================

typedef tgfx_attrib_type tc_attrib_type;
typedef tgfx_draw_mode tc_draw_mode;
typedef tgfx_vertex_attrib tc_vertex_attrib;
typedef tgfx_vertex_layout tc_vertex_layout;

#define TC_ATTRIB_FLOAT32 TGFX_ATTRIB_FLOAT32
#define TC_ATTRIB_INT32 TGFX_ATTRIB_INT32
#define TC_ATTRIB_UINT32 TGFX_ATTRIB_UINT32
#define TC_ATTRIB_INT16 TGFX_ATTRIB_INT16
#define TC_ATTRIB_UINT16 TGFX_ATTRIB_UINT16
#define TC_ATTRIB_INT8 TGFX_ATTRIB_INT8
#define TC_ATTRIB_UINT8 TGFX_ATTRIB_UINT8

#define TC_DRAW_TRIANGLES TGFX_DRAW_TRIANGLES
#define TC_DRAW_LINES TGFX_DRAW_LINES

#define TC_ATTRIB_NAME_MAX TGFX_ATTRIB_NAME_MAX
#define TC_VERTEX_ATTRIBS_MAX TGFX_VERTEX_ATTRIBS_MAX
#define TC_SUBMESH_NAME_MAX 64

// ============================================================================
// Mesh data
// ============================================================================

typedef struct tc_submesh {
    uint32_t first_index;
    uint32_t index_count;
    int32_t vertex_offset;
    uint32_t material_slot;
    uint8_t draw_mode;
    char name[TC_SUBMESH_NAME_MAX];
} tc_submesh;

// Immutable publication metadata. Record owners and the current catalog
// name are queried separately with tc_mesh_get_info.
typedef struct tc_mesh_version_header {
    char uuid[TC_UUID_SIZE];
    const char* name;
    uint32_t version;
    bool is_loaded;
} tc_mesh_version_header;

typedef struct tc_mesh {
    tc_mesh_version_header header;
    tc_mesh_handle handle; // exact generation, independent of slot reuse
    const struct tc_resource_snapshot* _snapshot;
    const void* vertices; // raw vertex data blob
    size_t vertex_count;
    const uint32_t* indices;     // indices (3 per triangle or 2 per line)
    size_t index_count;          // total indices
    const tc_submesh* submeshes; // owned draw sections/material slots
    size_t submesh_count;
    tc_vertex_layout layout;
    uint8_t draw_mode;                  // tc_draw_mode (TC_DRAW_TRIANGLES or TC_DRAW_LINES)
    struct tc_mesh_query_cache* _cache; // private, shared only for the same buffers and ranges
    // Local-space deltas, target-major [target][vertex]. A missing semantic
    // has zero deltas. Mesh defaults apply unless a node overrides them.
    size_t morph_target_count;
    const tc_vec3f* morph_positions;
    const tc_vec3f* morph_normals;
    const float* morph_weights;
} tc_mesh;

// ============================================================================
// Mesh query types
// ============================================================================

typedef struct tc_mesh_ray {
    tc_vec3f origin;
    tc_vec3f direction;
    float t_min;
    float t_max;
} tc_mesh_ray;

typedef struct tc_mesh_hit {
    float t;
    tc_vec3f position;
    tc_vec3f normal;
    tc_vec3f barycentric;
    uint32_t triangle_index;
    uint32_t indices[3];
} tc_mesh_hit;

typedef struct tc_mesh_surface_edge_hit {
    tc_vec3f point;
    uint32_t indices[2];
    float distance;
    int32_t side;
} tc_mesh_surface_edge_hit;

typedef struct tc_mesh_surface_edge_query {
    uint32_t start_triangle;
    tc_vec3f point;
    tc_vec3f normal;
    tc_vec3f up;
    tc_vec3f metric;
    bool use_direction_filter;
    tc_vec3f edge_direction;
    float max_angle_degrees;
} tc_mesh_surface_edge_query;

// ============================================================================
// Mesh helper functions
// ============================================================================

// Calculate total vertex data size
static inline size_t tc_mesh_vertices_size(const tc_mesh* mesh) {
    return mesh->vertex_count * mesh->layout.stride;
}

// Calculate total index data size
static inline size_t tc_mesh_indices_size(const tc_mesh* mesh) {
    return mesh->index_count * sizeof(uint32_t);
}

// Get triangle count
static inline size_t tc_mesh_triangle_count(const tc_mesh* mesh) {
    return mesh->index_count / 3;
}

// ============================================================================
// Vertex layout functions — redirect to tgfx
// ============================================================================

#define tc_attrib_type_size tgfx_attrib_type_size
#define tc_vertex_layout_init tgfx_vertex_layout_init
#define tc_vertex_layout_add tgfx_vertex_layout_add
#define tc_vertex_layout_find tgfx_vertex_layout_find

// ============================================================================
// Predefined layouts — redirect to tgfx
// ============================================================================

#define tc_vertex_layout_pos tgfx_vertex_layout_pos
#define tc_vertex_layout_pos_normal tgfx_vertex_layout_pos_normal
#define tc_vertex_layout_pos_normal_uv tgfx_vertex_layout_pos_normal_uv
#define tc_vertex_layout_pos_normal_uv_tangent tgfx_vertex_layout_pos_normal_uv_tangent
#define tc_vertex_layout_pos_normal_uv_color tgfx_vertex_layout_pos_normal_uv_color
#define tc_vertex_layout_skinned tgfx_vertex_layout_skinned

// ============================================================================
// UUID computation
// ============================================================================

// Compute UUID from mesh data (FNV-1a hash)
// Result is written to uuid_out (must be at least 40 bytes)
TGFX_API void tc_mesh_compute_uuid(
    const void* vertices, size_t vertex_size, const uint32_t* indices, size_t index_count, char* uuid_out);

// ============================================================================
// Mesh queries
// ============================================================================

// Pointer queries inspect resident CPU data only; they never invoke the asset
// loader. Raycast/surface-edge queries require header.is_loaded, including for
// standalone meshes. Use the handle queries in tc_mesh_registry.h for lazy loads.

TGFX_API bool tc_mesh_get_position3f(const tc_mesh* mesh, uint32_t vertex_index, tc_vec3f* out_position);

// Conservative mesh-local bounds of the vertices referenced by one submesh,
// including its signed vertex_offset. Requires resident, loaded CPU data and a
// float32x3 position attribute. Publications with the same buffers and
// ranges share a synchronized cache. Standalone geometry uses a fresh scan.
// Unavailable bounds leave the output unchanged.
TGFX_API bool tc_mesh_get_submesh_bounds(const tc_mesh* mesh, size_t submesh_index, tc_aabb* out_bounds);

// Standard skinning palette, matching TerminBoneBlock in termin_vertex_transform.slang.
enum { TC_MESH_SKINNING_PALETTE_LIMIT = 128 };

typedef struct tc_mesh_joint_bounds {
    tc_aabb bounds; // mesh-local positions with a positive weight for this joint
    uint32_t joint;
} tc_mesh_joint_bounds;

typedef struct tc_mesh_skin_bounds {
    const tc_mesh_joint_bounds* joints; // only joints used by this section
    uint32_t joint_count;
    double min_weight_sum, max_weight_sum; // positive sums only, before any normalization
    bool has_unweighted;
    tc_aabb unweighted; // zero total weight leaves the vertex unchanged
} tc_mesh_skin_bounds;

// Borrowed from a published geometry version. Hold the mesh read while using
// the result. Returns false for unavailable data or an unsupported palette.
TGFX_API bool tc_mesh_get_submesh_skin_bounds(const tc_mesh* mesh, size_t submesh_index,
                                             tc_mesh_skin_bounds* out_bounds);

// Hold a registry read for the duration of preparation. A completed scan
// includes sections with unavailable bounds. Cancellation discards partial
// results. Concurrent queries may populate the same cache independently.
TGFX_API bool tc_mesh_bounds_prepared(const tc_mesh* mesh);
TGFX_API bool tc_mesh_prepare_bounds(const tc_mesh* mesh, bool (*cancelled)(void*), void* user);

// Check positively weighted joints referenced by this indexed section only.
// Shares the versioned geometry scan and synchronization rules with bounds.
TGFX_API bool tc_mesh_validate_submesh_skinning(const tc_mesh* mesh,
                                                size_t submesh_index,
                                                uint32_t bone_count,
                                                uint32_t palette_limit);

TGFX_API bool
tc_mesh_get_triangle3f(const tc_mesh* mesh, uint32_t triangle_index, tc_vec3f* out_a, tc_vec3f* out_b, tc_vec3f* out_c);

// Finds the nearest triangle hit in the closed [t_min, t_max] interval. The
// direction is normalized internally, so t is a mesh-local distance. All ray
// components and range endpoints must be finite, and the direction must be
// non-degenerate. On false, out_hit is left unchanged; on true, all floating
// point fields in out_hit are finite.
TGFX_API bool tc_mesh_raycast(const tc_mesh* mesh, const tc_mesh_ray* ray, tc_mesh_hit* out_hit);

// Finds the nearest boundary edge of the connected surface that contains
// start_triangle.
//
// Parameters are expressed in mesh-local coordinates:
// - point: query point on/near the target surface.
// - normal: surface normal at point; used to flood-fill adjacent triangles with
//   a compatible normal and plane. Under a metric M it is transformed as a
//   covector by inverse-transpose M^-T.
// - up: application up direction; used only to compute the diagnostic side.
//
// Distance is measured in the default unit metric (1,1,1). The returned point
// and edge vertex indices are in the original, unmodified mesh-local space.
// point must be finite; normal and up must be finite and non-degenerate.
// Invalid public input is logged. An ordinary miss is not logged. On false,
// out_hit is left unchanged; on true, all floating-point hit fields are finite.
TGFX_API bool tc_mesh_find_surface_edge(const tc_mesh* mesh,
                                        uint32_t start_triangle,
                                        tc_vec3f point,
                                        tc_vec3f normal,
                                        tc_vec3f up,
                                        tc_mesh_surface_edge_hit* out_hit);

// Same query as tc_mesh_find_surface_edge, but distances and angle comparisons
// are evaluated in a caller-provided diagonal metric.
//
// metric is not written back to the mesh and does not change returned
// coordinates. It is interpreted as per-axis length multipliers for measurement
// only. For example, metric=(0.5, 2, 1) means X distances count half as much and
// Y distances count twice as much while choosing the nearest edge. Points, up,
// and edge directions are transformed by M; normals are transformed by M^-T.
// Direction-like inputs are normalized before and after transformation, so
// their input magnitudes do not affect the query.
//
// The returned point remains in the original unscaled mesh-local space so it can
// be transformed by the entity pose as usual. metric must be finite. A zero
// metric selects the unit metric; finite component magnitudes below the metric
// floor retain the existing floor semantics.
TGFX_API bool tc_mesh_find_surface_edge_metric(const tc_mesh* mesh,
                                               uint32_t start_triangle,
                                               tc_vec3f point,
                                               tc_vec3f normal,
                                               tc_vec3f up,
                                               tc_vec3f metric,
                                               tc_mesh_surface_edge_hit* out_hit);

// General surface edge query. Use this for metric-aware aligned searches or
// when passing the query through typed API boundaries. When the direction
// filter is enabled, edge_direction must be finite and non-degenerate and
// max_angle_degrees must be finite. Finite angles are clamped to [0, 90].
TGFX_API bool tc_mesh_find_surface_edge_query(const tc_mesh* mesh,
                                              const tc_mesh_surface_edge_query* query,
                                              tc_mesh_surface_edge_hit* out_hit);

// Finds the nearest boundary edge of the connected surface, but only among
// edges whose direction is aligned with edge_direction within max_angle_degrees.
//
// The sign of the edge direction is ignored: an edge parallel to
// edge_direction or to -edge_direction is accepted. All input vectors are in
// mesh-local coordinates. query.metric is applied both to measured distances
// and to the direction comparison; zero metric means the default unit metric.
TGFX_API bool tc_mesh_find_surface_edge_aligned(const tc_mesh* mesh,
                                                const tc_mesh_surface_edge_query* query,
                                                tc_mesh_surface_edge_hit* out_hit);

// Convenience query for callers that only have a point. It first finds the
// nearest triangle to point, derives its normal, and then runs
// tc_mesh_find_surface_edge. This is slower than passing start_triangle from a
// raycast/picking result. point must be finite and up must be finite and
// non-degenerate. It has the same logging and transactional output contract as
// the explicit surface-edge queries.
TGFX_API bool
tc_mesh_find_nearest_surface_edge(const tc_mesh* mesh, tc_vec3f point, tc_vec3f up, tc_mesh_surface_edge_hit* out_hit);

// Metric-aware version of tc_mesh_find_nearest_surface_edge. The nearest
// triangle and nearest boundary edge are selected using metric-space distances,
// but the returned point remains in original mesh-local coordinates.
TGFX_API bool tc_mesh_find_nearest_surface_edge_metric(
    const tc_mesh* mesh, tc_vec3f point, tc_vec3f up, tc_vec3f metric, tc_mesh_surface_edge_hit* out_hit);

#ifdef __cplusplus
}
#endif
