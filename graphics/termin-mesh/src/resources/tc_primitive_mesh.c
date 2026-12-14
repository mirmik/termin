#include "tgfx/resources/tc_primitive_mesh.h"
#include "mesh_internal.h"
#include <math.h>
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_mesh_registry.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// Internal helpers
// ============================================================================

// Count triangles before multiplying by three: even INT_MAX by INT_MAX
// grids fit this intermediate, and oversized payloads fail before allocation.
static bool allocate_primitive(tc_mesh_data_builder* mesh, uint64_t vertices, uint64_t triangles) {
    if (vertices > UINT32_MAX || triangles > UINT32_MAX / 3) {
        tc_log_error("tc_primitive: geometry exceeds 32-bit vertex or index range");
        return false;
    }
    const tc_vertex_layout layout = tc_vertex_layout_pos_normal_uv_tangent();
    if (!tc_mesh_data_builder_allocate(mesh, (size_t)vertices, &layout, (size_t)triangles * 3, 0))
        return false;
    mesh->draw_mode = TC_DRAW_TRIANGLES;
    return true;
}

typedef struct tc_primitive_vertex {
    float position[3];
    float normal[3];
    float uv[2];
} tc_primitive_vertex;

static void set_vertex(tc_mesh_data_builder* mesh, size_t idx, tc_primitive_vertex vertex) {
    size_t stride = mesh->layout.stride;
    float* ptr = (float*)((char*)mesh->vertices + idx * stride);
    ptr[0] = vertex.position[0];
    ptr[1] = vertex.position[1];
    ptr[2] = vertex.position[2];
    ptr[3] = vertex.normal[0];
    ptr[4] = vertex.normal[1];
    ptr[5] = vertex.normal[2];
    ptr[6] = vertex.uv[0];
    ptr[7] = vertex.uv[1];
}

// Fixed UUIDs are reserved for the shared unit meshes. Concurrent first
// callers can prepare the same unit, but only the first commit may install it.
static tc_mesh_handle finish_primitive(tc_mesh_data_builder* mesh, const char* uuid, const char* label) {
    tc_mesh_handle h = uuid ? tc_mesh_declare(uuid, uuid) : tc_mesh_create(NULL);
    if (!tc_mesh_handle_is_invalid(h)) {
        if ((!uuid || !tc_mesh_is_loaded(h)) && tc_mesh_data_builder_commit(h, 0, mesh, uuid ? uuid : label))
            return h;
        if (!uuid || !tc_mesh_is_loaded(h)) {
            tc_log_error("tc_primitive: failed to initialize %s", label);
            tc_mesh_release(h);
            h = tc_mesh_handle_invalid();
        }
    } else {
        tc_log_error("tc_primitive: failed to create %s", label);
    }
    tc_mesh_data_builder_discard(mesh);
    return h;
}

// ============================================================================
// Cube
// ============================================================================

static tc_mesh_handle make_cube(const char* uuid, float size_x, float size_y, float size_z) {
    tc_mesh_data_builder mesh;
    if (!allocate_primitive(&mesh, 24, 12))
        return tc_mesh_handle_invalid();

    float hx = size_x * 0.5f;
    float hy = size_y * 0.5f;
    float hz = size_z * 0.5f;

    size_t vi = 0;
    uint32_t* indices = mesh.indices;
    size_t ii = 0;

    struct {
        float nx, ny, nz;
        float v[4][3];
    } faces[6] = {
        {1, 0, 0, {{hx, -hy, -hz}, {hx, hy, -hz}, {hx, hy, hz}, {hx, -hy, hz}}},
        {-1, 0, 0, {{-hx, hy, -hz}, {-hx, -hy, -hz}, {-hx, -hy, hz}, {-hx, hy, hz}}},
        {0, 1, 0, {{-hx, hy, -hz}, {-hx, hy, hz}, {hx, hy, hz}, {hx, hy, -hz}}},
        {0, -1, 0, {{-hx, -hy, hz}, {-hx, -hy, -hz}, {hx, -hy, -hz}, {hx, -hy, hz}}},
        {0, 0, 1, {{-hx, -hy, hz}, {hx, -hy, hz}, {hx, hy, hz}, {-hx, hy, hz}}},
        {0, 0, -1, {{hx, -hy, -hz}, {-hx, -hy, -hz}, {-hx, hy, -hz}, {hx, hy, -hz}}},
    };

    float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};

    for (int f = 0; f < 6; f++) {
        uint32_t base = (uint32_t)vi;
        for (int c = 0; c < 4; c++) {
            set_vertex(&mesh,
                       vi++,
                       (tc_primitive_vertex){{faces[f].v[c][0], faces[f].v[c][1], faces[f].v[c][2]},
                                             {faces[f].nx, faces[f].ny, faces[f].nz},
                                             {uvs[c][0], uvs[c][1]}});
        }
        indices[ii++] = base + 0;
        indices[ii++] = base + 1;
        indices[ii++] = base + 2;
        indices[ii++] = base + 0;
        indices[ii++] = base + 2;
        indices[ii++] = base + 3;
    }

    return finish_primitive(&mesh, uuid, "cube");
}

