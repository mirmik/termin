#ifndef TC_PRIMITIVE_MESH_H
#define TC_PRIMITIVE_MESH_H

#include "tgfx/resources/tc_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

// Each parameterized factory creates an independent mesh in the native registry.
// Success transfers one strong reference. Release it with tc_mesh_release or
// adopt it in TcMesh. Failure returns an invalid handle.
TGFX_API tc_mesh_handle tc_primitive_create_cube(float size_x, float size_y, float size_z);
TGFX_API tc_mesh_handle tc_primitive_create_sphere(float radius, int meridians, int parallels);
TGFX_API tc_mesh_handle tc_primitive_create_cylinder(float radius, float height, int segments);
TGFX_API tc_mesh_handle tc_primitive_create_cone(float radius, float height, int segments);
TGFX_API tc_mesh_handle tc_primitive_create_plane(float width, float height, int segments_w, int segments_h);

// Shared unit primitives are lazily cached. These handles are borrowed.
// Acquire a reference before retaining one independently of the cache.
TGFX_API tc_mesh_handle tc_primitive_unit_cube(void);
TGFX_API tc_mesh_handle tc_primitive_unit_sphere(void);   // radius 0.5
TGFX_API tc_mesh_handle tc_primitive_unit_cylinder(void); // radius 0.5, height 1
TGFX_API tc_mesh_handle tc_primitive_unit_cone(void);     // radius 0.5, height 1
TGFX_API tc_mesh_handle tc_primitive_unit_plane(void);    // 1x1 in XY

#ifdef __cplusplus
}
#endif

#endif // TC_PRIMITIVE_MESH_H
