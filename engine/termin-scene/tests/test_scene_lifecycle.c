#include "guard_c.h"
#include "../src/tc_entity_pool_internal.h"
#include "../src/tc_slot_generation.h"
#include <stdlib.h>

#include "core/tc_entity_pool_registry.h"
#include "core/tc_entity_presentation.h"
#include "core/tc_scene.h"
#include "core/tc_scene_pool.h"
#include "core/tc_component.h"
#include "core/tc_scene_extension.h"
#include "termin_scene/internal/tc_scene_ownership.h"
#include "termin_scene/internal/tc_scene_extension_registry.h"

static void work_changed(void* userdata) { ++*(int*)userdata; }
static void demand_update(tc_component* component, float dt) { (void)component; (void)dt; }

typedef struct extension_demand { int updates; bool continuous; } extension_demand;
static void* demand_extension_create(tc_scene_handle scene, void* userdata) { (void)scene; return userdata; }
static void demand_extension_update(void* ext, double dt, void* userdata) {
    (void)dt; (void)userdata; ++((extension_demand*)ext)->updates;
}
static bool demand_extension_continuous(void* ext, void* userdata) {
    (void)userdata; return ((extension_demand*)ext)->continuous;
}

GUARD_C_TEST(test_extension_demand_preserves_periodic_hooks_and_allows_synchronization_only_hooks) {
    tc_scene_ext_registry_init();
    extension_demand regular = {0}, conditional = {0};
    tc_scene_ext_vtable regular_vtable = {0};
    regular_vtable.create = demand_extension_create;
    regular_vtable.on_scene_update = demand_extension_update;
    tc_scene_ext_vtable conditional_vtable = regular_vtable;
    conditional_vtable.requires_continuous_update = demand_extension_continuous;
    GUARD_C_REQUIRE(tc_scene_ext_register(TC_SCENE_EXT_TYPE_RENDER_MOUNT, "regular", "regular", &regular_vtable, &regular));
    GUARD_C_REQUIRE(tc_scene_ext_register(TC_SCENE_EXT_TYPE_RENDER_STATE, "conditional", "conditional", &conditional_vtable, &conditional));
    tc_scene_handle scene = tc_scene_new_named("extension-demand");
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    GUARD_C_REQUIRE(tc_scene_ext_attach(scene, TC_SCENE_EXT_TYPE_RENDER_MOUNT));
    GUARD_C_REQUIRE(tc_scene_ext_attach(scene, TC_SCENE_EXT_TYPE_RENDER_STATE));
    GUARD_C_CHECK(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_ext_detach(scene, TC_SCENE_EXT_TYPE_RENDER_MOUNT);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_editor_update(scene, 0);
    GUARD_C_CHECK_EQ_INT(conditional.updates, 1);
    conditional.continuous = true;
    tc_scene_notify_work_changed(scene);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_free(scene);
    tc_scene_pool_shutdown();
    tc_scene_ext_registry_shutdown();
    return 0;
}

GUARD_C_TEST(test_scene_work_state_preserves_requests_and_tracks_editor_callbacks) {
    tc_scene_handle scene = tc_scene_new_named("work-demand");
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    int notifications = 0;
    tc_scene_set_work_callback(scene, work_changed, &notifications);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_request_render(scene);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).render_requested);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).render_requested);
    GUARD_C_CHECK(tc_scene_consume_render_request(scene));
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).render_requested);

    tc_component_vtable vtable = {0};
    vtable.update = demand_update;
    tc_component component;
    tc_component_init(&component, &vtable);
    tc_scene_register_component(scene, &component);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).pending_update);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_editor_update(scene, 0);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).pending_update);

    tc_component_set_active_in_editor(&component, true);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).pending_update);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_editor_update(scene, 0);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).pending_update);
    tc_component_set_enabled(&component, false);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    tc_component_set_enabled(&component, true);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).continuous_update);
    tc_component_set_lifecycle_capabilities(&component, false, false, false);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    tc_component_set_lifecycle_capabilities(&component, false, true, false);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_unregister_component(scene, &component);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_CHECK(tc_scene_get_work_state(scene).continuous_update);
    tc_scene_set_mode(scene, TC_SCENE_MODE_INACTIVE);
    GUARD_C_CHECK_FALSE(tc_scene_get_work_state(scene).continuous_update);
    GUARD_C_CHECK(notifications >= 8);
    tc_scene_set_work_callback(scene, NULL, NULL);
    tc_scene_free(scene);
    tc_scene_pool_shutdown();
    return 0;
}

static void check_diagnostics(tc_scene_handle scene, bool details) {
    GUARD_C_CHECK_EQ_SIZE(1, tc_scene_pool_count());
    size_t count = SIZE_MAX;
    tc_scene_info* infos = tc_scene_pool_get_all_info(&count);
    GUARD_C_CHECK_EQ_SIZE(1, count);
    GUARD_C_CHECK(infos != NULL);
    if (count == 1 && infos) {
        GUARD_C_CHECK(tc_scene_handle_eq(scene, infos[0].handle));
        GUARD_C_CHECK(infos[0].details_available == details);
        if (details) {
            GUARD_C_CHECK_STREQ(tc_scene_pool_get_name(scene), infos[0].name);
            GUARD_C_CHECK_EQ_SIZE(tc_entity_pool_count(tc_scene_entity_pool(scene)), infos[0].entity_count);
        } else {
            GUARD_C_CHECK_PTR_EQ(NULL, infos[0].name);
            GUARD_C_CHECK_EQ_SIZE(0, infos[0].entity_count);
            GUARD_C_CHECK_EQ_SIZE(0, infos[0].pending_count);
            GUARD_C_CHECK_EQ_SIZE(0, infos[0].update_count);
            GUARD_C_CHECK_EQ_SIZE(0, infos[0].fixed_update_count);
        }
    }
    free(infos);
}