tc_mesh_handle tc_primitive_create_cube(float size_x, float size_y, float size_z) {
    return make_cube(NULL, size_x, size_y, size_z);
}

// ============================================================================
// Sphere
// ============================================================================

static tc_mesh_handle make_sphere(const char* uuid, float radius, int meridians, int parallels) {
    if (meridians < 3)
        meridians = 3;
    if (parallels < 2)
        parallels = 2;

    int rings = parallels;
    int segments = meridians;

    tc_mesh_data_builder mesh;
    if (!allocate_primitive(&mesh, ((uint64_t)rings + 1) * segments, 2ull * rings * segments))
        return tc_mesh_handle_invalid();

    size_t vi = 0;
    for (int r = 0; r <= rings; r++) {
        float theta = (float)r * (float)M_PI / (float)rings;
        float sin_theta = sinf(theta);
        float cos_theta = cosf(theta);
        float v_coord = (float)r / (float)rings;

        for (int s = 0; s < segments; s++) {
            float phi = (float)s * 2.0f * (float)M_PI / (float)segments;
            float sin_phi = sinf(phi);
            float cos_phi = cosf(phi);

            float nx = sin_theta * cos_phi;
            float ny = sin_theta * sin_phi;
            float nz = cos_theta;

            float px = radius * nx;
            float py = radius * ny;
            float pz = radius * nz;

            float u_coord = (float)s / (float)segments;

            set_vertex(&mesh, vi++, (tc_primitive_vertex){{px, py, pz}, {nx, ny, nz}, {u_coord, v_coord}});
        }
    }

    uint32_t* indices = mesh.indices;
    size_t ii = 0;
    for (int r = 0; r < rings; r++) {
        for (int s = 0; s < segments; s++) {
            int next_s = (s + 1) % segments;
            uint32_t v00 = r * segments + s;
            uint32_t v10 = (r + 1) * segments + s;
            uint32_t v01 = r * segments + next_s;
            uint32_t v11 = (r + 1) * segments + next_s;

            indices[ii++] = v00;
            indices[ii++] = v10;
            indices[ii++] = v11;

            indices[ii++] = v00;
            indices[ii++] = v11;
            indices[ii++] = v01;
        }
    }

    return finish_primitive(&mesh, uuid, "sphere");
}

tc_mesh_handle tc_primitive_create_sphere(float radius, int meridians, int parallels) {
    return make_sphere(NULL, radius, meridians, parallels);
}

// ============================================================================
// Cylinder
// ============================================================================

