#include "guard_c.h"

#include "core/tc_component.h"
#include "core/tc_scene.h"
#include "inspect/tc_runtime_type_registry.h"
#include "render/tc_render_target.h"
#include "render/tc_render_target_pool.h"
#include "tgfx/resources/tc_texture.h"
#include "tgfx/resources/tc_texture_registry.h"

#include <limits.h>

GUARD_C_TEST(test_render_target_rejects_invalid_dimensions_without_mutation) {
    tc_render_target_handle target = tc_render_target_new("dimension-validation");
    GUARD_C_REQUIRE(tc_render_target_alive(target));

    tc_render_target_set_width(target, 64);
    tc_render_target_set_height(target, 48);
    tc_render_target_ensure_textures(target);

    const tc_texture* color = tc_texture_read(tc_render_target_get_color_texture(target));
    const tc_texture* depth = tc_texture_read(tc_render_target_get_depth_texture(target));
    GUARD_C_REQUIRE(color != NULL);
    GUARD_C_REQUIRE(depth != NULL);
    GUARD_C_CHECK_EQ_INT(64, tc_render_target_get_width(target));
    GUARD_C_CHECK_EQ_INT(48, tc_render_target_get_height(target));
    GUARD_C_CHECK_EQ_UINT(64, color->width);
    GUARD_C_CHECK_EQ_UINT(48, color->height);

    tc_render_target_set_width(target, -1);
    tc_render_target_set_height(target, 0);
    tc_render_target_set_width(target, INT_MAX);
    tc_render_target_set_height(target, TC_RENDER_TARGET_MAX_DIMENSION + 1);
    GUARD_C_CHECK_EQ_INT(64, tc_render_target_get_width(target));
    GUARD_C_CHECK_EQ_INT(48, tc_render_target_get_height(target));

    tc_render_target_set_width(target, 128);
    tc_render_target_set_height(target, 96);
    tc_render_target_ensure_textures(target);
    GUARD_C_CHECK_EQ_INT(128, tc_render_target_get_width(target));
    GUARD_C_CHECK_EQ_INT(96, tc_render_target_get_height(target));
    const tc_texture_handle color_handle = tc_render_target_get_color_texture(target);
    const tc_texture_handle depth_handle = tc_render_target_get_depth_texture(target);
    const tc_texture* resized_color = tc_texture_read(color_handle);
    const tc_texture* resized_depth = tc_texture_read(depth_handle);
    GUARD_C_REQUIRE(resized_color != NULL && resized_depth != NULL);
    GUARD_C_CHECK_EQ_UINT(128, resized_color->width);
    GUARD_C_CHECK_EQ_UINT(96, resized_color->height);
    GUARD_C_CHECK_EQ_UINT(128, resized_depth->width);
    GUARD_C_CHECK_EQ_UINT(96, resized_depth->height);
    GUARD_C_CHECK_EQ_UINT(color->version + 2, resized_color->version);
    GUARD_C_CHECK_EQ_UINT(depth->version + 2, resized_depth->version);

    tc_render_target_free(target);
    GUARD_C_CHECK(!tc_texture_is_valid(color_handle));
    GUARD_C_CHECK(!tc_texture_is_valid(depth_handle));
    GUARD_C_CHECK_EQ_UINT(64, color->width);
    GUARD_C_CHECK_EQ_UINT(48, depth->height);
    GUARD_C_CHECK_EQ_UINT(128, resized_color->width);
    GUARD_C_CHECK_EQ_UINT(96, resized_depth->height);
    tc_texture_read_release(resized_depth);
    tc_texture_read_release(resized_color);
    tc_texture_read_release(depth);
    tc_texture_read_release(color);
    return 0;
}

typedef struct {
    tc_render_target_handle target;
    tc_texture_handle color;
    tc_render_target_handle replacement;
    int observed_width;
} ResizeCallback;

static void replace_target_on_retirement(uint32_t index, uint32_t generation, uint32_t version, void* user_data) {
    (void)version;
    ResizeCallback* state = user_data;
    if (state->color.index != index || state->color.generation != generation || state->observed_width)
        return;
    state->observed_width = tc_render_target_get_width(state->target);
    tc_render_target_free(state->target);
    state->replacement = tc_render_target_new("reentrant-replacement");
    tc_render_target_set_width(state->replacement, 123);
}

