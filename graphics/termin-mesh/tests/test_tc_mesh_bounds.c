#include "guard_c.h"

#include <math.h>
#include <stdint.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_mesh.h>
#include <tgfx/resources/tc_mesh_registry.h>

static unsigned bounds_error_logs;

static void capture_bounds_log(tc_log_level level, const char* message) {
    if (level == TC_LOG_ERROR && strstr(message, "tc_mesh_get_submesh_bounds:")) {
        ++bounds_error_logs;
    }
}

static const float vertices[] = {-9, 2, 3, 4, -5, 6, 7, 8, -1, 90, 100, 110};
static const uint32_t indices[] = {0, 1, 2};

static tc_mesh_handle make_mesh(void) {
    tc_mesh_init();
    const tc_mesh_handle handle = tc_mesh_create("bounds-test");
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    GUARD_C_CHECK(tc_mesh_set_data(handle, vertices, 4, &layout, indices, 3, "bounds test"));
    return handle;
}

static void check_bounds(tc_aabb bounds,
                         double min_x, double min_y, double min_z,
                         double max_x, double max_y, double max_z) {
    GUARD_C_CHECK(tc_aabb_is_valid(bounds));
    GUARD_C_CHECK_NEAR_DOUBLE(min_x, bounds.min_point.x, 0);
    GUARD_C_CHECK_NEAR_DOUBLE(min_y, bounds.min_point.y, 0);
    GUARD_C_CHECK_NEAR_DOUBLE(min_z, bounds.min_point.z, 0);
    GUARD_C_CHECK_NEAR_DOUBLE(max_x, bounds.max_point.x, 0);
    GUARD_C_CHECK_NEAR_DOUBLE(max_y, bounds.max_point.y, 0);
    GUARD_C_CHECK_NEAR_DOUBLE(max_z, bounds.max_point.z, 0);
}

GUARD_C_TEST(test_bounds_referenced_vertices_and_signed_offsets) {
    tc_mesh_handle h = make_mesh();
    const uint32_t expanded[] = {0, 1, 2, 1, 2, 3};
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, expanded, 6, NULL));
    const tc_submesh sections[] = {
        {.first_index = 0, .index_count = 3, .vertex_offset = 1},
        {.first_index = 3, .index_count = 3, .vertex_offset = -1},
    };
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, sections, 2));
    const tc_mesh* mesh = tc_mesh_read(h);
    GUARD_C_REQUIRE(tc_mesh_prepare_bounds(mesh, NULL, NULL));
    tc_aabb bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    check_bounds(bounds, 4, -5, -1, 90, 100, 110);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 1, &bounds));
    check_bounds(bounds, -9, -5, -1, 7, 8, 6);
    GUARD_C_CHECK_FALSE(tc_mesh_get_submesh_bounds(mesh, 2, &bounds));
    GUARD_C_CHECK_FALSE(tc_mesh_get_submesh_bounds(mesh, 0, NULL));
    tc_mesh_read_release(mesh);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

static bool stop_during_scan(void* user) {
    return ++*(unsigned*)user == 3;
}

