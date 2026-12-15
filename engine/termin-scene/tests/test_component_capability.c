#include "guard_c.h"

#include "core/tc_archetype.h"
#include "core/tc_component.h"
#include "core/tc_component_capability.h"
#include "core/tc_entity_pool.h"
#include "core/tc_entity_pool_registry.h"
#include "core/tc_scene.h"
#include <float.h>
#include <math.h>
#include <tc_profiler.h>

static bool count_components(tc_component* c, void* user_data) {
    (void)c;
    int* count = (int*)user_data;
    (*count)++;
    return true;
}

typedef struct {
    tc_component* items[4];
    int count;
} component_order;

static void append_component_order(component_order* order, tc_component* c) {
    if (order && order->count < 4) {
        order->items[order->count++] = c;
    }
}

static bool collect_component_order(tc_component* c, void* user_data) {
    component_order* order = (component_order*)user_data;
    if (order->count < 4) {
        order->items[order->count++] = c;
    }
    return true;
}

static void count_capability_destroy(void* payload) {
    int* count = (int*)payload;
    (*count)++;
}

typedef struct {
    tc_component component;
    int removed_count;
    int removed_from_entity_count;
    int active_count;
    int inactive_count;
    int last_event;
    bool remove_on_activation;
    int references;
    int references_after_removal;
    uint64_t active_soa_mask;
} lifecycle_probe_component;

static void lifecycle_probe_active(tc_component* component) {
    lifecycle_probe_component* probe = (lifecycle_probe_component*)component;
    probe->active_count++;
    probe->active_soa_mask =
        tc_entity_pool_soa_mask(tc_entity_pool_registry_get(component->owner.pool), component->owner.id);
    if (probe->remove_on_activation) {
        tc_entity_handle owner = component->owner;
        tc_entity_pool_remove_component(tc_entity_pool_registry_get(owner.pool), owner.id, component);
        probe->references_after_removal = probe->references;
    }
}

static void lifecycle_probe_retain(tc_component* c) { ((lifecycle_probe_component*)c)->references++; }
static void lifecycle_probe_release(tc_component* c) { ((lifecycle_probe_component*)c)->references--; }

static void lifecycle_probe_inactive(tc_component* component) {
    ((lifecycle_probe_component*)component)->inactive_count++;
}

static void lifecycle_probe_on_removed(tc_component* component) {
    lifecycle_probe_component* probe = (lifecycle_probe_component*)component;
    probe->removed_count++;
    probe->last_event = 1;
}

static void lifecycle_probe_on_removed_from_entity(tc_component* component) {
    lifecycle_probe_component* probe = (lifecycle_probe_component*)component;
    probe->removed_from_entity_count++;
    probe->last_event = 2;
}

typedef struct {
    tc_component component;
    int start_count;
    int update_count;
    int fixed_update_count;
    int late_update_count;
    float last_update_dt;
    float last_fixed_update_dt;
    float last_late_update_dt;
    const tc_scene_handle* reset_clock_on_fixed;
    int* order_counter;
    int late_update_order;
    component_order* update_log;
    component_order* fixed_update_log;
    component_order* late_update_log;
} scheduler_probe_component;

static void scheduler_probe_start(tc_component* component) {
    ((scheduler_probe_component*)component)->start_count++;
}

static void scheduler_probe_update(tc_component* component, float dt) {
    scheduler_probe_component* probe = (scheduler_probe_component*)component;
    probe->update_count++;
    probe->last_update_dt = dt;
    append_component_order(probe->update_log, component);
}

static void scheduler_probe_fixed_update(tc_component* component, float dt) {
    scheduler_probe_component* probe = (scheduler_probe_component*)component;
    probe->fixed_update_count++;
    probe->last_fixed_update_dt = dt;
    append_component_order(probe->fixed_update_log, component);
    if (probe->reset_clock_on_fixed)
        tc_scene_reset_accumulated_time(*probe->reset_clock_on_fixed);
}

static void scheduler_probe_late_update(tc_component* component, float dt) {
    scheduler_probe_component* probe = (scheduler_probe_component*)component;
    probe->late_update_count++;
    probe->last_late_update_dt = dt;
    append_component_order(probe->late_update_log, component);
    if (probe->order_counter) {
        probe->late_update_order = ++(*probe->order_counter);
    }
}

static const tc_component_vtable scheduler_probe_vtable = {
    .start = scheduler_probe_start,
    .update = scheduler_probe_update,
    .fixed_update = scheduler_probe_fixed_update,
    .late_update = scheduler_probe_late_update,
};

static void scheduler_probe_init(scheduler_probe_component* probe) {
    memset(probe, 0, sizeof(*probe));
    tc_component_init(&probe->component, &scheduler_probe_vtable);
    tc_component_set_declared_type_name(&probe->component, "SchedulerProbe");
    tc_component_set_lifecycle_capabilities(&probe->component, false, false, false);
}

typedef struct {
    tc_component component;
    tc_scene_handle scene;
    tc_component* component_to_register;
    int start_count;
} registering_start_component;

static void registering_start(tc_component* component) {
    registering_start_component* probe = (registering_start_component*)component;
    probe->start_count++;
    tc_scene_register_component(probe->scene, probe->component_to_register);
}

static const tc_component_vtable registering_start_vtable = {
    .start = registering_start,
};

static void
registering_start_init(registering_start_component* probe, tc_scene_handle scene, tc_component* component_to_register) {
    memset(probe, 0, sizeof(*probe));
    tc_component_init(&probe->component, &registering_start_vtable);
    tc_component_set_declared_type_name(&probe->component, "RegisteringStartProbe");
    probe->scene = scene;
    probe->component_to_register = component_to_register;
}

static const tc_section_timing*
find_profile_section(const tc_frame_profile* frame, int parent_index, const char* name) {
    for (int i = 0; i < frame->section_count; i++) {
        const tc_section_timing* section = &frame->sections[i];
        if (section->parent_index == parent_index && strcmp(section->name, name) == 0) {
            return section;
        }
    }
    return NULL;
}

static int profile_section_index(const tc_frame_profile* frame, const tc_section_timing* section) {
    return section ? (int)(section - frame->sections) : -1;
}

static const tc_component_vtable lifecycle_probe_vtable = {
    .on_scene_active = lifecycle_probe_active,
    .on_scene_inactive = lifecycle_probe_inactive,
    .on_removed_from_entity = lifecycle_probe_on_removed_from_entity,
    .on_removed = lifecycle_probe_on_removed,
};