GUARD_C_TEST(test_scene_delegation_hides_only_details_and_preserves_local_data) {
    const tc_scene_handle scene = tc_scene_new_named("loading");
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    GUARD_C_CHECK(tc_scene_can_attach(scene));
    check_diagnostics(scene, true);
    int job = 0, manager = 0, stranger = 0;
    GUARD_C_REQUIRE(tc_scene_delegate(scene, &job));
    GUARD_C_CHECK(tc_scene_pool_alive(scene));
    GUARD_C_CHECK_FALSE(tc_scene_can_attach(scene));
    GUARD_C_CHECK_FALSE(tc_scene_delegate(scene, &stranger));
    GUARD_C_CHECK_FALSE(tc_scene_release_owner(scene, &stranger));
    GUARD_C_CHECK_FALSE(tc_scene_register_owner(scene, NULL, &stranger, work_changed));
    GUARD_C_CHECK_FALSE(tc_scene_register_owner(scene, &stranger, &manager, work_changed));

    tc_scene_set_uuid(scene, "room-uuid");
    const tc_entity_pool_handle pool = tc_scene_entity_pool_handle(scene);
    tc_entity_pool* entities = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(entities != NULL);
    GUARD_C_CHECK(tc_scene_handle_eq(scene, tc_entity_pool_get_scene(entities)));
    const tc_entity_id entity = tc_entity_pool_alloc_with_uuid(entities, "child", "child-uuid");
    GUARD_C_REQUIRE(tc_entity_pool_alive(entities, entity));
    check_diagnostics(scene, false);

    const tc_scene_handle other = tc_scene_new_named("standalone");
    GUARD_C_REQUIRE(tc_scene_can_attach(other));
    GUARD_C_CHECK_EQ_SIZE(2, tc_scene_pool_count());
    GUARD_C_CHECK_FALSE(tc_scene_pool_try_shutdown());
    GUARD_C_CHECK(tc_scene_alive(other));
    tc_scene_free(other);

    tc_scene_set_work_callback(scene, work_changed, &stranger);
    tc_scene_request_render(scene);
    tc_scene_acquire_update_request(scene);
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    GUARD_C_CHECK_EQ_INT(TC_SCENE_MODE_INACTIVE, tc_scene_get_mode(scene));
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_CHECK_EQ_INT(TC_SCENE_MODE_INACTIVE, tc_scene_get_mode(scene));
    tc_scene_free(scene);
    tc_scene_pool_free(scene);
    tc_entity_pool_set_scene(entities, TC_SCENE_HANDLE_INVALID);
    GUARD_C_CHECK(tc_scene_handle_eq(tc_entity_pool_get_scene(entities), scene));
    tc_entity_pool_destroy(entities);
    tc_entity_pool_registry_destroy(pool);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(pool));
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    GUARD_C_CHECK_EQ_INT(0, stranger);
    GUARD_C_CHECK_FALSE(tc_scene_can_attach(scene));

    GUARD_C_REQUIRE(tc_scene_register_owner(scene, &job, &manager, work_changed));
    GUARD_C_CHECK_FALSE(tc_scene_release_owner(scene, &job));
    GUARD_C_CHECK(tc_scene_can_attach(scene));
    check_diagnostics(scene, true);
    GUARD_C_CHECK_STREQ("room-uuid", tc_scene_get_uuid(scene));
    GUARD_C_CHECK(tc_entity_pool_handle_eq(pool, tc_scene_entity_pool_handle(scene)));
    GUARD_C_REQUIRE(tc_scene_entity_pool(scene) == entities);
    GUARD_C_CHECK(tc_entity_id_eq(entity, tc_entity_pool_find_by_uuid(entities, "child-uuid")));
    GUARD_C_CHECK_EQ_INT(TC_SCENE_MODE_INACTIVE, tc_scene_get_mode(scene));
    GUARD_C_CHECK(tc_scene_consume_render_request(scene));
    GUARD_C_CHECK_EQ_INT(0, manager);
    tc_scene_release_update_request(scene);
    GUARD_C_CHECK_EQ_INT(1, manager);
    GUARD_C_REQUIRE(tc_scene_release_owner(scene, &manager));
    tc_scene_free(scene);
    GUARD_C_CHECK_FALSE(tc_scene_alive(scene));
    GUARD_C_CHECK_EQ_SIZE(0, tc_scene_pool_count());
    tc_scene_pool_shutdown();
    return 0;
}

GUARD_C_TEST(test_scene_owner_alone_can_detach_and_release) {
    const tc_scene_handle scene = tc_scene_new_named("registered");
    int first = 0, second = 0;
    GUARD_C_REQUIRE(tc_scene_register_owner(scene, NULL, &first, work_changed));
    GUARD_C_CHECK_FALSE(tc_scene_register_owner(scene, NULL, &second, work_changed));
    GUARD_C_CHECK_FALSE(tc_scene_delegate(scene, &second));
    GUARD_C_CHECK_FALSE(tc_scene_release_owner(scene, &second));
    GUARD_C_CHECK_FALSE(tc_scene_pool_try_shutdown());
    tc_scene_free(scene);
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_scene_set_work_callback(scene, work_changed, &second);
    tc_scene_request_frame(scene);
    GUARD_C_CHECK_EQ_INT(1, first);
    GUARD_C_CHECK_EQ_INT(0, second);
    GUARD_C_REQUIRE(tc_scene_release_owner(scene, &first));
    GUARD_C_CHECK_FALSE(tc_scene_release_owner(scene, &first));
    tc_scene_request_frame(scene);
    GUARD_C_CHECK_EQ_INT(1, first);
    GUARD_C_REQUIRE(tc_scene_register_owner(scene, NULL, &second, work_changed));
    tc_scene_request_frame(scene);
    GUARD_C_CHECK_EQ_INT(1, second);
    GUARD_C_REQUIRE(tc_scene_release_owner(scene, &second));
    tc_scene_free(scene);
    GUARD_C_CHECK_FALSE(tc_scene_alive(scene));
    tc_scene_pool_shutdown();
    return 0;
}

typedef struct {
    tc_scene_handle scene;
    int destroyed;
} destruction_probe;

static void delegated_extension_destroy(void* ext, void* userdata) {
    GUARD_C_CHECK_PTR_EQ(userdata, ext);
    destruction_probe* probe = ext;
    check_diagnostics(probe->scene, false);
    GUARD_C_CHECK_FALSE(tc_scene_pool_try_shutdown());
    ++probe->destroyed;
}

GUARD_C_TEST(test_delegated_scene_protects_registries_until_return) {
    tc_scene_ext_registry_init();
    const tc_scene_ext_vtable vtable = {.create = demand_extension_create, .destroy = delegated_extension_destroy};
    const tc_scene_ext_type_id type = TC_SCENE_EXT_TYPE_RENDER_STATE;
    destruction_probe probe = {0};
    GUARD_C_REQUIRE(tc_scene_ext_register(type, "delegated", "delegated", &vtable, &probe));
    const tc_scene_handle scene = tc_scene_new_named("cancelled");
    probe.scene = scene;
    int job = 0;
    GUARD_C_REQUIRE(tc_scene_delegate(scene, &job));
    GUARD_C_REQUIRE(tc_scene_ext_attach(scene, type));
    const tc_entity_pool_handle pool = tc_scene_entity_pool_handle(scene);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(pool));
    check_diagnostics(scene, false);

    tc_scene_ext_registry_shutdown();
    tc_scene_pool_shutdown();
    tc_entity_pool_registry_shutdown();
    GUARD_C_REQUIRE(tc_scene_ext_registry_initialized());
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(pool));
    GUARD_C_CHECK_PTR_EQ(&probe, tc_scene_ext_get(scene, type));
    GUARD_C_CHECK_EQ_INT(0, probe.destroyed);

    GUARD_C_REQUIRE(tc_scene_release_owner(scene, &job));
    check_diagnostics(scene, true);
    tc_scene_free(scene);
    GUARD_C_CHECK_FALSE(tc_scene_alive(scene));
    GUARD_C_CHECK_FALSE(tc_entity_pool_registry_alive(pool));
    GUARD_C_CHECK_EQ_INT(1, probe.destroyed);
    GUARD_C_CHECK_EQ_SIZE(0, tc_scene_pool_count());

    const tc_scene_handle next = tc_scene_new_named("next");
    GUARD_C_REQUIRE(tc_scene_alive(next));
    const tc_entity_pool_handle next_pool = tc_scene_entity_pool_handle(next);
    GUARD_C_CHECK_EQ_UINT(scene.index, next.index);
    GUARD_C_CHECK_EQ_UINT(scene.generation + 1, next.generation);
    GUARD_C_CHECK_EQ_UINT(pool.index, next_pool.index);
    GUARD_C_CHECK_EQ_UINT(pool.generation + 1, next_pool.generation);
    GUARD_C_CHECK_FALSE(tc_scene_alive(scene));
    GUARD_C_CHECK_FALSE(tc_entity_pool_registry_alive(pool));
    GUARD_C_REQUIRE(tc_scene_delegate(next, &job));
    GUARD_C_CHECK_FALSE(tc_scene_release_owner(scene, &job));
    GUARD_C_CHECK_FALSE(tc_scene_ext_has(next, type));
    check_diagnostics(next, false);
    GUARD_C_REQUIRE(tc_scene_release_owner(next, &job));
    tc_scene_free(next);
    GUARD_C_CHECK_EQ_INT(1, probe.destroyed);
    GUARD_C_CHECK(tc_scene_pool_try_shutdown());
    tc_entity_pool_registry_shutdown();
    tc_scene_ext_registry_shutdown();
    GUARD_C_CHECK_FALSE(tc_scene_ext_registry_initialized());
    return 0;
}

static int shutdown_callbacks;