static tc_mesh_handle make_cylinder(const char* uuid, float radius, float height, int segments) {
    if (segments < 3)
        segments = 3;

    tc_mesh_data_builder mesh;
    if (!allocate_primitive(&mesh, 4ull * segments + 2, 4ull * segments))
        return tc_mesh_handle_invalid();

    float half_h = height * 0.5f;
    size_t vi = 0;
    uint32_t* indices = mesh.indices;
    size_t ii = 0;

    for (int ring = 0; ring < 2; ring++) {
        float y = (ring == 0) ? -half_h : half_h;
        float v_coord = (ring == 0) ? 0.0f : 1.0f;

        for (int s = 0; s < segments; s++) {
            float angle = (float)s * 2.0f * (float)M_PI / (float)segments;
            float c = cosf(angle);
            float sn = sinf(angle);
            float px = radius * c;
            float pz = radius * sn;
            float u_coord = (float)s / (float)segments;
            set_vertex(&mesh, vi++, (tc_primitive_vertex){{px, y, pz}, {c, 0, sn}, {u_coord, v_coord}});
        }
    }

    for (int s = 0; s < segments; s++) {
        int next_s = (s + 1) % segments;
        uint32_t b0 = s;
        uint32_t b1 = next_s;
        uint32_t t0 = s + segments;
        uint32_t t1 = next_s + segments;

        indices[ii++] = b0;
        indices[ii++] = t0;
        indices[ii++] = t1;
        indices[ii++] = b0;
        indices[ii++] = t1;
        indices[ii++] = b1;
    }

    uint32_t bottom_base = (uint32_t)vi;
    for (int s = 0; s < segments; s++) {
        float angle = (float)s * 2.0f * (float)M_PI / (float)segments;
        float c = cosf(angle);
        float sn = sinf(angle);
        set_vertex(
            &mesh,
            vi++,
            (tc_primitive_vertex){{radius * c, -half_h, radius * sn}, {0, -1, 0}, {c * 0.5f + 0.5f, sn * 0.5f + 0.5f}});
    }
    uint32_t bottom_center = (uint32_t)vi;
    set_vertex(&mesh, vi++, (tc_primitive_vertex){{0, -half_h, 0}, {0, -1, 0}, {0.5f, 0.5f}});

    for (int s = 0; s < segments; s++) {
        int next_s = (s + 1) % segments;
        indices[ii++] = bottom_center;
        indices[ii++] = bottom_base + next_s;
        indices[ii++] = bottom_base + s;
    }

    uint32_t top_base = (uint32_t)vi;
    for (int s = 0; s < segments; s++) {
        float angle = (float)s * 2.0f * (float)M_PI / (float)segments;
        float c = cosf(angle);
        float sn = sinf(angle);
        set_vertex(
            &mesh,
            vi++,
            (tc_primitive_vertex){{radius * c, half_h, radius * sn}, {0, 1, 0}, {c * 0.5f + 0.5f, sn * 0.5f + 0.5f}});
    }
    uint32_t top_center = (uint32_t)vi;
    set_vertex(&mesh, vi++, (tc_primitive_vertex){{0, half_h, 0}, {0, 1, 0}, {0.5f, 0.5f}});

    for (int s = 0; s < segments; s++) {
        int next_s = (s + 1) % segments;
        indices[ii++] = top_center;
        indices[ii++] = top_base + s;
        indices[ii++] = top_base + next_s;
    }

    return finish_primitive(&mesh, uuid, "cylinder");
}

tc_mesh_handle tc_primitive_create_cylinder(float radius, float height, int segments) {
    return make_cylinder(NULL, radius, height, segments);
}

// ============================================================================
// Cone
// ============================================================================

static tc_mesh_handle make_cone(const char* uuid, float radius, float height, int segments) {
    if (height == 0.0f) {
        tc_log_error("tc_primitive_create_cone: zero height");
        return tc_mesh_handle_invalid();
    }
    if (segments < 3)
        segments = 3;

    tc_mesh_data_builder mesh;
    if (!allocate_primitive(&mesh, 2ull * segments + 2, 2ull * segments))
        return tc_mesh_handle_invalid();

    float half_h = height * 0.5f;
    size_t vi = 0;
    uint32_t* indices = mesh.indices;
    size_t ii = 0;

    uint32_t apex_idx = (uint32_t)vi;
    set_vertex(&mesh, vi++, (tc_primitive_vertex){{0, half_h, 0}, {0, 1, 0}, {0.5f, 1.0f}});

    uint32_t base_start = (uint32_t)vi;
    float slope = radius / height;
    float ny = 1.0f / sqrtf(1.0f + slope * slope);
    float nr = slope * ny;

    for (int s = 0; s < segments; s++) {
        float angle = (float)s * 2.0f * (float)M_PI / (float)segments;
        float c = cosf(angle);
        float sn = sinf(angle);
        set_vertex(&mesh,
                   vi++,
                   (tc_primitive_vertex){
                       {radius * c, -half_h, radius * sn}, {nr * c, ny, nr * sn}, {(float)s / (float)segments, 0.0f}});
    }

    for (int s = 0; s < segments; s++) {
        int next_s = (s + 1) % segments;
        indices[ii++] = apex_idx;
        indices[ii++] = base_start + next_s;
        indices[ii++] = base_start + s;
    }

    uint32_t cap_start = (uint32_t)vi;
    for (int s = 0; s < segments; s++) {
        float angle = (float)s * 2.0f * (float)M_PI / (float)segments;
        float c = cosf(angle);
        float sn = sinf(angle);
        set_vertex(
            &mesh,
            vi++,
            (tc_primitive_vertex){{radius * c, -half_h, radius * sn}, {0, -1, 0}, {c * 0.5f + 0.5f, sn * 0.5f + 0.5f}});
    }
    uint32_t cap_center = (uint32_t)vi;
    set_vertex(&mesh, vi++, (tc_primitive_vertex){{0, -half_h, 0}, {0, -1, 0}, {0.5f, 0.5f}});

    for (int s = 0; s < segments; s++) {
        int next_s = (s + 1) % segments;
        indices[ii++] = cap_center;
        indices[ii++] = cap_start + next_s;
        indices[ii++] = cap_start + s;
    }

    return finish_primitive(&mesh, uuid, "cone");
}