static void lifecycle_probe_init(lifecycle_probe_component* probe) {
    memset(probe, 0, sizeof(*probe));
    tc_component_init(&probe->component, &lifecycle_probe_vtable);
}

GUARD_C_TEST(test_capability_register_and_attach) {
    tc_component_cap_id cap = tc_component_capability_register("test.capability");
    GUARD_C_REQUIRE(cap != TC_COMPONENT_CAPABILITY_INVALID_ID);
    GUARD_C_CHECK(tc_component_capability_valid(cap));
    GUARD_C_CHECK_EQ_UINT(cap, tc_component_capability_register("test.capability"));

    tc_component component;
    tc_component_init(&component, NULL);

    int marker = 42;
    GUARD_C_REQUIRE(tc_component_attach_capability(&component, cap, &marker));
    GUARD_C_CHECK(tc_component_has_capability(&component, cap));
    GUARD_C_CHECK_PTR_EQ(&marker, tc_component_get_capability(&component, cap));

    tc_component_detach_capability(&component, cap);
    GUARD_C_CHECK_FALSE(tc_component_has_capability(&component, cap));
    GUARD_C_CHECK_PTR_EQ(NULL, tc_component_get_capability(&component, cap));

    return 0;
}

GUARD_C_TEST(test_scene_capability_iteration) {
    tc_component_cap_id cap = tc_component_capability_register("test.scene_capability");
    GUARD_C_REQUIRE(cap != TC_COMPONENT_CAPABILITY_INVALID_ID);

    tc_scene_handle scene = tc_scene_new_named("capability-scene");
    GUARD_C_REQUIRE(tc_scene_alive(scene));

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);

    tc_entity_id entity = tc_entity_pool_alloc(pool, "entity");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    tc_component component;
    tc_component_init(&component, NULL);

    int payload = 7;
    GUARD_C_REQUIRE(tc_component_attach_capability(&component, cap, &payload));

    tc_entity_pool_add_component(pool, entity, &component);
    GUARD_C_CHECK(tc_component_has_capability(&component, cap));
    GUARD_C_CHECK_EQ_INT(1, tc_scene_capability_count(scene, cap));

    int count = 0;
    tc_scene_foreach_with_capability(scene, cap, count_components, &count, TC_SCENE_FILTER_NONE);
    GUARD_C_CHECK_EQ_INT(1, count);

    tc_entity_pool_remove_component(pool, entity, &component);
    GUARD_C_CHECK_EQ_INT(0, tc_scene_capability_count(scene, cap));

    tc_scene_free(scene);

    return 0;
}

GUARD_C_TEST(test_scene_capability_priority_iteration) {
    tc_component_cap_id cap = tc_component_capability_register("test.scene_capability_priority");
    GUARD_C_REQUIRE(cap != TC_COMPONENT_CAPABILITY_INVALID_ID);

    tc_scene_handle scene = tc_scene_new_named("capability-priority-scene");
    GUARD_C_REQUIRE(tc_scene_alive(scene));

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);

    tc_entity_id entity = tc_entity_pool_alloc(pool, "entity");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    tc_component low;
    tc_component high;
    tc_component mid;
    tc_component_init(&low, NULL);
    tc_component_init(&high, NULL);
    tc_component_init(&mid, NULL);
    tc_component_set_declared_type_name(&low, "LowProbe");
    tc_component_set_declared_type_name(&high, "HighProbe");
    tc_component_set_declared_type_name(&mid, "MidProbe");

    int low_payload = 1;
    int high_payload = 2;
    int mid_payload = 3;
    GUARD_C_REQUIRE(tc_component_attach_capability(&low, cap, &low_payload));
    GUARD_C_REQUIRE(tc_component_attach_capability(&high, cap, &high_payload));
    GUARD_C_REQUIRE(tc_component_attach_capability(&mid, cap, &mid_payload));
    GUARD_C_REQUIRE(tc_component_set_capability_priority(&low, cap, 0));
    GUARD_C_REQUIRE(tc_component_set_capability_priority(&high, cap, 10));
    GUARD_C_REQUIRE(tc_component_set_capability_priority(&mid, cap, 5));

    tc_entity_pool_add_component(pool, entity, &low);
    tc_entity_pool_add_component(pool, entity, &high);
    tc_entity_pool_add_component(pool, entity, &mid);
    GUARD_C_CHECK_EQ_INT(3, tc_scene_capability_count(scene, cap));

    component_order order = {0};
    tc_scene_foreach_with_capability(scene, cap, collect_component_order, &order, TC_SCENE_FILTER_NONE);
    GUARD_C_CHECK_EQ_INT(3, order.count);
    GUARD_C_CHECK_PTR_EQ(&high, order.items[0]);
    GUARD_C_CHECK_PTR_EQ(&mid, order.items[1]);
    GUARD_C_CHECK_PTR_EQ(&low, order.items[2]);

    GUARD_C_REQUIRE(tc_component_set_capability_priority(&low, cap, 20));

    order = (component_order){0};
    tc_scene_foreach_with_capability(scene, cap, collect_component_order, &order, TC_SCENE_FILTER_NONE);
    GUARD_C_CHECK_EQ_INT(3, order.count);
    GUARD_C_CHECK_PTR_EQ(&low, order.items[0]);
    GUARD_C_CHECK_PTR_EQ(&high, order.items[1]);
    GUARD_C_CHECK_PTR_EQ(&mid, order.items[2]);

    tc_entity_pool_remove_component(pool, entity, &low);
    tc_entity_pool_remove_component(pool, entity, &high);
    tc_entity_pool_remove_component(pool, entity, &mid);

    tc_scene_free(scene);

    return 0;
}