static void try_create_scene_during_shutdown(tc_component* self) {
    ++shutdown_callbacks;
    const tc_entity_pool_handle pool = self->owner.pool;
    GUARD_C_CHECK(tc_entity_pool_registry_alive(pool));
    GUARD_C_CHECK_FALSE(tc_scene_handle_valid(tc_scene_new_named("too late")));
    GUARD_C_CHECK_FALSE(tc_entity_pool_handle_valid(tc_entity_pool_registry_create(1)));
    GUARD_C_CHECK_FALSE(tc_scene_pool_try_shutdown());
    tc_entity_pool_registry_shutdown();
    tc_entity_pool_registry_destroy(pool);
    GUARD_C_CHECK(tc_entity_pool_registry_alive(pool));
}

GUARD_C_TEST(test_standalone_teardown_cannot_reopen_scene_pool) {
    const tc_entity_pool_handle handle = tc_entity_pool_registry_create(1);
    tc_entity_pool* pool = tc_entity_pool_registry_get(handle);
    GUARD_C_REQUIRE(pool != NULL);
    const tc_entity_id id = tc_entity_pool_alloc(pool, "last entity");
    const tc_component_vtable vtable = {.on_destroy = try_create_scene_during_shutdown};
    tc_component component;
    tc_component_init(&component, &vtable);
    GUARD_C_REQUIRE(tc_entity_pool_add_component_checked(pool, id, &component));
    shutdown_callbacks = 0;
    tc_entity_pool_registry_shutdown();
    GUARD_C_CHECK_EQ_INT(1, shutdown_callbacks);
    GUARD_C_CHECK_FALSE(tc_entity_pool_registry_alive(handle));
    GUARD_C_CHECK_EQ_SIZE(0, tc_scene_pool_count());
    const tc_scene_handle next = tc_scene_new_named("after shutdown");
    GUARD_C_REQUIRE(tc_scene_alive(next));
    tc_scene_free(next);
    tc_scene_pool_shutdown();
    tc_entity_pool_registry_shutdown();
    return 0;
}

GUARD_C_TEST(test_scene_slot_reuse_resets_metadata_and_pool_generation) {
    tc_scene_handle first = tc_scene_new_named("first");
    GUARD_C_REQUIRE(tc_scene_alive(first));

    tc_entity_pool_handle first_pool = tc_scene_entity_pool_handle(first);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(first_pool));
    GUARD_C_CHECK_PTR_EQ(tc_entity_pool_registry_get(first_pool), tc_scene_entity_pool(first));

    tc_scene_set_uuid(first, "scene-generation-one");
    tc_scene_set_source_path(first, "/tmp/generation-one.scene");
    tc_scene_set_fixed_timestep(first, 0.25);
    tc_scene_set_time_scale(first, 0.25);

    tc_scene_free(first);
    GUARD_C_CHECK_FALSE(tc_scene_alive(first));
    GUARD_C_CHECK_FALSE(tc_entity_pool_registry_alive(first_pool));

    tc_scene_handle second = tc_scene_new_named("second");
    GUARD_C_REQUIRE(tc_scene_alive(second));
    GUARD_C_CHECK_EQ_UINT(first.index, second.index);
    GUARD_C_CHECK_EQ_UINT(first.generation + 1, second.generation);

    tc_entity_pool_handle second_pool = tc_scene_entity_pool_handle(second);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(second_pool));
    GUARD_C_CHECK_EQ_UINT(first_pool.index, second_pool.index);
    GUARD_C_CHECK_EQ_UINT(first_pool.generation + 1, second_pool.generation);
    GUARD_C_CHECK_PTR_EQ(tc_entity_pool_registry_get(second_pool), tc_scene_entity_pool(second));

    GUARD_C_CHECK_PTR_EQ(NULL, tc_scene_get_uuid(second));
    GUARD_C_CHECK_PTR_EQ(NULL, tc_scene_get_source_path(second));
    GUARD_C_CHECK(tc_scene_fixed_timestep(second) == 1.0 / 60.0);
    GUARD_C_CHECK(tc_scene_time_scale(second) == 1.0);
    tc_scene_free(second);
    tc_scene_pool_shutdown();
    return 0;
}

GUARD_C_TEST(test_entity_pool_registry_preserves_ownership_at_capacity) {
    enum { capacity = 64 };
    tc_entity_pool_handle handles[capacity];
    tc_entity_pool* pools[capacity];
    tc_entity_pool_registry_shutdown();
    GUARD_C_REQUIRE(tc_entity_pool_registry_init());
    for (size_t i = 0; i < capacity; ++i) {
        handles[i] = tc_entity_pool_registry_create(1);
        pools[i] = tc_entity_pool_registry_get(handles[i]);
        GUARD_C_REQUIRE(pools[i] != NULL);
    }

    tc_entity_pool* external = tc_entity_pool_create(1);
    GUARD_C_REQUIRE(external != NULL);
    GUARD_C_CHECK_FALSE(tc_entity_pool_handle_valid(tc_entity_pool_registry_create(1)));
    GUARD_C_CHECK_FALSE(tc_entity_pool_handle_valid(tc_entity_pool_registry_register(external)));
    GUARD_C_CHECK_FALSE(tc_entity_pool_handle_valid(tc_entity_pool_registry_find(external)));
    GUARD_C_CHECK(tc_entity_pool_handle_eq(handles[0], tc_entity_pool_registry_register(pools[0])));
    GUARD_C_CHECK_FALSE(tc_entity_pool_handle_valid(tc_entity_pool_standalone_handle()));
    GUARD_C_CHECK(tc_entity_pool_registry_init());
    for (size_t i = 0; i < capacity; ++i) {
        GUARD_C_CHECK_PTR_EQ(pools[i], tc_entity_pool_registry_get(handles[i]));
        GUARD_C_CHECK(tc_entity_pool_handle_eq(handles[i], tc_entity_pool_registry_find(pools[i])));
    }

    // A failed registration leaves ownership with the caller. The same pool
    // and its entities can be registered after releasing a slot.
    tc_entity_id entity = tc_entity_pool_alloc(external, "external");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));
    tc_entity_pool_handle old = handles[13];
    tc_entity_pool_registry_destroy(old);
    tc_entity_pool_handle replacement = tc_entity_pool_registry_register(external);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(replacement));
    GUARD_C_CHECK_EQ_UINT(old.index, replacement.index);
    GUARD_C_CHECK_EQ_UINT(old.generation + 1, replacement.generation);
    GUARD_C_CHECK_PTR_EQ(NULL, tc_entity_pool_registry_get(old));
    tc_entity_pool_registry_destroy(old);
    GUARD_C_CHECK_PTR_EQ(external, tc_entity_pool_registry_get(replacement));
    GUARD_C_CHECK(tc_entity_pool_alive(external, entity));

    tc_entity_pool_registry_destroy(replacement);
    tc_entity_pool_handle standalone = tc_entity_pool_standalone_handle();
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(standalone));
    GUARD_C_CHECK_EQ_UINT(replacement.index, standalone.index);
    GUARD_C_CHECK_EQ_UINT(replacement.generation + 1, standalone.generation);
    tc_entity_pool_registry_destroy(standalone);
    GUARD_C_CHECK(tc_entity_pool_registry_alive(tc_entity_pool_standalone_handle()));
    tc_entity_pool_registry_shutdown();
    return 0;
}

GUARD_C_TEST(test_entity_pool_registry_failed_creation_preserves_free_slot) {
    tc_entity_pool_handle first = tc_entity_pool_registry_create(1);
    tc_entity_pool* pool = tc_entity_pool_registry_get(first);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "survivor");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));
    tc_entity_pool_handle released = tc_entity_pool_registry_create(1);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(released));
    tc_entity_pool_registry_destroy(released);

    GUARD_C_CHECK_FALSE(tc_entity_pool_handle_valid(tc_entity_pool_registry_create(SIZE_MAX)));
    tc_entity_pool_handle next = tc_entity_pool_registry_create(1);
    GUARD_C_REQUIRE(tc_entity_pool_registry_alive(next));
    GUARD_C_CHECK_EQ_UINT(released.index, next.index);
    GUARD_C_CHECK_EQ_UINT(released.generation + 1, next.generation);
    GUARD_C_CHECK_PTR_EQ(pool, tc_entity_pool_registry_get(first));
    GUARD_C_CHECK(tc_entity_pool_alive(pool, entity));
    tc_entity_pool_registry_shutdown();
    return 0;
}