GUARD_C_TEST(test_skin_bounds_sparse_joints_and_unweighted_vertices) {
    tc_mesh_handle h = make_mesh();
    tc_vertex_layout layout = tc_vertex_layout_pos();
    tc_vertex_layout_add(&layout, "joints", 4, TC_ATTRIB_FLOAT32, 4);
    tc_vertex_layout_add(&layout, "weights", 4, TC_ATTRIB_FLOAT32, 5);
    const float skin[][11] = {
        {4, 3, 0, 127, 2, 0, 0, 0.25f, 0.75f},
        {8, 2, 0, 127, 0, 0, 0, 0.5f},
        {6, 1, 0, 900, 0, 0, 0, -1},
        {99, 0, 0, 128, 0, 0, 0, 1},
    };
    const uint32_t refs[] = {1, 2, 3, 3, 3, 3};
    const tc_submesh sections[] = {
        {.first_index = 0, .index_count = 3, .vertex_offset = -1},
        {.first_index = 3, .index_count = 3},
    };
    GUARD_C_REQUIRE(tc_mesh_set_data(h, skin, 4, &layout, refs, 6, NULL));
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, sections, 2));
    const tc_mesh* mesh = tc_mesh_read(h);
    unsigned polls = 0;
    // Cancel with an already allocated first section, then rebuild.
    GUARD_C_CHECK_FALSE(tc_mesh_prepare_bounds(mesh, stop_during_scan, &polls));
    GUARD_C_CHECK_FALSE(tc_mesh_bounds_prepared(mesh));
    GUARD_C_REQUIRE(tc_mesh_prepare_bounds(mesh, NULL, NULL));
    tc_mesh_skin_bounds bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_skin_bounds(mesh, 0, &bounds));
    GUARD_C_REQUIRE(bounds.joint_count == 2);
    GUARD_C_CHECK_EQ_UINT(2, bounds.joints[0].joint);
    check_bounds(bounds.joints[0].bounds, 4, 3, 0, 4, 3, 0);
    GUARD_C_CHECK_EQ_UINT(127, bounds.joints[1].joint);
    check_bounds(bounds.joints[1].bounds, 4, 2, 0, 8, 3, 0);
    GUARD_C_CHECK(bounds.has_unweighted);
    check_bounds(bounds.unweighted, 6, 1, 0, 6, 1, 0);
    GUARD_C_CHECK(bounds.min_weight_sum == 0.5 && bounds.max_weight_sum == 1);
    GUARD_C_CHECK_FALSE(tc_mesh_get_submesh_skin_bounds(mesh, 1, &bounds));
    GUARD_C_CHECK(tc_mesh_validate_submesh_skinning(mesh, 0, 128, 128));
    GUARD_C_CHECK_FALSE(tc_mesh_validate_submesh_skinning(mesh, 1, 128, 128));
    tc_mesh_release(h);
    check_bounds(bounds.joints[1].bounds, 4, 2, 0, 8, 3, 0);
    tc_mesh_read_release(mesh);
    tc_mesh_shutdown();
    return 0;
}

GUARD_C_TEST(test_prepare_bounds_cancellation_and_replacement) {
    tc_mesh_handle h = make_mesh();
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    static const uint32_t many_indices[49152] = {0};
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, many_indices, 49152, NULL));
    const tc_mesh* previous = tc_mesh_read(h);
    unsigned polls = 0;
    GUARD_C_CHECK_FALSE(tc_mesh_prepare_bounds(previous, stop_during_scan, &polls));
    GUARD_C_CHECK_EQ_UINT(3, polls);
    GUARD_C_CHECK_FALSE(tc_mesh_bounds_prepared(previous));

    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, indices, 3, NULL));
    const tc_mesh* current = tc_mesh_read(h);
    GUARD_C_REQUIRE(tc_mesh_prepare_bounds(previous, NULL, NULL));
    GUARD_C_CHECK(tc_mesh_bounds_prepared(previous));
    GUARD_C_CHECK_FALSE(tc_mesh_bounds_prepared(current));
    tc_aabb bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(previous, 0, &bounds));
    check_bounds(bounds, -9, 2, 3, -9, 2, 3);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(current, 0, &bounds));
    check_bounds(bounds, -9, -5, -1, 7, 8, 6);
    GUARD_C_CHECK(tc_mesh_bounds_prepared(current));
    tc_mesh_read_release(current);
    tc_mesh_read_release(previous);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

GUARD_C_TEST(test_invalid_draw_mode_preserves_publication_and_bounds) {
    tc_mesh_handle h = make_mesh();
    const tc_mesh* original = tc_mesh_read(h);
    tc_aabb bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(original, 0, &bounds));
    GUARD_C_CHECK_FALSE(tc_mesh_set_draw_mode(h, (tc_draw_mode)UINT8_MAX));
    const tc_mesh* current = tc_mesh_read(h);
    GUARD_C_REQUIRE(current == original);
    GUARD_C_CHECK(current->draw_mode == TC_DRAW_TRIANGLES);
    GUARD_C_CHECK(current->submeshes[0].draw_mode == TC_DRAW_TRIANGLES);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(current, 0, &bounds));
    check_bounds(bounds, -9, -5, -1, 7, 8, 6);
    tc_mesh_read_release(current);
    tc_mesh_read_release(original);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