GUARD_C_TEST(test_scene_capability_detach_repairs_intrusive_index) {
    tc_component_cap_id cap =
        tc_component_capability_register_with_destructor("test.scene_capability_detach", count_capability_destroy);
    GUARD_C_REQUIRE(cap != TC_COMPONENT_CAPABILITY_INVALID_ID);

    uint32_t slot = 0;
    GUARD_C_REQUIRE(tc_component_capability_slot(cap, &slot));

    tc_scene_handle scene = tc_scene_new_named("capability-detach-scene");
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "entity");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    tc_component low;
    tc_component high;
    tc_component mid;
    tc_component_init(&low, NULL);
    tc_component_init(&high, NULL);
    tc_component_init(&mid, NULL);
    tc_component_set_declared_type_name(&low, "LowProbe");
    tc_component_set_declared_type_name(&high, "HighProbe");
    tc_component_set_declared_type_name(&mid, "MidProbe");

    int low_destroy_count = 0;
    int high_destroy_count = 0;
    int mid_destroy_count = 0;
    GUARD_C_REQUIRE(tc_component_attach_capability(&low, cap, &low_destroy_count));
    GUARD_C_REQUIRE(tc_component_attach_capability(&high, cap, &high_destroy_count));
    GUARD_C_REQUIRE(tc_component_attach_capability(&mid, cap, &mid_destroy_count));
    GUARD_C_REQUIRE(tc_component_set_capability_priority(&low, cap, 0));
    GUARD_C_REQUIRE(tc_component_set_capability_priority(&high, cap, 10));
    GUARD_C_REQUIRE(tc_component_set_capability_priority(&mid, cap, 5));
    tc_entity_pool_add_component(pool, entity, &low);
    tc_entity_pool_add_component(pool, entity, &high);
    tc_entity_pool_add_component(pool, entity, &mid);

    tc_component_detach_capability(&mid, cap);
    GUARD_C_CHECK_EQ_INT(1, mid_destroy_count);
    GUARD_C_CHECK_EQ_INT(2, tc_scene_capability_count(scene, cap));
    GUARD_C_CHECK_PTR_EQ(&low, high.capability_next[slot]);
    GUARD_C_CHECK_PTR_EQ(&high, low.capability_prev[slot]);
    GUARD_C_CHECK_PTR_EQ(NULL, mid.capability_prev[slot]);
    GUARD_C_CHECK_PTR_EQ(NULL, mid.capability_next[slot]);
    component_order order = {0};
    tc_scene_foreach_with_capability(scene, cap, collect_component_order, &order, TC_SCENE_FILTER_NONE);
    GUARD_C_CHECK_EQ_INT(2, order.count);
    GUARD_C_CHECK_PTR_EQ(&high, order.items[0]);
    GUARD_C_CHECK_PTR_EQ(&low, order.items[1]);

    tc_component_detach_capability(&mid, cap);
    GUARD_C_CHECK_EQ_INT(1, mid_destroy_count);
    GUARD_C_REQUIRE(tc_component_attach_capability(&mid, cap, &mid_destroy_count));
    GUARD_C_CHECK_EQ_INT(3, tc_scene_capability_count(scene, cap));

    tc_component_detach_capability(&high, cap);
    GUARD_C_CHECK_EQ_INT(1, high_destroy_count);
    GUARD_C_CHECK_EQ_INT(2, tc_scene_capability_count(scene, cap));
    GUARD_C_CHECK_PTR_EQ(NULL, mid.capability_prev[slot]);
    GUARD_C_CHECK_PTR_EQ(&low, mid.capability_next[slot]);
    GUARD_C_REQUIRE(tc_component_attach_capability(&high, cap, &high_destroy_count));

    tc_component_detach_capability(&low, cap);
    GUARD_C_CHECK_EQ_INT(1, low_destroy_count);
    GUARD_C_CHECK_EQ_INT(2, tc_scene_capability_count(scene, cap));
    GUARD_C_CHECK_PTR_EQ(NULL, mid.capability_next[slot]);
    GUARD_C_REQUIRE(tc_component_attach_capability(&low, cap, &low_destroy_count));

    order = (component_order){0};
    tc_scene_foreach_with_capability(scene, cap, collect_component_order, &order, TC_SCENE_FILTER_NONE);
    GUARD_C_CHECK_EQ_INT(3, order.count);
    GUARD_C_CHECK_PTR_EQ(&high, order.items[0]);
    GUARD_C_CHECK_PTR_EQ(&mid, order.items[1]);
    GUARD_C_CHECK_PTR_EQ(&low, order.items[2]);

    tc_component_detach_capability(&high, cap);
    tc_component_clear_capabilities(&mid);
    tc_component_detach_capability(&low, cap);
    GUARD_C_CHECK_EQ_INT(2, high_destroy_count);
    GUARD_C_CHECK_EQ_INT(2, mid_destroy_count);
    GUARD_C_CHECK_EQ_INT(2, low_destroy_count);
    GUARD_C_CHECK_EQ_INT(0, tc_scene_capability_count(scene, cap));

    tc_entity_pool_remove_component(pool, entity, &low);
    tc_entity_pool_remove_component(pool, entity, &high);
    tc_entity_pool_remove_component(pool, entity, &mid);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_component_removal_lifecycle_runs_once_in_order) {
    tc_scene_handle scene = tc_scene_new_named("component-removal-lifecycle");
    GUARD_C_REQUIRE(tc_scene_alive(scene));

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);

    tc_entity_id direct_remove_entity = tc_entity_pool_alloc(pool, "direct-remove");
    GUARD_C_REQUIRE(tc_entity_id_valid(direct_remove_entity));
    lifecycle_probe_component direct_probe;
    lifecycle_probe_init(&direct_probe);
    tc_entity_pool_add_component(pool, direct_remove_entity, &direct_probe.component);
    tc_entity_pool_remove_component(pool, direct_remove_entity, &direct_probe.component);
    GUARD_C_CHECK_EQ_INT(1, direct_probe.removed_count);
    GUARD_C_CHECK_EQ_INT(1, direct_probe.removed_from_entity_count);
    GUARD_C_CHECK_EQ_INT(2, direct_probe.last_event);

    tc_entity_id entity_remove_entity = tc_entity_pool_alloc(pool, "entity-remove");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity_remove_entity));
    lifecycle_probe_component entity_probe;
    lifecycle_probe_init(&entity_probe);
    tc_entity_pool_add_component(pool, entity_remove_entity, &entity_probe.component);
    tc_entity_pool_free(pool, entity_remove_entity);
    GUARD_C_CHECK_EQ_INT(1, entity_probe.removed_count);
    GUARD_C_CHECK_EQ_INT(1, entity_probe.removed_from_entity_count);
    GUARD_C_CHECK_EQ_INT(2, entity_probe.last_event);

    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_duplicate_component_type_does_not_replace_another_slot) {
    tc_scene_handle scene = tc_scene_new_named("unique-types");
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "owner");
    tc_component first, second, duplicate;
    tc_component_init(&first, NULL);
    tc_component_init(&second, NULL);
    tc_component_init(&duplicate, NULL);
    tc_component_set_declared_type_name(&first, "First");
    tc_component_set_declared_type_name(&second, "Second");
    tc_component_set_declared_type_name(&duplicate, "First");
    GUARD_C_REQUIRE(tc_entity_pool_add_component_checked(pool, entity, &first));
    GUARD_C_REQUIRE(tc_entity_pool_add_component_checked(pool, entity, &second));
    GUARD_C_CHECK(!tc_entity_pool_add_component_checked(pool, entity, &duplicate));
    GUARD_C_CHECK(!tc_entity_pool_replace_component_at_checked(pool, entity, 1, &second, &duplicate));
    GUARD_C_CHECK(!tc_entity_id_valid(duplicate.owner.id));
    GUARD_C_CHECK_EQ_UINT(2, tc_entity_pool_component_count(pool, entity));
    GUARD_C_CHECK_PTR_EQ(&first, tc_entity_pool_component_at(pool, entity, 0));
    GUARD_C_CHECK_PTR_EQ(&second, tc_entity_pool_component_at(pool, entity, 1));
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_component_activity_on_replacement_and_scene_migration) {
    tc_scene_handle first = tc_scene_new_named("first");
    tc_scene_handle second = tc_scene_new_named("second");
    tc_entity_pool* source = tc_scene_entity_pool(first);
    tc_entity_id entity = tc_entity_pool_alloc(source, "moving");
    lifecycle_probe_component original, replacement;
    lifecycle_probe_init(&original);
    lifecycle_probe_init(&replacement);
    tc_scene_set_mode(first, TC_SCENE_MODE_STOP);
    tc_entity_pool_add_component(source, entity, &original.component);
    GUARD_C_CHECK_EQ_INT(1, original.active_count);
    GUARD_C_REQUIRE(tc_entity_pool_replace_component_at_checked(source, entity, 0,
                                                                 &original.component, &replacement.component));
    GUARD_C_CHECK_EQ_INT(1, original.inactive_count);
    GUARD_C_CHECK_EQ_INT(1, replacement.active_count);
    tc_entity_id moved = tc_entity_pool_migrate(source, entity, tc_scene_entity_pool(second));
    GUARD_C_REQUIRE(tc_entity_id_valid(moved));
    GUARD_C_CHECK_EQ_INT(1, replacement.inactive_count);
    GUARD_C_CHECK_EQ_INT(1, replacement.active_count);
    tc_scene_set_mode(second, TC_SCENE_MODE_PLAY);
    GUARD_C_CHECK_EQ_INT(2, replacement.active_count);
    tc_scene_free(first);
    tc_scene_free(second);
    GUARD_C_CHECK_EQ_INT(2, replacement.inactive_count);
    return 0;
}