// The first request on a full pool is the slot block. Leave the metadata budget unlimited here.
static size_t slot_budget;
static size_t slot_request;

static void* limited_slot_calloc(size_t count, size_t size) {
    if (slot_request)
        return calloc(count, size);
    if (size && count > SIZE_MAX / size)
        return NULL;
    slot_request = count * size;
    if (slot_request > slot_budget)
        return NULL;
    slot_budget -= slot_request;
    return calloc(count, size);
}

GUARD_C_TEST(test_failed_slot_growth_preserves_entities_and_allows_retry) {
    tc_entity_pool_handle handle = tc_entity_pool_registry_create(3);
    tc_entity_pool* pool = tc_entity_pool_registry_get(handle);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id parent = tc_entity_pool_alloc(pool, "parent");
    tc_entity_id stale = tc_entity_pool_alloc(pool, "old");
    tc_entity_pool_free(pool, stale);
    tc_entity_id child = tc_entity_pool_alloc_with_uuid(pool, "child", "stable-child");
    tc_entity_id sibling = tc_entity_pool_alloc(pool, "sibling");
    GUARD_C_REQUIRE(tc_entity_pool_set_parent_checked(pool, child, parent));
    GUARD_C_REQUIRE(tc_entity_pool_set_parent_checked(pool, sibling, parent));
    GUARD_C_REQUIRE(child.index == stale.index && child.generation != stale.generation);
    const uint64_t runtime_id = tc_entity_pool_runtime_id(pool, child);
    const uint32_t pick_id = tc_entity_pool_pick_id(pool, child);
    tc_entity_pool_set_layer(pool, child, 37);
    tc_entity_pool_set_local_position(pool, child, (double[]){1.0, 2.0, 3.0});
    tc_component component;
    tc_component_init(&component, NULL);
    GUARD_C_REQUIRE(tc_entity_pool_add_component_checked(pool, child, &component));

    // Two rows distinguish a preserved row index from a zero-initialized one.
    const tc_soa_type_desc desc = {.name = "SlotGrowthValue", .element_size = sizeof(int)};
    tc_soa_type_id type = tc_entity_pool_register_soa_type(pool, &desc);
    GUARD_C_REQUIRE(type != TC_SOA_TYPE_INVALID);
    tc_entity_pool_add_soa(pool, parent, type);
    tc_entity_pool_add_soa(pool, child, type);
    int* value = tc_entity_pool_get_soa(pool, child, type);
    GUARD_C_REQUIRE(value != NULL);
    *value = 73;

    void* original = pool->slot_storage;
    pool->allocate = limited_slot_calloc;
    slot_request = 0;
    slot_budget = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt == 1)
            slot_budget = slot_request - 1;
        if (attempt == 2)
            slot_budget = slot_request;
        slot_request = 0;
        tc_entity_id added = tc_entity_pool_alloc_with_uuid(pool, "new", "retry");
        GUARD_C_REQUIRE(slot_request > 0);
        if (attempt < 2) {
            GUARD_C_CHECK_FALSE(tc_entity_id_valid(added));
            GUARD_C_CHECK_PTR_EQ(original, pool->slot_storage);
            GUARD_C_CHECK_EQ_UINT(3, tc_entity_pool_capacity(pool));
            GUARD_C_CHECK_EQ_UINT(3, tc_entity_pool_count(pool));
            GUARD_C_CHECK_EQ_UINT(1, tc_entity_pool_root_count(pool));
            GUARD_C_CHECK_FALSE(tc_entity_id_valid(tc_entity_pool_find_by_uuid(pool, "retry")));
        } else {
            GUARD_C_REQUIRE(tc_entity_pool_alive(pool, added));
            GUARD_C_CHECK_EQ_UINT(3, added.index);
            GUARD_C_CHECK_EQ_UINT(6, tc_entity_pool_capacity(pool));
            GUARD_C_CHECK_EQ_UINT(4, tc_entity_pool_count(pool));
            GUARD_C_CHECK_EQ_UINT(2, tc_entity_pool_root_count(pool));
            GUARD_C_CHECK_EQ_UINT(0, tc_entity_pool_soa_mask(pool, added));
            GUARD_C_CHECK_FALSE(tc_entity_id_valid(tc_entity_pool_parent(pool, added)));
            GUARD_C_CHECK_EQ_UINT(0, slot_budget);
        }
#define CHECK_ALIGNMENT(column_type, field) GUARD_C_CHECK((uintptr_t)pool->field % _Alignof(column_type) == 0);
        TC_ENTITY_SLOT_COLUMNS(CHECK_ALIGNMENT)
#undef CHECK_ALIGNMENT
        GUARD_C_CHECK_FALSE(tc_entity_pool_alive(pool, stale));
        GUARD_C_CHECK(tc_entity_pool_alive(pool, child));
        GUARD_C_CHECK_STREQ("child", tc_entity_pool_name(pool, child));
        GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_find_by_uuid(pool, "stable-child")));
        GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_find_by_pick_id(pool, pick_id)));
        GUARD_C_CHECK_EQ_UINT(runtime_id, tc_entity_pool_runtime_id(pool, child));
        GUARD_C_CHECK_EQ_UINT(37, tc_entity_pool_layer(pool, child));
        GUARD_C_CHECK(tc_entity_id_eq(parent, tc_entity_pool_parent(pool, child)));
        GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_child_at(pool, parent, 0)));
        GUARD_C_CHECK(tc_entity_id_eq(sibling, tc_entity_pool_child_at(pool, parent, 1)));
        GUARD_C_CHECK_PTR_EQ(&component, tc_entity_pool_component_at(pool, child, 0));
        GUARD_C_CHECK(tc_entity_pool_handle_eq(handle, component.owner.pool));
        GUARD_C_CHECK(tc_entity_id_eq(child, component.owner.id));
        double xyz[3];
        tc_entity_pool_get_local_position(pool, child, xyz);
        GUARD_C_CHECK(xyz[0] == 1.0 && xyz[1] == 2.0 && xyz[2] == 3.0);
        GUARD_C_REQUIRE(tc_entity_pool_has_soa(pool, child, type));
        GUARD_C_CHECK_PTR_EQ(value, tc_entity_pool_get_soa(pool, child, type));
        GUARD_C_CHECK_EQ_INT(73, *value);
    }
    tc_entity_pool_remove_soa(pool, parent, type);
    int* moved = tc_entity_pool_get_soa(pool, child, type);
    GUARD_C_REQUIRE(moved != NULL);
    GUARD_C_CHECK_EQ_INT(73, *moved);
    tc_entity_pool_registry_destroy(handle);
    tc_entity_pool_registry_shutdown();
    return 0;
}

GUARD_C_TEST(test_migration_can_retry_when_destination_slot_growth_is_refused) {
    tc_entity_pool* source = tc_entity_pool_create(1);
    tc_entity_pool* destination = tc_entity_pool_create(1);
    GUARD_C_REQUIRE(source && destination);
    tc_entity_id original = tc_entity_pool_alloc_with_uuid(source, "source", "migrating");
    tc_entity_id resident = tc_entity_pool_alloc(destination, "resident");
    GUARD_C_REQUIRE(tc_entity_id_valid(original) && tc_entity_id_valid(resident));
    destination->allocate = limited_slot_calloc;
    slot_budget = 0;
    slot_request = 0;
    GUARD_C_CHECK_FALSE(tc_entity_id_valid(tc_entity_pool_migrate(source, original, destination)));
    GUARD_C_REQUIRE(slot_request > 0);
    GUARD_C_CHECK(tc_entity_pool_alive(source, original));
    GUARD_C_CHECK(tc_entity_id_eq(original, tc_entity_pool_find_by_uuid(source, "migrating")));
    GUARD_C_CHECK(tc_entity_pool_alive(destination, resident));
    GUARD_C_CHECK_EQ_UINT(1, tc_entity_pool_count(destination));

    slot_budget = slot_request;
    slot_request = 0;
    tc_entity_id migrated = tc_entity_pool_migrate(source, original, destination);
    GUARD_C_REQUIRE(tc_entity_pool_alive(destination, migrated));
    GUARD_C_CHECK_FALSE(tc_entity_pool_alive(source, original));
    GUARD_C_CHECK(tc_entity_id_eq(migrated, tc_entity_pool_find_by_uuid(destination, "migrating")));
    GUARD_C_CHECK(tc_entity_pool_alive(destination, resident));
    tc_entity_pool_destroy(source);
    tc_entity_pool_destroy(destination);
    return 0;
}