GUARD_C_TEST(test_bounds_cache_and_geometry_mutations) {
    tc_mesh_handle h = make_mesh();
    const tc_mesh* original = tc_mesh_read(h);
    tc_aabb bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(original, 0, &bounds));
    check_bounds(bounds, -9, -5, -1, 7, 8, 6);
    const float updated[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    GUARD_C_REQUIRE(tc_mesh_set_data(h, updated, 4, &layout, indices, 3, NULL));
    const tc_mesh* mesh = tc_mesh_read(h);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    check_bounds(bounds, 1, 2, 3, 7, 8, 9);
    tc_mesh_read_release(mesh);
    const uint32_t other[] = {1, 2, 3};
    GUARD_C_REQUIRE(tc_mesh_set_data(h, updated, 4, &layout, other, 3, NULL));
    const tc_submesh section = {.first_index = 1, .index_count = 1};
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, &section, 1));
    mesh = tc_mesh_read(h);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    check_bounds(bounds, 7, 8, 9, 7, 8, 9);
    tc_mesh_read_release(mesh);
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, NULL, 0));
    mesh = tc_mesh_read(h);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    check_bounds(bounds, 4, 5, 6, 10, 11, 12);
    tc_mesh_read_release(mesh);
    tc_mesh_release(h);
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(original, 0, &bounds));
    check_bounds(bounds, -9, -5, -1, 7, 8, 6);
    tc_mesh_read_release(original);
    tc_mesh_shutdown();
    return 0;
}

static void check_rejected_unchanged(const tc_mesh* mesh) {
    tc_aabb bounds = tc_aabb_new(TC_VEC3(11, 12, 13), TC_VEC3(21, 22, 23));
    const tc_aabb original = bounds;
    GUARD_C_CHECK_FALSE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    GUARD_C_CHECK(memcmp(&bounds, &original, sizeof(bounds)) == 0);
}

typedef struct competing_query {
    const tc_mesh* mesh;
    unsigned polls;
} competing_query;

static bool query_during_scan(void* user) {
    competing_query* query = user;
    if (++query->polls == 2) {
        GUARD_C_CHECK_FALSE(tc_mesh_bounds_prepared(query->mesh));
        check_rejected_unchanged(query->mesh);
        GUARD_C_CHECK(tc_mesh_bounds_prepared(query->mesh));
    }
    return false;
}

GUARD_C_TEST(test_lazy_query_during_preparation_keeps_its_cache) {
    tc_mesh_handle h = make_mesh();
    const tc_submesh section = {.index_count = 3, .vertex_offset = -1};
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, &section, 1));
    competing_query query = {tc_mesh_read(h), 0};
    tc_log_set_callback(capture_bounds_log);
    bounds_error_logs = 0;
    GUARD_C_REQUIRE(tc_mesh_prepare_bounds(query.mesh, query_during_scan, &query));
    GUARD_C_CHECK(query.polls >= 2);
    check_rejected_unchanged(query.mesh);
    GUARD_C_CHECK_EQ_UINT(1, bounds_error_logs);
    tc_log_set_callback(NULL);
    tc_mesh_read_release(query.mesh);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

static void check_failure_cached(tc_mesh_handle h, unsigned expected_logs) {
    const tc_mesh* mesh = tc_mesh_read(h);
    GUARD_C_CHECK(mesh != NULL);
    GUARD_C_CHECK(tc_mesh_prepare_bounds(mesh, NULL, NULL));
    GUARD_C_CHECK(tc_mesh_bounds_prepared(mesh));
    GUARD_C_CHECK_EQ_UINT(expected_logs, bounds_error_logs);
    check_rejected_unchanged(mesh);
    check_rejected_unchanged(mesh);
    GUARD_C_CHECK_EQ_UINT(expected_logs, bounds_error_logs);
    tc_mesh_read_release(mesh);
}

GUARD_C_TEST(test_bounds_invalid_geometry_cached_and_logged_once) {
    tc_mesh_handle h = make_mesh();
    tc_log_set_callback(capture_bounds_log);
    bounds_error_logs = 0;
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    const uint32_t invalid[] = {UINT32_MAX, 1, 2};
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, invalid, 3, NULL));
    check_failure_cached(h, 1);
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, indices, 3, NULL));
    tc_submesh section = {.index_count = 3, .vertex_offset = -1};
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, &section, 1));
    check_failure_cached(h, 2);
    section.first_index = UINT32_MAX;
    GUARD_C_CHECK_FALSE(tc_mesh_set_submeshes(h, &section, 1));
    check_failure_cached(h, 2);
    float malformed[12];
    memcpy(malformed, vertices, sizeof(malformed));
    malformed[1] = NAN;
    GUARD_C_REQUIRE(tc_mesh_set_data(h, malformed, 4, &layout, indices, 3, NULL));
    check_failure_cached(h, 3);
    malformed[1] = INFINITY;
    GUARD_C_REQUIRE(tc_mesh_set_data(h, malformed, 4, &layout, indices, 3, NULL));
    check_failure_cached(h, 4);
    tc_log_set_callback(NULL);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