GUARD_C_TEST(test_migration_activates_components_after_soa_transfer) {
    tc_scene_handle first = tc_scene_new_named("source");
    tc_scene_handle second = tc_scene_new_named("destination");
    tc_scene_set_mode(second, TC_SCENE_MODE_PLAY);
    tc_entity_pool* source = tc_scene_entity_pool(first);
    tc_entity_id entity = tc_entity_pool_alloc(source, "moving");
    tc_soa_type_id type = tc_entity_pool_register_soa_type(
        source, &(tc_soa_type_desc){.name = "ActivationValue", .element_size = sizeof(int)});
    GUARD_C_REQUIRE(type != TC_SOA_TYPE_INVALID);
    tc_entity_pool_add_soa(source, entity, type);
    lifecycle_probe_component probe;
    lifecycle_probe_init(&probe);
    tc_entity_pool_add_component(source, entity, &probe.component);
    GUARD_C_CHECK_EQ_INT(0, probe.active_count);
    tc_entity_id moved = tc_entity_pool_migrate(source, entity, tc_scene_entity_pool(second));
    GUARD_C_REQUIRE(tc_entity_id_valid(moved));
    GUARD_C_CHECK_EQ_INT(1, probe.active_count);
    GUARD_C_CHECK(probe.active_soa_mask == (1ULL << type));
    tc_scene_free(first);
    tc_scene_free(second);
    return 0;
}