GUARD_C_TEST(test_resize_commits_before_retirement_reuses_target_index) {
    ResizeCallback state = {0};
    state.target = tc_render_target_new("reentrant-resize");
    tc_render_target_ensure_textures(state.target);
    state.color = tc_render_target_get_color_texture(state.target);
    GUARD_C_REQUIRE(tc_texture_registry_add_destroy_hook(replace_target_on_retirement, &state));
    tc_render_target_set_width(state.target, 777);
    tc_texture_registry_remove_destroy_hook(replace_target_on_retirement, &state);
    GUARD_C_CHECK_EQ_INT(777, state.observed_width);
    GUARD_C_CHECK(!tc_render_target_alive(state.target));
    GUARD_C_REQUIRE(tc_render_target_alive(state.replacement));
    GUARD_C_CHECK_EQ_UINT(state.target.index, state.replacement.index);
    GUARD_C_CHECK_EQ_INT(123, tc_render_target_get_width(state.replacement));
    tc_render_target_free(state.replacement);
    return 0;
}

GUARD_C_TEST(test_failed_attachment_publication_preserves_both_images_and_target_size) {
    const tc_render_target_handle target = tc_render_target_new("rejected-resize");
    tc_render_target_ensure_textures(target);
    const tc_texture_handle color = tc_render_target_get_color_texture(target);
    const tc_texture_handle depth = tc_render_target_get_depth_texture(target);
    const tc_texture* first = tc_texture_read(color);
    const tc_texture* second = tc_texture_read(depth);
    GUARD_C_REQUIRE(first && second);
    const uint64_t revision = tc_render_target_render_revision(target);
    GUARD_C_REQUIRE(tc_texture_unpublish(depth));
    tc_render_target_set_width(target, 777);
    const tc_texture* current_color = tc_texture_read(color);
    const tc_texture* current_depth = tc_texture_read(depth);
    GUARD_C_CHECK(current_color == first);
    GUARD_C_CHECK(current_depth == second);
    GUARD_C_CHECK_EQ_INT((int)first->width, tc_render_target_get_width(target));
    GUARD_C_CHECK(revision == tc_render_target_render_revision(target));
    tc_texture_read_release(current_color);
    tc_texture_read_release(current_depth);
    tc_texture_read_release(first);
    tc_texture_read_release(second);
    tc_render_target_free(target);
    return 0;
}

GUARD_C_TEST(test_render_target_color_encoding_owns_texture_contract) {
    tc_render_target_handle target = tc_render_target_new("encoding-contract");
    GUARD_C_REQUIRE(tc_render_target_alive(target));
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_LINEAR, tc_render_target_get_color_encoding(target));

    // Float render targets cannot carry sRGB transfer encoding.
    tc_render_target_set_color_encoding(target, TC_TEXTURE_ENCODING_SRGB);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_LINEAR, tc_render_target_get_color_encoding(target));

    tc_render_target_set_color_format(target, TC_TEXTURE_RGBA8);
    tc_render_target_set_color_encoding(target, TC_TEXTURE_ENCODING_SRGB);
    tc_render_target_ensure_textures(target);
    const tc_texture* color = tc_texture_read(tc_render_target_get_color_texture(target));
    GUARD_C_REQUIRE(color != NULL);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_RGBA8, color->format);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_SRGB, color->encoding);

    // An invalid format change must leave both sides of the contract intact.
    tc_render_target_set_color_format(target, TC_TEXTURE_RGBA16F);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_RGBA8, tc_render_target_get_color_format(target));
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_SRGB, tc_render_target_get_color_encoding(target));
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_RGBA8, color->format);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_SRGB, color->encoding);

    tc_render_target_set_color_encoding(target, TC_TEXTURE_ENCODING_LINEAR);
    const tc_texture* linear = tc_texture_read(tc_render_target_get_color_texture(target));
    GUARD_C_REQUIRE(linear != NULL);
    GUARD_C_CHECK_EQ_UINT(color->version + 1, linear->version);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_LINEAR, linear->encoding);
    tc_render_target_set_color_format(target, TC_TEXTURE_RGBA16F);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_RGBA16F, tc_render_target_get_color_format(target));
    const tc_texture* reformatted = tc_texture_read(tc_render_target_get_color_texture(target));
    GUARD_C_REQUIRE(reformatted != NULL);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_RGBA16F, reformatted->format);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_RGBA8, linear->format);
    GUARD_C_CHECK_EQ_INT(TC_TEXTURE_ENCODING_SRGB, color->encoding);
    tc_texture_read_release(reformatted);
    tc_texture_read_release(linear);
    tc_texture_read_release(color);
    tc_render_target_free(target);
    return 0;
}