static size_t allocations_left;

static void* budget_calloc(size_t count, size_t size) {
    if (!allocations_left)
        return NULL;
    --allocations_left;
    return calloc(count, size);
}

typedef struct {
    unsigned created;
    bool complete;
} creation_probe;

static void observe_creation(const tc_event* event, void* data) {
    const tc_scene_structure_changed_event* change = event->payload;
    if (change->kind != TC_SCENE_STRUCTURE_ENTITY_CREATED)
        return;
    creation_probe* probe = data;
    ++probe->created;
    tc_entity_pool* pool = event->source;
    tc_entity_id id = change->entity;
    size_t roots = tc_entity_pool_root_count(pool);
    probe->complete = tc_entity_pool_alive(pool, id) && roots > 0 &&
                      tc_entity_id_eq(id, tc_entity_pool_root_at(pool, roots - 1)) &&
                      tc_entity_id_eq(id, tc_entity_pool_find_by_uuid(pool, tc_entity_pool_uuid(pool, id))) &&
                      tc_entity_id_eq(id, tc_entity_pool_find_by_pick_id(pool, tc_entity_pool_pick_id(pool, id)));
}

GUARD_C_TEST(test_migration_prepares_entire_branch_before_notification) {
    // Repeat with fresh pools so each budget fails the next allocation,
    // including the SoA column growth on the second node.
    bool completed = false;
    for (size_t budget = 0; budget < 64 && !completed; ++budget) {
        tc_scene_handle first = tc_scene_new_named("source");
        tc_scene_handle second = tc_scene_new_named("destination");
        tc_entity_pool* src = tc_scene_entity_pool(first);
        tc_entity_pool* dst = tc_scene_entity_pool(second);
        GUARD_C_REQUIRE(src && dst);
        const tc_soa_type_desc desc = {.name = "MigrationBudgetValue", .element_size = sizeof(int)};
        tc_soa_type_id type = tc_entity_pool_register_soa_type(src, &desc);
        GUARD_C_REQUIRE(type != TC_SOA_TYPE_INVALID);
        tc_entity_id resident = TC_ENTITY_ID_INVALID;
        for (size_t i = 0; i < 15; ++i) {
            resident = tc_entity_pool_alloc(dst, "resident");
            tc_entity_pool_add_soa(dst, resident, type);
        }
        *(int*)tc_entity_pool_get_soa(dst, resident, type) = 77;

        const char* names[] = {"branch", "child", "grandchild", "sibling"};
        const size_t parents[] = {0, 0, 1, 0};
        tc_entity_id ids[4];
        tc_component components[4];
        for (size_t i = 0; i < 4; ++i) {
            ids[i] = tc_entity_pool_alloc_with_uuid(src, names[i], names[i]);
            if (i)
                GUARD_C_REQUIRE(tc_entity_pool_set_parent_checked(src, ids[i], ids[parents[i]]));
            tc_component_init(&components[i], NULL);
            GUARD_C_REQUIRE(tc_entity_pool_add_component_checked(src, ids[i], &components[i]));
            tc_entity_pool_add_soa(src, ids[i], type);
            *(int*)tc_entity_pool_get_soa(src, ids[i], type) = (int)i + 1;
        }
        creation_probe probe = {0};
        tc_event_subscription subscription =
            tc_event_bus_subscribe(tc_scene_event_bus(second), TC_EVENT_SCENE_STRUCTURE_CHANGED, observe_creation, &probe);
        GUARD_C_REQUIRE(tc_event_subscription_valid(subscription));
        allocations_left = budget;
        dst->allocate = budget_calloc;
        tc_entity_id moved = tc_entity_pool_migrate(src, ids[0], dst);
        dst->allocate = calloc;
        completed = tc_entity_id_valid(moved);
        if (!completed) {
            GUARD_C_CHECK_EQ_UINT(0, probe.created);
            GUARD_C_CHECK_EQ_UINT(4, tc_entity_pool_count(src));
            GUARD_C_CHECK_EQ_UINT(15, tc_entity_pool_count(dst));
            GUARD_C_CHECK_EQ_UINT(15, tc_entity_pool_root_count(dst));
            GUARD_C_CHECK_EQ_UINT(15, tc_str_map_count(dst->by_uuid));
            GUARD_C_CHECK_EQ_UINT(15, tc_u32_map_count(dst->by_pick_id));
            GUARD_C_CHECK_EQ_INT(77, *(int*)tc_entity_pool_get_soa(dst, resident, type));
            GUARD_C_CHECK(tc_entity_id_eq(ids[1], tc_entity_pool_child_at(src, ids[0], 0)));
            GUARD_C_CHECK(tc_entity_id_eq(ids[3], tc_entity_pool_child_at(src, ids[0], 1)));
            for (size_t i = 0; i < 4; ++i) {
                GUARD_C_REQUIRE(tc_entity_id_eq(ids[i], tc_entity_pool_find_by_uuid(src, names[i])));
                GUARD_C_CHECK_FALSE(tc_entity_id_valid(tc_entity_pool_find_by_uuid(dst, names[i])));
                if (i)
                    GUARD_C_CHECK(tc_entity_id_eq(ids[parents[i]], tc_entity_pool_parent(src, ids[i])));
                GUARD_C_CHECK(tc_entity_id_eq(ids[i], components[i].owner.id));
                GUARD_C_CHECK(tc_scene_handle_eq(first, components[i].lifecycle_scene));
                GUARD_C_CHECK_EQ_INT((int)i + 1, *(int*)tc_entity_pool_get_soa(src, ids[i], type));
            }
            moved = tc_entity_pool_migrate(src, ids[0], dst);
        }
        GUARD_C_REQUIRE(tc_entity_id_valid(moved));
        GUARD_C_CHECK_EQ_UINT(4, probe.created);
        GUARD_C_CHECK(probe.complete);
        GUARD_C_CHECK_EQ_UINT(0, tc_entity_pool_count(src));
        GUARD_C_CHECK_EQ_UINT(16, tc_entity_pool_root_count(dst));
        GUARD_C_CHECK_EQ_UINT(16, tc_entity_pool_pick_id(dst, moved));
        GUARD_C_CHECK_EQ_INT(77, *(int*)tc_entity_pool_get_soa(dst, resident, type));
        for (size_t i = 0; i < 4; ++i) {
            tc_entity_id id = tc_entity_pool_find_by_uuid(dst, names[i]);
            GUARD_C_REQUIRE(tc_entity_pool_alive(dst, id));
            if (i) {
                const tc_entity_id parent = tc_entity_pool_find_by_uuid(dst, names[parents[i]]);
                GUARD_C_CHECK(tc_entity_id_eq(parent, tc_entity_pool_parent(dst, id)));
            }
            GUARD_C_CHECK(tc_entity_id_eq(id, components[i].owner.id));
            GUARD_C_CHECK(tc_scene_handle_eq(second, components[i].lifecycle_scene));
            GUARD_C_CHECK_EQ_INT((int)i + 1, *(int*)tc_entity_pool_get_soa(dst, id, type));
        }
        tc_event_bus_unsubscribe(tc_scene_event_bus(second), subscription);
        tc_scene_free(first);
        tc_scene_free(second);
    }
    GUARD_C_REQUIRE(completed);
    tc_scene_pool_shutdown();
    tc_entity_pool_registry_shutdown();
    return 0;
}