GUARD_C_TEST(test_activation_keeps_self_removing_component_alive_through_its_callback) {
    static const tc_component_ref_vtable refs = {.retain = lifecycle_probe_retain, .release = lifecycle_probe_release};
    tc_scene_handle scene = tc_scene_new_named("self-removal");
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "owner");
    lifecycle_probe_component probe;
    lifecycle_probe_init(&probe);
    probe.component.ref_vtable = &refs;
    probe.remove_on_activation = true;
    tc_entity_pool_add_component(pool, entity, &probe.component);
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    GUARD_C_CHECK(probe.references_after_removal > 0);
    GUARD_C_CHECK_EQ_INT(0, probe.references);
    GUARD_C_CHECK_EQ_INT(1, probe.inactive_count);
    GUARD_C_CHECK_EQ_INT(1, probe.removed_count);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_attached_lifecycle_capabilities_reindex_scene_scheduler) {
    tc_scene_handle scene = tc_scene_new_named("lifecycle-reindex");
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_scene_set_fixed_timestep(scene, 1.0);

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "entity");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    scheduler_probe_component probe;
    scheduler_probe_init(&probe);
    tc_entity_pool_add_component(pool, entity, &probe.component);
    GUARD_C_CHECK_EQ_INT(0, tc_scene_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(0, tc_scene_fixed_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(0, tc_scene_late_update_list_count(scene));

    tc_component_set_lifecycle_capabilities(&probe.component, true, true, true);
    GUARD_C_CHECK_EQ_INT(1, tc_scene_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(1, tc_scene_fixed_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(1, tc_scene_late_update_list_count(scene));

    tc_scene_update(scene, 1.0);
    GUARD_C_CHECK_EQ_INT(1, probe.update_count);
    GUARD_C_CHECK_EQ_INT(1, probe.fixed_update_count);
    GUARD_C_CHECK_EQ_INT(1, probe.late_update_count);

    tc_component_set_lifecycle_capabilities(&probe.component, false, false, false);
    GUARD_C_CHECK_EQ_INT(0, tc_scene_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(0, tc_scene_fixed_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(0, tc_scene_late_update_list_count(scene));

    tc_scene_update(scene, 1.0);
    GUARD_C_CHECK_EQ_INT(1, probe.update_count);
    GUARD_C_CHECK_EQ_INT(1, probe.fixed_update_count);
    GUARD_C_CHECK_EQ_INT(1, probe.late_update_count);

    scheduler_probe_component direct_probe;
    scheduler_probe_init(&direct_probe);
    tc_scene_register_component(scene, &direct_probe.component);
    tc_component_set_lifecycle_capabilities(&direct_probe.component, true, false, true);
    GUARD_C_CHECK_EQ_INT(1, tc_scene_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(0, tc_scene_fixed_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(1, tc_scene_late_update_list_count(scene));
    tc_scene_unregister_component(scene, &direct_probe.component);
    GUARD_C_CHECK_EQ_INT(0, tc_scene_update_list_count(scene));
    GUARD_C_CHECK_EQ_INT(0, tc_scene_late_update_list_count(scene));

    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_runtime_time_scale_controls_simulation_progress) {
    tc_scene_handle scene = tc_scene_new_named("runtime-time-scale");
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_scene_set_fixed_timestep(scene, 0.25);

    scheduler_probe_component probe;
    scheduler_probe_init(&probe);
    probe.component.active_in_editor = true;
    tc_scene_register_component(scene, &probe.component);
    tc_component_set_lifecycle_capabilities(&probe.component, true, true, true);

    GUARD_C_CHECK(fabs(tc_scene_time_scale(scene) - 1.0) < 1e-12);
    tc_scene_set_time_scale(scene, 0.5);
    tc_scene_update(scene, 0.25);
    GUARD_C_CHECK_EQ_INT(1, probe.update_count);
    GUARD_C_CHECK_EQ_INT(0, probe.fixed_update_count);
    GUARD_C_CHECK_EQ_INT(1, probe.late_update_count);
    GUARD_C_CHECK(fabs(probe.last_update_dt - 0.125f) < 1e-6f);
    GUARD_C_CHECK(fabs(probe.last_late_update_dt - 0.125f) < 1e-6f);
    GUARD_C_CHECK(fabs(tc_scene_accumulated_time(scene) - 0.125) < 1e-12);

    tc_scene_update(scene, 0.25);
    GUARD_C_CHECK_EQ_INT(1, probe.fixed_update_count);
    GUARD_C_CHECK(fabs(probe.last_fixed_update_dt - 0.25f) < 1e-6f);
    GUARD_C_CHECK(fabs(tc_scene_accumulated_time(scene)) < 1e-12);

    tc_scene_set_time_scale(scene, 0.0);
    tc_scene_update(scene, 1.0);
    GUARD_C_CHECK_EQ_INT(3, probe.update_count);
    GUARD_C_CHECK_EQ_INT(1, probe.fixed_update_count);
    GUARD_C_CHECK(fabs(probe.last_update_dt) < 1e-6f);
    GUARD_C_CHECK(fabs(probe.last_late_update_dt) < 1e-6f);
    GUARD_C_CHECK(fabs(tc_scene_accumulated_time(scene)) < 1e-12);

    tc_scene_set_time_scale(scene, -1.0);
    tc_scene_set_time_scale(scene, NAN);
    GUARD_C_CHECK(fabs(tc_scene_time_scale(scene)) < 1e-12);

    tc_scene_reset_accumulated_time(scene);
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    tc_scene_editor_update(scene, 0.25);
    GUARD_C_CHECK_EQ_INT(2, probe.fixed_update_count);
    GUARD_C_CHECK(fabs(probe.last_update_dt - 0.25f) < 1e-6f);
    GUARD_C_CHECK(fabs(probe.last_fixed_update_dt - 0.25f) < 1e-6f);
    GUARD_C_CHECK(fabs(probe.last_late_update_dt - 0.25f) < 1e-6f);

    tc_scene_unregister_component(scene, &probe.component);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_scene_rejects_invalid_time_without_consuming_the_frame) {
    for (int editor = 0; editor <= 1; ++editor) {
        tc_scene_handle scene = tc_scene_new_named("invalid-time");
        tc_scene_set_mode(scene, editor ? TC_SCENE_MODE_STOP : TC_SCENE_MODE_PLAY);
        void (*tick)(tc_scene_handle, double) = editor ? tc_scene_editor_update : tc_scene_update;
        tc_scene_set_fixed_timestep(scene, 0.25);
        tick(scene, 0.125);

        scheduler_probe_component probe;
        scheduler_probe_init(&probe);
        probe.component.active_in_editor = true;
        tc_scene_register_component(scene, &probe.component);
        tc_component_set_lifecycle_capabilities(&probe.component, true, true, true);

        const double invalid[] = {-1.0, NAN, INFINITY, -INFINITY, DBL_MAX, DBL_MIN};
        for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
            tc_scene_set_fixed_timestep(scene, invalid[i]);
            GUARD_C_CHECK(tc_scene_fixed_timestep(scene) == 0.25);
            tick(scene, invalid[i]);
            GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.125);
        }
        tc_scene_set_fixed_timestep(scene, 0.0);
        GUARD_C_CHECK(tc_scene_fixed_timestep(scene) == 0.25);
        // These fit in a float, but addition or subtraction would not advance the clock.
        tc_scene_set_fixed_timestep(scene, 1.0e-20);
        GUARD_C_CHECK(tc_scene_fixed_timestep(scene) == 0.25);
        tick(scene, 1.0e-20);
        tick(scene, 1.0e20);
        if (!editor) {
            tc_scene_set_time_scale(scene, DBL_MAX);
            tick(scene, 2.0);
            tc_scene_set_time_scale(scene, DBL_MIN);
            tick(scene, DBL_MIN);
            tc_scene_set_time_scale(scene, 1.0);
        }
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.125);
        GUARD_C_CHECK_EQ_INT(0, probe.start_count);
        GUARD_C_CHECK_EQ_INT(0, probe.fixed_update_count);
        GUARD_C_CHECK_EQ_INT(0, probe.update_count);
        GUARD_C_CHECK_EQ_INT(0, probe.late_update_count);

        tick(scene, 0.75);
        GUARD_C_CHECK_EQ_INT(1, probe.start_count);
        GUARD_C_CHECK_EQ_INT(3, probe.fixed_update_count);
        GUARD_C_CHECK_EQ_INT(1, probe.update_count);
        GUARD_C_CHECK_EQ_INT(1, probe.late_update_count);
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.125);
        tick(scene, 0.125);
        GUARD_C_CHECK_EQ_INT(4, probe.fixed_update_count);
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.0);
        tc_scene_unregister_component(scene, &probe.component);
        tc_scene_free(scene);
    }
    return 0;
}

GUARD_C_TEST(test_scene_defers_excess_fixed_steps_and_preserves_fractional_time) {
    for (int editor = 0; editor <= 1; ++editor) {
        tc_scene_handle scene = tc_scene_new_named("fixed-step-budget");
        tc_scene_set_mode(scene, editor ? TC_SCENE_MODE_STOP : TC_SCENE_MODE_PLAY);
        void (*tick)(tc_scene_handle, double) = editor ? tc_scene_editor_update : tc_scene_update;
        tc_scene_set_fixed_timestep(scene, 0.25);
        scheduler_probe_component probe;
        scheduler_probe_init(&probe);
        probe.component.active_in_editor = true;
        tc_scene_register_component(scene, &probe.component);
        tc_component_set_lifecycle_capabilities(&probe.component, true, true, true);

        const double dt = (TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE + 2) * 0.25 + 0.125;
        tick(scene, dt);
        GUARD_C_CHECK_EQ_INT(TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE, probe.fixed_update_count);
        GUARD_C_CHECK_EQ_INT(1, probe.update_count);
        GUARD_C_CHECK(probe.last_update_dt == dt);
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.625);
        tc_scene_set_time_scale(scene, 0.0);
        if (!editor) {
            tick(scene, 1.0);
            GUARD_C_CHECK_EQ_INT(TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE, probe.fixed_update_count);
            GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.625);
            tc_scene_set_time_scale(scene, 1.0);
        }
        tick(scene, 0.0);
        GUARD_C_CHECK_EQ_INT(TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE + 2, probe.fixed_update_count);
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.125);
        tick(scene, 0.125);
        GUARD_C_CHECK_EQ_INT(TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE + 3, probe.fixed_update_count);
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.0);

        // A reset from the first callback also cancels the second step.
        probe.reset_clock_on_fixed = &scene;
        tick(scene, 0.5);
        GUARD_C_CHECK_EQ_INT(TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE + 4, probe.fixed_update_count);
        GUARD_C_CHECK(tc_scene_accumulated_time(scene) == 0.0);
        tc_scene_unregister_component(scene, &probe.component);
        tc_scene_free(scene);
    }
    return 0;
}