GUARD_C_TEST(test_render_target_attachments_retire_after_the_last_material_owner) {
    const size_t initial_count = tc_texture_count();
    tc_render_target_handle target = tc_render_target_new("pinned-attachments");
    GUARD_C_REQUIRE(tc_render_target_alive(target));
    tc_render_target_ensure_textures(target);
    const tc_texture_handle color = tc_render_target_get_color_texture(target);
    const tc_texture_handle depth = tc_render_target_get_depth_texture(target);
    GUARD_C_REQUIRE(tc_texture_acquire(color));
    GUARD_C_REQUIRE(tc_texture_acquire(depth));
    tc_render_target_set_kind(target, TC_RENDER_TARGET_XR_STEREO);
    GUARD_C_CHECK(tc_texture_is_valid(color));
    GUARD_C_CHECK(tc_texture_is_valid(depth));
    GUARD_C_CHECK(tc_texture_release_handle(color));
    GUARD_C_CHECK(tc_texture_release_handle(depth));
    GUARD_C_CHECK(!tc_texture_is_valid(color));
    GUARD_C_CHECK(!tc_texture_is_valid(depth));

    tc_render_target_set_kind(target, TC_RENDER_TARGET_TEXTURE_2D);
    tc_render_target_ensure_textures(target);
    const tc_texture_handle replacement = tc_render_target_get_color_texture(target);
    const tc_texture_handle unowned = tc_render_target_get_depth_texture(target);
    GUARD_C_REQUIRE(tc_texture_acquire(replacement));
    tc_render_target_free(target);
    GUARD_C_CHECK(!tc_texture_is_valid(unowned));
    GUARD_C_CHECK(tc_texture_is_valid(replacement));
    GUARD_C_CHECK(tc_texture_release_handle(replacement));
    GUARD_C_CHECK(!tc_texture_is_valid(replacement));
    GUARD_C_CHECK_EQ_UINT(initial_count, tc_texture_count());
    return 0;
}

GUARD_C_TEST(test_render_target_pool_grows_and_rejects_stale_handle) {
    tc_render_target_handle targets[9];
    for (size_t i = 0; i < 9; ++i) {
        targets[i] = tc_render_target_new("pool-growth");
        GUARD_C_REQUIRE(tc_render_target_alive(targets[i]));
    }
    GUARD_C_CHECK_EQ_UINT(9, tc_render_target_pool_count());

    const tc_render_target_handle stale = targets[0];
    tc_render_target_free(stale);
    GUARD_C_CHECK(!tc_render_target_alive(stale));
    targets[0] = tc_render_target_new("pool-reuse");
    GUARD_C_REQUIRE(tc_render_target_alive(targets[0]));
    GUARD_C_CHECK_EQ_UINT(stale.index, targets[0].index);
    GUARD_C_CHECK(stale.generation != targets[0].generation);

    for (size_t i = 0; i < 9; ++i) {
        tc_render_target_free(targets[i]);
    }
    GUARD_C_CHECK_EQ_UINT(0, tc_render_target_pool_count());
    return 0;
}