static int check_creation_budget(size_t existing, size_t budget, bool explicit_uuid) {
    tc_scene_handle scene = tc_scene_new_named("allocation budget");
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    for (size_t i = 0; i < existing; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "original-%zu", i);
        GUARD_C_REQUIRE(tc_entity_id_valid(tc_entity_pool_alloc_with_uuid(pool, key, key)));
    }
    creation_probe probe = {0};
    tc_event_subscription subscription =
        tc_event_bus_subscribe(tc_scene_event_bus(scene), TC_EVENT_SCENE_STRUCTURE_CHANGED, observe_creation, &probe);
    GUARD_C_REQUIRE(tc_event_subscription_valid(subscription));
    tc_calloc_fn normal = pool->allocate;
    pool->allocate = budget_calloc;
    allocations_left = budget;
    tc_entity_id rejected =
        explicit_uuid ? tc_entity_pool_alloc_with_uuid(pool, "new", "retry") : tc_entity_pool_alloc(pool, "new");
    pool->allocate = normal;
    GUARD_C_REQUIRE_FALSE(tc_entity_id_valid(rejected));
    GUARD_C_CHECK_EQ_UINT(0, allocations_left);
    GUARD_C_CHECK_EQ_UINT(0, probe.created);
    GUARD_C_CHECK_EQ_UINT(existing, tc_entity_pool_count(pool));
    GUARD_C_CHECK_EQ_UINT(existing, tc_entity_pool_root_count(pool));
    GUARD_C_CHECK_EQ_UINT(existing, tc_str_map_count(pool->by_uuid));
    GUARD_C_CHECK_EQ_UINT(existing, tc_u32_map_count(pool->by_pick_id));
    GUARD_C_CHECK_FALSE(tc_str_map_get(pool->by_uuid, "retry", NULL));
    GUARD_C_CHECK_FALSE(tc_u32_map_get(pool->by_pick_id, (uint32_t)existing + 1, NULL));
    GUARD_C_CHECK_FALSE(tc_entity_id_valid(tc_entity_pool_id_at(pool, (uint32_t)existing)));
    for (size_t i = 0; i < existing; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "original-%zu", i);
        tc_entity_id id = tc_entity_pool_root_at(pool, i);
        GUARD_C_REQUIRE(id.index == i && id.generation == 0);
        GUARD_C_CHECK(tc_entity_id_eq(id, tc_entity_pool_find_by_uuid(pool, key)));
        GUARD_C_CHECK(tc_entity_id_eq(id, tc_entity_pool_find_by_pick_id(pool, (uint32_t)i + 1)));
    }

    tc_entity_id added =
        explicit_uuid ? tc_entity_pool_alloc_with_uuid(pool, "new", "retry") : tc_entity_pool_alloc(pool, "new");
    GUARD_C_REQUIRE(tc_entity_pool_alive(pool, added));
    GUARD_C_CHECK_EQ_UINT(existing, added.index);
    GUARD_C_CHECK_EQ_UINT(0, added.generation);
    GUARD_C_CHECK_EQ_UINT(existing + 1, tc_entity_pool_pick_id(pool, added));
    GUARD_C_CHECK_EQ_UINT(existing + 1, tc_entity_pool_runtime_id(pool, added));
    GUARD_C_CHECK_EQ_UINT(1, probe.created);
    GUARD_C_CHECK(probe.complete);
    GUARD_C_CHECK_STREQ("new", tc_entity_pool_name(pool, added));
    if (explicit_uuid)
        GUARD_C_CHECK_STREQ("retry", tc_entity_pool_uuid(pool, added));
    tc_event_bus_unsubscribe(tc_scene_event_bus(scene), subscription);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_creation_commits_only_after_strings_roots_and_indexes_are_ready) {
    // Each budget starts with a fresh scene so an earlier reserve cannot mask the next failure.
    tc_scene_handle scene = tc_scene_new();
    size_t capacity = tc_entity_pool_capacity(tc_scene_entity_pool(scene));
    tc_scene_free(scene);
    GUARD_C_REQUIRE(capacity > 8);
    for (int explicit_uuid = 0; explicit_uuid <= 1; ++explicit_uuid) {
        // Name, UUID, root list and the index's owned string key.
        for (size_t budget = 0; budget < 4; ++budget)
            GUARD_C_REQUIRE(check_creation_budget(4, budget, explicit_uuid) == 0);
        // Both lookup tables need to rehash at the next insertion.
        for (size_t budget = 0; budget < 5; ++budget)
            GUARD_C_REQUIRE(check_creation_budget(capacity * 7 / 10 + 1, budget, explicit_uuid) == 0);
        // The slot allocation succeeds before a later preparation fails.
        for (size_t budget = 1; budget < 5; ++budget)
            GUARD_C_REQUIRE(check_creation_budget(capacity, budget, explicit_uuid) == 0);
    }
    tc_scene_pool_shutdown();
    tc_entity_pool_registry_shutdown();
    return 0;
}

GUARD_C_TEST(test_failed_metadata_changes_keep_original_values_and_parent) {
    tc_entity_pool* pool = tc_entity_pool_create(2);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id child = tc_entity_pool_alloc_with_uuid(pool, "old", "first");
    tc_entity_id parent = tc_entity_pool_alloc_with_uuid(pool, "parent", "second");
    GUARD_C_REQUIRE(tc_entity_pool_alive(pool, child) && tc_entity_pool_alive(pool, parent));
    tc_calloc_fn normal = pool->allocate;
    pool->allocate = budget_calloc;
    allocations_left = 0;
    tc_entity_pool_set_name(pool, child, "new");
    GUARD_C_CHECK_STREQ("old", tc_entity_pool_name(pool, child));
    GUARD_C_CHECK_FALSE(tc_entity_pool_set_parent_checked(pool, child, parent));
    GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_root_at(pool, 0)));
    GUARD_C_CHECK_EQ_UINT(0, tc_entity_pool_children_count(pool, parent));
    for (size_t budget = 0; budget < 2; ++budget) {
        allocations_left = budget;
        tc_entity_pool_set_uuid(pool, child, "replacement");
        GUARD_C_CHECK_STREQ("first", tc_entity_pool_uuid(pool, child));
        GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_find_by_uuid(pool, "first")));
        GUARD_C_CHECK_FALSE(tc_str_map_get(pool->by_uuid, "replacement", NULL));
    }
    pool->allocate = normal;
    tc_entity_pool_set_name(pool, child, "new");
    tc_entity_pool_set_uuid(pool, child, "replacement");
    GUARD_C_CHECK_STREQ("new", tc_entity_pool_name(pool, child));
    GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_find_by_uuid(pool, "replacement")));
    GUARD_C_CHECK_FALSE(tc_str_map_get(pool->by_uuid, "first", NULL));
    GUARD_C_REQUIRE(tc_entity_pool_set_parent_checked(pool, child, parent));
    tc_entity_pool_free(pool, parent);
    GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_root_at(pool, 0)));
    tc_entity_pool_destroy(pool);
    return 0;
}

GUARD_C_TEST(test_entity_layer_rejects_values_outside_mask_range) {
    tc_entity_pool* pool = tc_entity_pool_create(1);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "classified");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    tc_entity_pool_set_layer(pool, entity, 63);
    GUARD_C_CHECK_EQ_UINT(63, tc_entity_pool_layer(pool, entity));
    tc_entity_pool_set_layer(pool, entity, 64);
    GUARD_C_CHECK_EQ_UINT(63, tc_entity_pool_layer(pool, entity));
    tc_entity_pool_set_layer(pool, entity, UINT64_MAX);
    GUARD_C_CHECK_EQ_UINT(63, tc_entity_pool_layer(pool, entity));

    tc_entity_pool_destroy(pool);
    return 0;
}