GUARD_C_TEST(test_lifecycle_priorities_are_per_component_and_per_stage) {
    tc_scene_handle scene = tc_scene_new_named("lifecycle-priority-scene");
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_scene_set_fixed_timestep(scene, 1.0);

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "shared-owner");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    scheduler_probe_component first;
    scheduler_probe_component second;
    scheduler_probe_component third;
    scheduler_probe_init(&first);
    scheduler_probe_init(&second);
    scheduler_probe_init(&third);
    tc_component_set_declared_type_name(&first.component, "FirstProbe");
    tc_component_set_declared_type_name(&second.component, "SecondProbe");
    tc_component_set_declared_type_name(&third.component, "ThirdProbe");

    tc_component_set_lifecycle_capabilities(&first.component, true, true, true);
    tc_component_set_lifecycle_capabilities(&second.component, true, true, true);
    tc_component_set_lifecycle_capabilities(&third.component, true, true, true);

    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&first.component, TC_COMPONENT_LIFECYCLE_UPDATE, 20));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&second.component, TC_COMPONENT_LIFECYCLE_UPDATE, 10));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&third.component, TC_COMPONENT_LIFECYCLE_UPDATE, 0));

    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&third.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 20));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&second.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 10));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&first.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 0));

    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&second.component, TC_COMPONENT_LIFECYCLE_LATE_UPDATE, 20));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&first.component, TC_COMPONENT_LIFECYCLE_LATE_UPDATE, 10));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&third.component, TC_COMPONENT_LIFECYCLE_LATE_UPDATE, 0));

    component_order update_log = {0};
    component_order fixed_log = {0};
    component_order late_log = {0};
    scheduler_probe_component* probes[] = {&first, &second, &third};
    for (size_t i = 0; i < 3; i++) {
        probes[i]->update_log = &update_log;
        probes[i]->fixed_update_log = &fixed_log;
        probes[i]->late_update_log = &late_log;
        tc_entity_pool_add_component(pool, entity, &probes[i]->component);
    }

    tc_scene_update(scene, 1.0);
    GUARD_C_CHECK_PTR_EQ(&first.component, update_log.items[0]);
    GUARD_C_CHECK_PTR_EQ(&second.component, update_log.items[1]);
    GUARD_C_CHECK_PTR_EQ(&third.component, update_log.items[2]);
    GUARD_C_CHECK_PTR_EQ(&third.component, fixed_log.items[0]);
    GUARD_C_CHECK_PTR_EQ(&second.component, fixed_log.items[1]);
    GUARD_C_CHECK_PTR_EQ(&first.component, fixed_log.items[2]);
    GUARD_C_CHECK_PTR_EQ(&second.component, late_log.items[0]);
    GUARD_C_CHECK_PTR_EQ(&first.component, late_log.items[1]);
    GUARD_C_CHECK_PTR_EQ(&third.component, late_log.items[2]);

    // A live change reindexes only the selected stage.
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&first.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 30));
    fixed_log = (component_order){0};
    update_log = (component_order){0};
    tc_scene_update(scene, 1.0);
    GUARD_C_CHECK_PTR_EQ(&first.component, fixed_log.items[0]);
    GUARD_C_CHECK_PTR_EQ(&first.component, update_log.items[0]);
    GUARD_C_CHECK_PTR_EQ(&second.component, update_log.items[1]);
    GUARD_C_CHECK_PTR_EQ(&third.component, update_log.items[2]);

    // Returning to an equal-priority group restores registration order rather
    // than the order in which setters happened to run.
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&third.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 0));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&first.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 0));
    GUARD_C_REQUIRE(tc_component_set_lifecycle_priority(&second.component, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, 0));
    fixed_log = (component_order){0};
    tc_scene_update(scene, 1.0);
    GUARD_C_CHECK_PTR_EQ(&first.component, fixed_log.items[0]);
    GUARD_C_CHECK_PTR_EQ(&second.component, fixed_log.items[1]);
    GUARD_C_CHECK_PTR_EQ(&third.component, fixed_log.items[2]);

    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_pending_start_scans_only_after_startability_changes) {
    tc_scene_handle scene = tc_scene_new_named("pending-start-revision");
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    GUARD_C_REQUIRE(tc_scene_alive(scene));

    scheduler_probe_component editor_probe;
    scheduler_probe_init(&editor_probe);
    tc_component_set_enabled(&editor_probe.component, false);
    tc_scene_register_component(scene, &editor_probe.component);

    tc_scene_editor_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(1, tc_scene_pending_start_scan_count(scene));
    GUARD_C_CHECK_EQ_INT(1, tc_scene_pending_start_visit_count(scene));
    GUARD_C_CHECK_EQ_INT(0, editor_probe.start_count);

    for (int i = 0; i < 8; ++i) {
        tc_scene_editor_update(scene, 0.0);
    }
    GUARD_C_CHECK_EQ_INT(1, tc_scene_pending_start_scan_count(scene));
    GUARD_C_CHECK_EQ_INT(1, tc_scene_pending_start_visit_count(scene));

    tc_component_set_enabled(&editor_probe.component, true);
    tc_scene_editor_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(2, tc_scene_pending_start_scan_count(scene));
    GUARD_C_CHECK_EQ_INT(0, editor_probe.start_count);

    tc_component_set_active_in_editor(&editor_probe.component, true);
    tc_scene_editor_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(3, tc_scene_pending_start_scan_count(scene));
    GUARD_C_CHECK_EQ_INT(1, editor_probe.start_count);
    tc_scene_editor_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(3, tc_scene_pending_start_scan_count(scene));
    GUARD_C_CHECK_EQ_INT(1, editor_probe.start_count);

    scheduler_probe_component runtime_probe;
    scheduler_probe_init(&runtime_probe);
    tc_scene_register_component(scene, &runtime_probe.component);
    tc_scene_editor_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(0, runtime_probe.start_count);
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    tc_scene_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(1, runtime_probe.start_count);
    tc_scene_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(1, runtime_probe.start_count);

    tc_scene_unregister_component(scene, &editor_probe.component);
    tc_scene_unregister_component(scene, &runtime_probe.component);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_pending_start_snapshot_handles_registration_during_start) {
    tc_scene_handle scene = tc_scene_new_named("pending-start-mutation");
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_REQUIRE(tc_scene_alive(scene));

    scheduler_probe_component added_probe;
    scheduler_probe_init(&added_probe);
    registering_start_component registering_probe;
    registering_start_init(&registering_probe, scene, &added_probe.component);
    tc_scene_register_component(scene, &registering_probe.component);

    tc_scene_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(1, registering_probe.start_count);
    GUARD_C_CHECK_EQ_INT(0, added_probe.start_count);
    GUARD_C_CHECK_EQ_INT(1, tc_scene_pending_start_count(scene));

    tc_scene_update(scene, 0.0);
    GUARD_C_CHECK_EQ_INT(1, registering_probe.start_count);
    GUARD_C_CHECK_EQ_INT(1, added_probe.start_count);
    GUARD_C_CHECK_EQ_INT(0, tc_scene_pending_start_count(scene));

    tc_scene_unregister_component(scene, &registering_probe.component);
    tc_scene_unregister_component(scene, &added_probe.component);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_scene_update_profiles_lifecycle_phase_and_component_instance) {
    tc_scene_handle scene = tc_scene_new_named("profiled-lifecycle");
    tc_scene_set_mode(scene, TC_SCENE_MODE_PLAY);
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_scene_set_fixed_timestep(scene, 1.0);

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id alpha = tc_entity_pool_alloc(pool, "alpha");
    tc_entity_id beta = tc_entity_pool_alloc(pool, "beta");
    GUARD_C_REQUIRE(tc_entity_id_valid(alpha));
    GUARD_C_REQUIRE(tc_entity_id_valid(beta));

    scheduler_probe_component alpha_probe;
    scheduler_probe_component beta_probe;
    scheduler_probe_init(&alpha_probe);
    scheduler_probe_init(&beta_probe);
    tc_component_set_lifecycle_capabilities(&alpha_probe.component, true, true, false);
    tc_component_set_lifecycle_capabilities(&beta_probe.component, true, true, false);
    tc_component_set_source_id(&alpha_probe.component, "source-a");
    tc_component_set_source_id(&beta_probe.component, "source-b");
    alpha_probe.component.active_in_editor = true;
    beta_probe.component.active_in_editor = true;
    tc_entity_pool_add_component(pool, alpha, &alpha_probe.component);
    tc_entity_pool_add_component(pool, beta, &beta_probe.component);

    tc_profiler_set_enabled(true);
    tc_profiler_clear_history();
    tc_profiler_begin_frame();
    tc_scene_update(scene, 2.0);
    tc_profiler_end_frame();

    const tc_frame_profile* frame = tc_profiler_history_at(0);
    GUARD_C_REQUIRE(frame != NULL);
    const tc_section_timing* start = find_profile_section(frame, -1, "Start");
    const tc_section_timing* fixed = find_profile_section(frame, -1, "Fixed Update");
    const tc_section_timing* update = find_profile_section(frame, -1, "Update");
    const tc_section_timing* extensions = find_profile_section(frame, -1, "Extensions");
    GUARD_C_REQUIRE(start != NULL);
    GUARD_C_REQUIRE(fixed != NULL);
    GUARD_C_REQUIRE(update != NULL);
    GUARD_C_REQUIRE(extensions != NULL);

    const int start_index = profile_section_index(frame, start);
    const int fixed_index = profile_section_index(frame, fixed);
    const int update_index = profile_section_index(frame, update);
    const char* alpha_name = "SchedulerProbe @ alpha [source-a]";
    const char* beta_name = "SchedulerProbe @ beta [source-b]";
    const tc_section_timing* alpha_start = find_profile_section(frame, start_index, alpha_name);
    const tc_section_timing* beta_start = find_profile_section(frame, start_index, beta_name);
    const tc_section_timing* alpha_fixed = find_profile_section(frame, fixed_index, alpha_name);
    const tc_section_timing* beta_fixed = find_profile_section(frame, fixed_index, beta_name);
    const tc_section_timing* alpha_update = find_profile_section(frame, update_index, alpha_name);
    const tc_section_timing* beta_update = find_profile_section(frame, update_index, beta_name);
    GUARD_C_REQUIRE(alpha_start != NULL);
    GUARD_C_REQUIRE(beta_start != NULL);
    GUARD_C_REQUIRE(alpha_fixed != NULL);
    GUARD_C_REQUIRE(beta_fixed != NULL);
    GUARD_C_REQUIRE(alpha_update != NULL);
    GUARD_C_REQUIRE(beta_update != NULL);
    GUARD_C_CHECK_EQ_INT(1, alpha_start->call_count);
    GUARD_C_CHECK_EQ_INT(1, beta_start->call_count);
    GUARD_C_CHECK_EQ_INT(2, alpha_fixed->call_count);
    GUARD_C_CHECK_EQ_INT(2, beta_fixed->call_count);
    GUARD_C_CHECK_EQ_INT(1, alpha_update->call_count);
    GUARD_C_CHECK_EQ_INT(1, beta_update->call_count);

    tc_profiler_clear_history();
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    tc_profiler_begin_frame();
    tc_scene_editor_update(scene, 1.0);
    tc_profiler_end_frame();
    frame = tc_profiler_history_at(0);
    GUARD_C_REQUIRE(frame != NULL);
    fixed = find_profile_section(frame, -1, "Fixed Update");
    update = find_profile_section(frame, -1, "Update");
    GUARD_C_REQUIRE(fixed != NULL);
    GUARD_C_REQUIRE(update != NULL);
    alpha_fixed = find_profile_section(frame, profile_section_index(frame, fixed), alpha_name);
    beta_fixed = find_profile_section(frame, profile_section_index(frame, fixed), beta_name);
    alpha_update = find_profile_section(frame, profile_section_index(frame, update), alpha_name);
    beta_update = find_profile_section(frame, profile_section_index(frame, update), beta_name);
    GUARD_C_REQUIRE(alpha_fixed != NULL);
    GUARD_C_REQUIRE(beta_fixed != NULL);
    GUARD_C_REQUIRE(alpha_update != NULL);
    GUARD_C_REQUIRE(beta_update != NULL);
    GUARD_C_CHECK_EQ_INT(1, alpha_fixed->call_count);
    GUARD_C_CHECK_EQ_INT(1, beta_fixed->call_count);
    GUARD_C_CHECK_EQ_INT(1, alpha_update->call_count);
    GUARD_C_CHECK_EQ_INT(1, beta_update->call_count);

    tc_profiler_clear_history();
    tc_profiler_set_enabled(false);
    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_component_reorder_preserves_attachment_and_lifecycle) {
    tc_scene_handle scene = tc_scene_new_named("component-reorder");
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "entity");
    GUARD_C_REQUIRE(tc_entity_id_valid(entity));

    lifecycle_probe_component first;
    lifecycle_probe_component second;
    lifecycle_probe_component third;
    lifecycle_probe_init(&first);
    lifecycle_probe_init(&second);
    lifecycle_probe_init(&third);
    tc_component_set_declared_type_name(&first.component, "FirstProbe");
    tc_component_set_declared_type_name(&second.component, "SecondProbe");
    tc_component_set_declared_type_name(&third.component, "ThirdProbe");
    tc_entity_pool_add_component(pool, entity, &first.component);
    tc_entity_pool_add_component(pool, entity, &second.component);
    tc_entity_pool_add_component(pool, entity, &third.component);

    GUARD_C_CHECK_EQ_UINT(0, tc_entity_pool_component_index(pool, entity, &first.component));
    GUARD_C_REQUIRE(tc_entity_pool_set_component_index(pool, entity, &third.component, 0));
    GUARD_C_CHECK_PTR_EQ(&third.component, tc_entity_pool_component_at(pool, entity, 0));
    GUARD_C_CHECK_PTR_EQ(&first.component, tc_entity_pool_component_at(pool, entity, 1));
    GUARD_C_CHECK_PTR_EQ(&second.component, tc_entity_pool_component_at(pool, entity, 2));
    GUARD_C_CHECK_EQ_INT(0, first.removed_count);
    GUARD_C_CHECK_EQ_INT(0, second.removed_count);
    GUARD_C_CHECK_EQ_INT(0, third.removed_count);
    GUARD_C_CHECK(
        tc_entity_handle_eq(first.component.owner, tc_entity_handle_make(tc_entity_pool_registry_find(pool), entity)));

    tc_entity_pool_remove_component(pool, entity, &first.component);
    GUARD_C_CHECK_PTR_EQ(&third.component, tc_entity_pool_component_at(pool, entity, 0));
    GUARD_C_CHECK_PTR_EQ(&second.component, tc_entity_pool_component_at(pool, entity, 1));

    tc_scene_free(scene);
    return 0;
}