GUARD_C_TEST(test_render_target_pool_rejects_stale_handle_after_rebootstrap) {
    tc_render_target_pool_shutdown();
    const tc_render_target_handle stale = tc_render_target_new("before-rebootstrap");
    GUARD_C_REQUIRE(tc_render_target_alive(stale));

    tc_render_target_pool_shutdown();
    GUARD_C_CHECK(!tc_render_target_alive(stale));

    const tc_render_target_handle replacement = tc_render_target_new("after-rebootstrap");
    GUARD_C_REQUIRE(tc_render_target_alive(replacement));
    GUARD_C_CHECK_EQ_UINT(stale.index, replacement.index);
    GUARD_C_CHECK(stale.generation != replacement.generation);
    GUARD_C_CHECK(!tc_render_target_alive(stale));
    tc_render_target_free(replacement);
    return 0;
}

static bool init_test_component(tc_component* component, const char* type_name) {
    if (!tc_component_registry_has(type_name)) {
        tc_runtime_type_descriptor* descriptor =
            tc_runtime_type_descriptor_create(type_name, "termin-render-test", NULL);
        if (!descriptor)
            return false;
        tc_runtime_owned_factory no_factory = {0};
        if (!tc_component_type_descriptor_add_facet(
                descriptor, &no_factory, TC_CXX_COMPONENT, true, NULL, NULL, NULL, 0, NULL, 0)) {
            tc_runtime_type_descriptor_destroy(descriptor);
            return false;
        }
        if (!tc_runtime_type_registry_commit_descriptor(descriptor))
            return false;
    }
    tc_component_init(component, NULL);
    tc_component_set_declared_type_name(component, type_name);
    return true;
}

static void cleanup_test_component(tc_component* component) {
    tc_component_unlink_from_registry(component);
}

GUARD_C_TEST(test_render_target_resolves_camera_replacement_from_entity_handle) {
    tc_scene_handle scene = tc_scene_new_named("rt-camera-resolution");
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_pool_handle pool_handle = tc_entity_pool_registry_find(pool);
    GUARD_C_REQUIRE(tc_entity_pool_handle_valid(pool_handle));
    tc_entity_id entity_id = tc_entity_pool_alloc(pool, "Camera");
    GUARD_C_REQUIRE(tc_entity_pool_alive(pool, entity_id));

    tc_component first_camera;
    GUARD_C_REQUIRE(init_test_component(&first_camera, "CameraComponent"));
    tc_entity_pool_add_component(pool, entity_id, &first_camera);

    tc_render_target_handle target = tc_render_target_new("stable-camera");
    tc_render_target_set_scene(target, scene);
    tc_render_target_set_camera(target, &first_camera);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == &first_camera);

    tc_entity_pool_remove_component(pool, entity_id, &first_camera);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == NULL);
    cleanup_test_component(&first_camera);

    tc_component replacement_camera;
    GUARD_C_REQUIRE(init_test_component(&replacement_camera, "CameraComponent"));
    tc_entity_pool_add_component(pool, entity_id, &replacement_camera);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == &replacement_camera);

    tc_entity_pool_free(pool, entity_id);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == NULL);
    cleanup_test_component(&replacement_camera);
    GUARD_C_CHECK_EQ_UINT(0, tc_component_registry_instance_count("CameraComponent"));

    tc_render_target_free(target);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_render_target_resolves_camera_from_scene_less_pool) {
    tc_scene_handle scene = tc_scene_new_named("rt-editor-camera-resolution");
    GUARD_C_REQUIRE(tc_scene_alive(scene));

    tc_entity_pool_handle pool_handle = tc_entity_pool_registry_create(4);
    GUARD_C_REQUIRE(tc_entity_pool_handle_valid(pool_handle));
    tc_entity_pool* pool = tc_entity_pool_registry_get(pool_handle);
    GUARD_C_REQUIRE(pool != NULL);
    GUARD_C_CHECK(!tc_scene_handle_valid(tc_entity_pool_get_scene(pool)));

    tc_entity_id entity_id = tc_entity_pool_alloc(pool, "Editor Camera");
    GUARD_C_REQUIRE(tc_entity_pool_alive(pool, entity_id));
    tc_component camera;
    GUARD_C_REQUIRE(init_test_component(&camera, "CameraComponent"));
    tc_entity_pool_add_component(pool, entity_id, &camera);

    tc_render_target_handle target = tc_render_target_new("editor-target");
    tc_render_target_set_scene(target, scene);
    tc_render_target_set_camera(target, &camera);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == &camera);

    tc_entity_pool_free(pool, entity_id);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == NULL);
    cleanup_test_component(&camera);
    GUARD_C_CHECK_EQ_UINT(0, tc_component_registry_instance_count("CameraComponent"));

    tc_render_target_free(target);
    tc_entity_pool_registry_destroy(pool_handle);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_render_target_rejects_camera_from_another_scene) {
    tc_scene_handle target_scene = tc_scene_new_named("rt-target-scene");
    tc_scene_handle camera_scene = tc_scene_new_named("rt-camera-scene");
    GUARD_C_REQUIRE(tc_scene_alive(target_scene));
    GUARD_C_REQUIRE(tc_scene_alive(camera_scene));

    tc_entity_pool* camera_pool = tc_scene_entity_pool(camera_scene);
    GUARD_C_REQUIRE(camera_pool != NULL);
    tc_entity_id camera_entity = tc_entity_pool_alloc(camera_pool, "Camera");
    GUARD_C_REQUIRE(tc_entity_pool_alive(camera_pool, camera_entity));
    tc_component camera;
    GUARD_C_REQUIRE(init_test_component(&camera, "CameraComponent"));
    tc_entity_pool_add_component(camera_pool, camera_entity, &camera);

    tc_render_target_handle target = tc_render_target_new("cross-scene-target");
    tc_render_target_set_scene(target, target_scene);
    tc_render_target_set_camera(target, &camera);
    GUARD_C_CHECK(tc_render_target_get_camera(target) == NULL);

    tc_render_target_free(target);
    tc_scene_free(camera_scene);
    tc_scene_free(target_scene);
    cleanup_test_component(&camera);
    GUARD_C_CHECK_EQ_UINT(0, tc_component_registry_instance_count("CameraComponent"));
    return 0;
}