GUARD_C_TEST(test_bounds_layout_support_and_unaligned_position) {
    tc_mesh_handle h = make_mesh();
    tc_log_set_callback(capture_bounds_log);
    bounds_error_logs = 0;
    tc_vertex_layout layout = tc_vertex_layout_pos();
    layout.attribs[0].type = TC_ATTRIB_INT32;
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, indices, 3, NULL));
    check_failure_cached(h, 0);
    layout.attribs[0].type = TC_ATTRIB_FLOAT32;
    layout.attribs[0].size = 4;
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, indices, 3, NULL));
    check_failure_cached(h, 0);
    layout.attribs[0].size = 3;
    layout.attribs[0].offset = 1;
    GUARD_C_REQUIRE(tc_mesh_set_data(h, vertices, 4, &layout, indices, 3, NULL));
    check_failure_cached(h, 1);
    unsigned char unaligned[13 * 3] = {0};
    const float coordinates[] = {-4, 2, 3, 1, -5, 6, 7, 8, -9};
    for (size_t i = 0; i < 3; ++i)
        memcpy(unaligned + i * 13 + 1, coordinates + i * 3, 12);
    layout.stride = 13;
    GUARD_C_REQUIRE(tc_mesh_set_data(h, unaligned, 3, &layout, indices, 3, NULL));
    const tc_mesh* mesh = tc_mesh_read(h);
    tc_aabb bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    check_bounds(bounds, -4, -5, -9, 7, 8, 6);
    tc_mesh_read_release(mesh);
    tc_log_set_callback(NULL);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

GUARD_C_TEST(test_bounds_unavailable_sections_do_not_poison_valid_sections) {
    tc_mesh_handle h = make_mesh();
    const tc_submesh sections[] = {
        {.first_index = 0, .index_count = 3},
        {.first_index = 0, .index_count = 3, .vertex_offset = -1},
    };
    GUARD_C_REQUIRE(tc_mesh_set_submeshes(h, sections, 2));
    const tc_mesh* mesh = tc_mesh_read(h);
    GUARD_C_REQUIRE(tc_mesh_prepare_bounds(mesh, NULL, NULL));
    tc_aabb bounds;
    GUARD_C_REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
    check_bounds(bounds, -9, -5, -1, 7, 8, 6);
    GUARD_C_CHECK_FALSE(tc_mesh_get_submesh_bounds(mesh, 1, &bounds));
    tc_submesh empty = {0};
    tc_mesh standalone = *mesh;
    standalone._cache = NULL;
    standalone.submesh_count = 1;
    standalone.submeshes = &empty;
    GUARD_C_CHECK_FALSE(tc_mesh_prepare_bounds(&standalone, NULL, NULL));
    check_rejected_unchanged(&standalone);
    standalone.header.is_loaded = 0;
    GUARD_C_CHECK_FALSE(tc_mesh_get_submesh_bounds(&standalone, 0, &bounds));
    tc_mesh_read_release(mesh);
    tc_mesh_release(h);
    tc_mesh_shutdown();
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_bounds_referenced_vertices_and_signed_offsets);
    GUARD_C_RUN(test_skin_bounds_sparse_joints_and_unweighted_vertices);
    GUARD_C_RUN(test_prepare_bounds_cancellation_and_replacement);
    GUARD_C_RUN(test_invalid_draw_mode_preserves_publication_and_bounds);
    GUARD_C_RUN(test_bounds_cache_and_geometry_mutations);
    GUARD_C_RUN(test_lazy_query_during_preparation_keeps_its_cache);
    GUARD_C_RUN(test_bounds_invalid_geometry_cached_and_logged_once);
    GUARD_C_RUN(test_bounds_layout_support_and_unaligned_position);
    GUARD_C_RUN(test_bounds_unavailable_sections_do_not_poison_valid_sections);
    tc_log_set_callback(NULL);
    tc_mesh_shutdown();
    return GUARD_C_END();
}