GUARD_C_TEST(test_checked_parent_rejects_cycle) {
    tc_scene_handle scene = tc_scene_new_named("checked-parent");
    GUARD_C_REQUIRE(tc_scene_alive(scene));
    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    GUARD_C_REQUIRE(pool != NULL);
    tc_entity_id root = tc_entity_pool_alloc(pool, "root");
    tc_entity_id child = tc_entity_pool_alloc(pool, "child");
    tc_entity_id grandchild = tc_entity_pool_alloc(pool, "grandchild");
    GUARD_C_REQUIRE(tc_entity_pool_set_parent_checked(pool, child, root));
    GUARD_C_REQUIRE(tc_entity_pool_set_parent_checked(pool, grandchild, child));
    GUARD_C_CHECK_FALSE(tc_entity_pool_set_parent_checked(pool, root, grandchild));
    GUARD_C_CHECK_FALSE(tc_entity_id_valid(tc_entity_pool_parent(pool, root)));
    GUARD_C_CHECK(tc_entity_id_eq(root, tc_entity_pool_parent(pool, child)));
    GUARD_C_CHECK(tc_entity_id_eq(child, tc_entity_pool_parent(pool, grandchild)));
    tc_scene_free(scene);
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_capability_register_and_attach);
    GUARD_C_RUN(test_scene_capability_iteration);
    GUARD_C_RUN(test_scene_capability_priority_iteration);
    GUARD_C_RUN(test_component_removal_lifecycle_runs_once_in_order);
    GUARD_C_RUN(test_duplicate_component_type_does_not_replace_another_slot);
    GUARD_C_RUN(test_component_activity_on_replacement_and_scene_migration);
    GUARD_C_RUN(test_migration_activates_components_after_soa_transfer);
    GUARD_C_RUN(test_activation_keeps_self_removing_component_alive_through_its_callback);
    GUARD_C_RUN(test_attached_lifecycle_capabilities_reindex_scene_scheduler);
    GUARD_C_RUN(test_pending_start_scans_only_after_startability_changes);
    GUARD_C_RUN(test_pending_start_snapshot_handles_registration_during_start);
    GUARD_C_RUN(test_runtime_time_scale_controls_simulation_progress);
    GUARD_C_RUN(test_scene_rejects_invalid_time_without_consuming_the_frame);
    GUARD_C_RUN(test_scene_defers_excess_fixed_steps_and_preserves_fractional_time);
    GUARD_C_RUN(test_lifecycle_priorities_are_per_component_and_per_stage);
    GUARD_C_RUN(test_scene_update_profiles_lifecycle_phase_and_component_instance);
    GUARD_C_RUN(test_component_reorder_preserves_attachment_and_lifecycle);
    GUARD_C_RUN(test_checked_parent_rejects_cycle);
    return GUARD_C_END();
}