GUARD_C_TEST(test_render_target_resolves_xr_origin_and_rejects_stale_scene) {
    tc_scene_handle scene = tc_scene_new_named("rt-xr-resolution");
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_pool_handle pool_handle = tc_entity_pool_registry_find(pool);
    GUARD_C_REQUIRE(tc_entity_pool_handle_valid(pool_handle));
    tc_entity_id entity_id = tc_entity_pool_alloc(pool, "XR Origin");
    GUARD_C_REQUIRE(tc_entity_pool_alive(pool, entity_id));

    tc_component xr_origin;
    GUARD_C_REQUIRE(init_test_component(&xr_origin, "XrOriginComponent"));
    tc_entity_pool_add_component(pool, entity_id, &xr_origin);

    tc_render_target_handle target = tc_render_target_new("stable-xr-origin");
    tc_render_target_set_scene(target, scene);
    tc_render_target_set_xr_origin(target, &xr_origin);
    GUARD_C_CHECK(tc_render_target_get_xr_origin(target) == &xr_origin);

    tc_scene_free(scene);
    GUARD_C_CHECK(tc_render_target_get_xr_origin(target) == NULL);
    cleanup_test_component(&xr_origin);
    GUARD_C_CHECK_EQ_UINT(0, tc_component_registry_instance_count("XrOriginComponent"));

    tc_render_target_free(target);
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_render_target_rejects_invalid_dimensions_without_mutation);
    GUARD_C_RUN(test_resize_commits_before_retirement_reuses_target_index);
    GUARD_C_RUN(test_failed_attachment_publication_preserves_both_images_and_target_size);
    GUARD_C_RUN(test_render_target_color_encoding_owns_texture_contract);
    GUARD_C_RUN(test_render_target_attachments_retire_after_the_last_material_owner);
    GUARD_C_RUN(test_render_target_pool_grows_and_rejects_stale_handle);
    GUARD_C_RUN(test_render_target_pool_rejects_stale_handle_after_rebootstrap);
    GUARD_C_RUN(test_render_target_resolves_camera_replacement_from_entity_handle);
    GUARD_C_RUN(test_render_target_resolves_camera_from_scene_less_pool);
    GUARD_C_RUN(test_render_target_rejects_camera_from_another_scene);
    GUARD_C_RUN(test_render_target_resolves_xr_origin_and_rejects_stale_scene);
    tc_component_registry_cleanup();
    return GUARD_C_END();
}