tc_mesh_handle tc_primitive_create_cone(float radius, float height, int segments) {
    return make_cone(NULL, radius, height, segments);
}

// ============================================================================
// Plane
// ============================================================================

static tc_mesh_handle make_plane(const char* uuid, float width, float height, int segments_w, int segments_h) {
    if (segments_w < 1)
        segments_w = 1;
    if (segments_h < 1)
        segments_h = 1;

    tc_mesh_data_builder mesh;
    if (!allocate_primitive(&mesh, ((uint64_t)segments_w + 1) * ((uint64_t)segments_h + 1),
                            2ull * segments_w * segments_h))
        return tc_mesh_handle_invalid();

    size_t vi = 0;
    for (int h = 0; h <= segments_h; h++) {
        float y = ((float)h / (float)segments_h - 0.5f) * height;
        float v_coord = (float)h / (float)segments_h;

        for (int w = 0; w <= segments_w; w++) {
            float x = ((float)w / (float)segments_w - 0.5f) * width;
            float u_coord = (float)w / (float)segments_w;
            set_vertex(&mesh, vi++, (tc_primitive_vertex){{x, y, 0}, {0, 0, 1}, {u_coord, v_coord}});
        }
    }

    uint32_t* indices = mesh.indices;
    size_t ii = 0;
    for (int h = 0; h < segments_h; h++) {
        for (int w = 0; w < segments_w; w++) {
            uint32_t v0 = h * (segments_w + 1) + w;
            uint32_t v1 = v0 + 1;
            uint32_t v2 = v0 + (segments_w + 1);
            uint32_t v3 = v2 + 1;

            indices[ii++] = v0;
            indices[ii++] = v2;
            indices[ii++] = v1;
            indices[ii++] = v1;
            indices[ii++] = v2;
            indices[ii++] = v3;
        }
    }

    return finish_primitive(&mesh, uuid, "plane");
}

tc_mesh_handle tc_primitive_create_plane(float width, float height, int segments_w, int segments_h) {
    return make_plane(NULL, width, height, segments_w, segments_h);
}

// ============================================================================
// Lazy Singleton Primitives (registered in mesh registry)
// ============================================================================

static mesh_mutex primitive_mutex = MESH_MUTEX_INITIALIZER;
static tc_mesh_handle shared_primitive(tc_mesh_handle* owner, tc_mesh_handle (*build)(void)) {
    mesh_lock(&primitive_mutex);
    tc_mesh_handle cached = *owner;
    mesh_unlock(&primitive_mutex);
    if (tc_mesh_is_valid(cached))
        return cached;
    tc_mesh_handle candidate = build();
    mesh_lock(&primitive_mutex);
    bool installed = tc_mesh_handle_eq(*owner, cached) && !tc_mesh_handle_is_invalid(candidate);
    if (installed)
        *owner = candidate;
    tc_mesh_handle result = *owner;
    mesh_unlock(&primitive_mutex);
    if (!installed && !tc_mesh_handle_is_invalid(candidate))
        tc_mesh_release(candidate);
    return result;
}

static tc_mesh_handle build_cube(void) {
    return make_cube("__primitive_unit_cube", 1.0f, 1.0f, 1.0f);
}

tc_mesh_handle tc_primitive_unit_cube(void) {
    static tc_mesh_handle owner = {UINT32_MAX, 0};
    return shared_primitive(&owner, build_cube);
}

static tc_mesh_handle build_sphere(void) {
    return make_sphere("__primitive_unit_sphere", 0.5f, 16, 16);
}

tc_mesh_handle tc_primitive_unit_sphere(void) {
    static tc_mesh_handle owner = {UINT32_MAX, 0};
    return shared_primitive(&owner, build_sphere);
}

static tc_mesh_handle build_cylinder(void) {
    return make_cylinder("__primitive_unit_cylinder", 0.5f, 1.0f, 16);
}

tc_mesh_handle tc_primitive_unit_cylinder(void) {
    static tc_mesh_handle owner = {UINT32_MAX, 0};
    return shared_primitive(&owner, build_cylinder);
}

static tc_mesh_handle build_cone(void) {
    return make_cone("__primitive_unit_cone", 0.5f, 1.0f, 16);
}

tc_mesh_handle tc_primitive_unit_cone(void) {
    static tc_mesh_handle owner = {UINT32_MAX, 0};
    return shared_primitive(&owner, build_cone);
}

static tc_mesh_handle build_plane(void) {
    return make_plane("__primitive_unit_plane", 1.0f, 1.0f, 1, 1);
}

tc_mesh_handle tc_primitive_unit_plane(void) {
    static tc_mesh_handle owner = {UINT32_MAX, 0};
    return shared_primitive(&owner, build_plane);
}