typedef enum {
    ON_ACTIVE,
    ON_START,
    ON_FIXED,
    ON_UPDATE,
    ON_LATE,
    ON_INACTIVE,
    PHASE_COUNT
} callback_phase;

typedef struct {
    tc_component component;
    int id;
    int* order;
    callback_phase trigger;
    tc_scene_handle replacement;
    tc_component* successors[2];
    int references;
    int references_after_free;
} scene_pool_probe;

static void probe_retain(tc_component* c) {
    ((scene_pool_probe*)c)->references++;
}
static void probe_release(tc_component* c) {
    ((scene_pool_probe*)c)->references--;
}

static void visit_scene_phase(tc_component* c, callback_phase phase) {
    scene_pool_probe* probe = (scene_pool_probe*)c;
    probe->order[phase] = probe->order[phase] * 10 + probe->id;
    if (phase != probe->trigger)
        return;

    probe->trigger = PHASE_COUNT;
    if (probe->successors[0]) {
        tc_scene_free(c->lifecycle_scene);
        probe->references_after_free = probe->references;
        probe->replacement = tc_scene_new_named("replacement");
        tc_scene_register_component(probe->replacement, probe->successors[0]);
        tc_scene_register_component(probe->replacement, probe->successors[1]);
        tc_scene_set_mode(probe->replacement, TC_SCENE_MODE_PLAY);
    } else {
        // Cross both the old 16-slot boundary and the next doubling.
        for (int i = 0; i < 32; ++i)
            tc_scene_new_named("created by a component");
    }
}

static void probe_active(tc_component* c) {
    visit_scene_phase(c, ON_ACTIVE);
}
static void probe_start(tc_component* c) {
    visit_scene_phase(c, ON_START);
}
static void probe_fixed(tc_component* c, float dt) {
    (void)dt;
    visit_scene_phase(c, ON_FIXED);
}
static void probe_update(tc_component* c, float dt) {
    (void)dt;
    visit_scene_phase(c, ON_UPDATE);
}
static void probe_late(tc_component* c, float dt) {
    (void)dt;
    visit_scene_phase(c, ON_LATE);
}
static void probe_inactive(tc_component* c) {
    visit_scene_phase(c, ON_INACTIVE);
}

static void init_pool_probe(scene_pool_probe* probe, int id, int* order, callback_phase trigger) {
    static const tc_component_vtable vtable = {
        .on_scene_active = probe_active,
        .start = probe_start,
        .fixed_update = probe_fixed,
        .update = probe_update,
        .late_update = probe_late,
        .on_scene_inactive = probe_inactive,
    };
    tc_component_init(&probe->component, &vtable);
    tc_component_set_lifecycle_capabilities(&probe->component, true, true, true);
    probe->component.active_in_editor = true;
    probe->id = id;
    probe->order = order;
    probe->trigger = trigger;
}

GUARD_C_TEST(test_scene_creation_preserves_callback_order_across_pool_growth) {
    for (int editor = 0; editor <= 1; ++editor) {
        for (callback_phase trigger = ON_ACTIVE; trigger < PHASE_COUNT; ++trigger) {
            tc_scene_handle scene = tc_scene_new_named("growing pool");
            int order[PHASE_COUNT] = {0};
            scene_pool_probe first = {0}, second = {0};
            init_pool_probe(&first, 1, order, trigger);
            init_pool_probe(&second, 2, order, PHASE_COUNT);
            tc_scene_register_component(scene, &first.component);
            tc_scene_register_component(scene, &second.component);
            tc_scene_set_fixed_timestep(scene, 0.25);
            tc_scene_set_mode(scene, editor ? TC_SCENE_MODE_STOP : TC_SCENE_MODE_PLAY);
            if (editor)
                tc_scene_editor_update(scene, 0.5);
            else
                tc_scene_update(scene, 0.5);
            tc_scene_set_mode(scene, TC_SCENE_MODE_INACTIVE);

            GUARD_C_CHECK_EQ_UINT(33, tc_scene_pool_count());
            GUARD_C_CHECK_EQ_UINT(0, tc_scene_pending_start_count(scene));
            GUARD_C_CHECK_EQ_UINT(2, tc_scene_pending_start_visit_count(scene));
            GUARD_C_CHECK_EQ_UINT(2, tc_scene_fixed_update_list_count(scene));
            GUARD_C_CHECK_EQ_UINT(2, tc_scene_update_list_count(scene));
            GUARD_C_CHECK_EQ_UINT(2, tc_scene_late_update_list_count(scene));
            for (int phase = ON_ACTIVE; phase < PHASE_COUNT; ++phase)
                GUARD_C_CHECK_EQ_INT(phase == ON_FIXED ? 1212 : 12, order[phase]);
            tc_scene_pool_shutdown();
        }
    }
    return 0;
}

GUARD_C_TEST(test_replacing_scene_in_callback_stops_original_frame) {
    for (int editor = 0; editor <= 1; ++editor) {
        for (callback_phase trigger = ON_ACTIVE; trigger < PHASE_COUNT; ++trigger) {
            tc_scene_handle scene = tc_scene_new_named("original");
            int old_order[PHASE_COUNT] = {0}, new_order[PHASE_COUNT] = {0};
            static const tc_component_ref_vtable refs = {.retain = probe_retain, .release = probe_release};
            scene_pool_probe first = {0}, second = {0}, third = {0};
            init_pool_probe(&first, 1, old_order, trigger);
            init_pool_probe(&second, 2, new_order, PHASE_COUNT);
            init_pool_probe(&third, 3, new_order, PHASE_COUNT);
            first.successors[0] = &second.component;
            first.successors[1] = &third.component;
            first.component.ref_vtable = &refs;
            tc_entity_pool* pool = tc_scene_entity_pool(scene);
            tc_entity_id entity = tc_entity_pool_alloc(pool, "owner");
            tc_entity_pool_add_component(pool, entity, &first.component);
            tc_scene_set_fixed_timestep(scene, 0.25);
            tc_scene_set_mode(scene, editor ? TC_SCENE_MODE_STOP : TC_SCENE_MODE_PLAY);
            if (editor)
                tc_scene_editor_update(scene, 0.5);
            else
                tc_scene_update(scene, 0.5);
            tc_scene_set_mode(scene, TC_SCENE_MODE_INACTIVE);

            GUARD_C_CHECK_FALSE(tc_scene_alive(scene));
            GUARD_C_REQUIRE(tc_scene_alive(first.replacement));
            GUARD_C_CHECK_EQ_UINT(scene.index, first.replacement.index);
            GUARD_C_CHECK_EQ_UINT(scene.generation + 1, first.replacement.generation);
            GUARD_C_CHECK(first.references_after_free > 0);
            GUARD_C_CHECK_EQ_INT(0, first.references);
            GUARD_C_CHECK_EQ_UINT(2, tc_scene_pending_start_count(first.replacement));
            GUARD_C_CHECK(tc_scene_accumulated_time(first.replacement) == 0.0);
            for (int phase = ON_START; phase < PHASE_COUNT; ++phase)
                GUARD_C_CHECK_EQ_INT(0, new_order[phase]);
            tc_scene_update(first.replacement, 0.0);
            GUARD_C_CHECK_EQ_INT(23, new_order[ON_START]);
            GUARD_C_CHECK_EQ_INT(23, new_order[ON_UPDATE]);
            GUARD_C_CHECK_EQ_INT(23, new_order[ON_LATE]);
            tc_scene_free(first.replacement);
        }
    }
    tc_scene_pool_shutdown();
    return 0;
}

GUARD_C_TEST(test_handles_stay_stale_across_scene_and_entity_registry_restarts) {
    enum { sessions = 3, uses = 4 };
    tc_scene_handle scenes[sessions * uses];
    tc_entity_pool_handle attached[sessions * uses], independent[sessions * uses];
    tc_scene_pool_shutdown();
    tc_entity_pool_registry_shutdown();
    for (size_t session = 0; session < sessions; ++session) {
        tc_scene_pool_init();
        GUARD_C_REQUIRE(tc_entity_pool_registry_init());
        for (size_t reuse = 0; reuse < uses; ++reuse) {
            const size_t n = session * uses + reuse;
            scenes[n] = tc_scene_new_named("reused");
            GUARD_C_REQUIRE(tc_scene_alive(scenes[n]));
            attached[n] = tc_scene_entity_pool_handle(scenes[n]);
            independent[n] = tc_entity_pool_registry_create(1);
            GUARD_C_REQUIRE(tc_entity_pool_registry_alive(attached[n]));
            GUARD_C_REQUIRE(tc_entity_pool_registry_alive(independent[n]));
            GUARD_C_CHECK_EQ_UINT(scenes[0].index, scenes[n].index);
            GUARD_C_CHECK_EQ_UINT(attached[0].index, attached[n].index);
            GUARD_C_CHECK_EQ_UINT(independent[0].index, independent[n].index);
            for (size_t old = 0; old < n; ++old) {
                GUARD_C_CHECK_FALSE(tc_scene_alive(scenes[old]));
                GUARD_C_CHECK_PTR_EQ(NULL, tc_scene_entity_pool(scenes[old]));
                GUARD_C_CHECK_PTR_EQ(NULL, tc_entity_pool_registry_get(attached[old]));
                GUARD_C_CHECK_PTR_EQ(NULL, tc_entity_pool_registry_get(independent[old]));
                tc_scene_free(scenes[old]);
                tc_entity_pool_registry_destroy(attached[old]);
                tc_entity_pool_registry_destroy(independent[old]);
            }
            GUARD_C_REQUIRE(tc_scene_alive(scenes[n]));
            GUARD_C_REQUIRE(tc_entity_pool_registry_alive(attached[n]));
            GUARD_C_REQUIRE(tc_entity_pool_registry_alive(independent[n]));
            // Release in reverse order so both indices recur. On the last
            // pass let registry shutdown dispose of the independent pool.
            if (reuse + 1 < uses)
                tc_entity_pool_registry_destroy(independent[n]);
            tc_scene_free(scenes[n]);
        }
        tc_scene_pool_shutdown();
        tc_entity_pool_registry_shutdown();
    }
    return 0;
}

GUARD_C_TEST(test_temporary_hides_follow_subtree_and_preserve_requested_state) {
    tc_scene_handle scene = tc_scene_new_named("temporary-hides");
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    tc_entity_pool_handle handle = tc_entity_pool_registry_find(pool);
    tc_entity_handle root = tc_entity_handle_make(handle, tc_entity_pool_alloc(pool, "root"));
    tc_entity_handle child = tc_entity_handle_make(handle, tc_entity_pool_alloc(pool, "child"));
    tc_entity_handle prop = tc_entity_handle_make(handle, tc_entity_pool_alloc(pool, "prop"));
    tc_entity_pool_set_parent(pool, child.id, root.id);
    tc_entity_set_visible(root, false);
    GUARD_C_CHECK(tc_entity_visible(child));
    tc_entity_set_visible(root, true);
    GUARD_C_REQUIRE(tc_entity_push_presentation_hide(root));
    GUARD_C_REQUIRE(tc_entity_push_presentation_hide(root));
    GUARD_C_CHECK_FALSE(tc_entity_visible(child));
    GUARD_C_CHECK(tc_entity_enabled(child));
    tc_entity_pool_set_parent(pool, prop.id, child.id);
    GUARD_C_CHECK_FALSE(tc_entity_visible(prop));
    GUARD_C_CHECK_FALSE(tc_entity_pickable(prop));
    GUARD_C_REQUIRE(tc_entity_pop_presentation_hide(root));
    GUARD_C_CHECK_FALSE(tc_entity_visible(child));
    GUARD_C_REQUIRE(tc_entity_push_presentation_hide(child));
    GUARD_C_REQUIRE(tc_entity_pop_presentation_hide(root));
    GUARD_C_CHECK(tc_entity_visible(root));
    GUARD_C_CHECK_FALSE(tc_entity_visible(prop));
    tc_entity_set_visible(prop, false);
    tc_entity_set_pickable(prop, false);
    tc_entity_pool_set_parent(pool, prop.id, root.id);
    GUARD_C_CHECK_FALSE(tc_entity_visible(prop));
    tc_entity_set_visible(prop, true);
    GUARD_C_CHECK(tc_entity_visible(prop));
    GUARD_C_CHECK_FALSE(tc_entity_pickable(prop));
    tc_entity_pool_set_parent(pool, prop.id, child.id);
    tc_entity_set_pickable(prop, true);
    GUARD_C_CHECK(tc_entity_requested_visible(prop) && tc_entity_requested_pickable(prop));
    GUARD_C_CHECK_FALSE(tc_entity_visible(prop) || tc_entity_pickable(prop));
    tc_entity_pool_free(pool, child.id);
    GUARD_C_CHECK(tc_entity_visible(prop) && tc_entity_pickable(prop));
    tc_entity_id next = tc_entity_pool_alloc(pool, "new");
    GUARD_C_CHECK(next.index == child.id.index);
    GUARD_C_CHECK(tc_entity_pool_visible(pool, next) && tc_entity_pool_pickable(pool, next));
    GUARD_C_CHECK_FALSE(tc_entity_pop_presentation_hide(child));
    GUARD_C_CHECK_FALSE(tc_entity_pop_presentation_hide(root));
    tc_scene_free(scene);
    tc_scene_pool_shutdown();
    return 0;
}

GUARD_C_TEST(test_exhausted_slot_generation_never_wraps) {
    uint64_t next = UINT32_MAX - 1u;
    GUARD_C_REQUIRE(tc_slot_advance_generation(&next));
    GUARD_C_CHECK(next == UINT32_MAX);
    GUARD_C_CHECK_FALSE(tc_slot_advance_generation(&next));
    GUARD_C_CHECK_FALSE(tc_slot_generation_available(next));
    GUARD_C_CHECK_FALSE(tc_slot_advance_generation(&next));
    GUARD_C_CHECK(next == (uint64_t)UINT32_MAX + 1);
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_scene_delegation_hides_only_details_and_preserves_local_data);
    GUARD_C_RUN(test_scene_owner_alone_can_detach_and_release);
    GUARD_C_RUN(test_delegated_scene_protects_registries_until_return);
    GUARD_C_RUN(test_standalone_teardown_cannot_reopen_scene_pool);
    GUARD_C_RUN(test_scene_slot_reuse_resets_metadata_and_pool_generation);
    GUARD_C_RUN(test_entity_pool_registry_preserves_ownership_at_capacity);
    GUARD_C_RUN(test_entity_pool_registry_failed_creation_preserves_free_slot);
    GUARD_C_RUN(test_failed_slot_growth_preserves_entities_and_allows_retry);
    GUARD_C_RUN(test_migration_can_retry_when_destination_slot_growth_is_refused);
    GUARD_C_RUN(test_migration_prepares_entire_branch_before_notification);
    GUARD_C_RUN(test_creation_commits_only_after_strings_roots_and_indexes_are_ready);
    GUARD_C_RUN(test_failed_metadata_changes_keep_original_values_and_parent);
    GUARD_C_RUN(test_entity_layer_rejects_values_outside_mask_range);
    GUARD_C_RUN(test_scene_work_state_preserves_requests_and_tracks_editor_callbacks);
    GUARD_C_RUN(test_extension_demand_preserves_periodic_hooks_and_allows_synchronization_only_hooks);
    GUARD_C_RUN(test_scene_creation_preserves_callback_order_across_pool_growth);
    GUARD_C_RUN(test_replacing_scene_in_callback_stops_original_frame);
    GUARD_C_RUN(test_handles_stay_stale_across_scene_and_entity_registry_restarts);
    GUARD_C_RUN(test_temporary_hides_follow_subtree_and_preserve_requested_state);
    GUARD_C_RUN(test_exhausted_slot_generation_never_wraps);
    return GUARD_C_END();
}
