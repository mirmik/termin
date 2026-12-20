// tc_entity_pool.c - Entity pool implementation
#include "core/tc_entity_pool.h"
#include "core/tc_entity_presentation.h"
#include "core/tc_archetype.h"
#include "core/tc_component.h"
#include "core/tc_scene.h"
#include "tc_entity_pool_internal.h"
#include <geom/tc_affine3.h>
#include <geom/tc_quat.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_types.h>
#include <tcbase/tc_uuid.h>

// Reference counting is handled via vtable->retain/release

// Macro for warning on access to dead entity
#define WARN_DEAD_ENTITY(func_name, id)                                                                                \
    tc_log_warn("[tc_entity_pool] %s: entity (idx=%u, gen=%u) is dead", func_name, id.index, id.generation)

static void fill_vec3(double* xyz, double x, double y, double z) {
    if (!xyz)
        return;
    xyz[0] = x;
    xyz[1] = y;
    xyz[2] = z;
}

static void fill_rotation_identity(double* xyzw) {
    if (!xyzw)
        return;
    xyzw[0] = 0.0;
    xyzw[1] = 0.0;
    xyzw[2] = 0.0;
    xyzw[3] = 1.0;
}

static void fill_matrix_identity(double* m16) {
    if (!m16)
        return;
    for (int i = 0; i < 16; ++i) {
        m16[i] = 0.0;
    }
    m16[0] = 1.0;
    m16[5] = 1.0;
    m16[10] = 1.0;
    m16[15] = 1.0;
}

#define INITIAL_CHILDREN_CAPACITY 4
#define INITIAL_COMPONENTS_CAPACITY 4

static void publish_structure_changed(tc_entity_pool* pool,
                                      tc_scene_structure_change_kind kind,
                                      tc_entity_id entity,
                                      tc_entity_id parent,
                                      const char* component_type) {
    if (!pool)
        return;

    tc_scene_handle scene = tc_entity_pool_get_scene(pool);
    if (!tc_scene_handle_valid(scene))
        return;

    tc_scene_structure_changed_event payload = {scene, entity, parent, kind, component_type};
    tc_event event = {TC_EVENT_SCENE_STRUCTURE_CHANGED, pool, &payload, sizeof(payload), 0};
    tc_scene_publish_event(scene, &event);
}

// ============================================================================
// Helper functions
// ============================================================================

// Pack entity_id into uint64 for hash map storage
static uint64_t pack_entity_id(tc_entity_id id) {
    return ((uint64_t)id.generation << 32) | id.index;
}

// Unpack entity_id from uint64
static tc_entity_id unpack_entity_id(uint64_t packed) {
    return (tc_entity_id){.index = (uint32_t)packed, .generation = (uint32_t)(packed >> 32)};
}

static Vec3 vec3_one(void) {
    return (Vec3){1, 1, 1};
}

static Vec3 vec3_zero(void) {
    return (Vec3){0, 0, 0};
}

static void entity_id_array_init(EntityIdArray* arr) {
    arr->items = NULL;
    arr->count = 0;
    arr->capacity = 0;
}

static void entity_id_array_free(EntityIdArray* arr) {
    free(arr->items);
    arr->items = NULL;
    arr->count = 0;
    arr->capacity = 0;
}

static bool entity_id_array_reserve(EntityIdArray* arr, size_t required, tc_calloc_fn allocate) {
    if (required <= arr->capacity)
        return true;
    size_t capacity = arr->capacity ? arr->capacity : INITIAL_CHILDREN_CAPACITY;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2)
            return false;
        capacity *= 2;
    }
    tc_entity_id* items = allocate(capacity, sizeof(*items));
    if (!items)
        return false;
    if (arr->count)
        memcpy(items, arr->items, arr->count * sizeof(*items));
    free(arr->items);
    arr->items = items;
    arr->capacity = capacity;
    return true;
}

static void entity_id_array_remove(EntityIdArray* arr, tc_entity_id id) {
    for (size_t i = 0; i < arr->count; i++) {
        if (tc_entity_id_eq(arr->items[i], id)) {
            if (i + 1 < arr->count) {
                memmove(&arr->items[i], &arr->items[i + 1], (arr->count - i - 1) * sizeof(tc_entity_id));
            }
            arr->count--;
            return;
        }
    }
}

static bool entity_id_array_move(EntityIdArray* arr, tc_entity_id id, size_t index) {
    size_t current = SIZE_MAX;
    for (size_t i = 0; i < arr->count; i++) {
        if (tc_entity_id_eq(arr->items[i], id)) {
            current = i;
            break;
        }
    }
    if (current == SIZE_MAX)
        return false;
    if (index >= arr->count)
        index = arr->count - 1;
    if (current == index)
        return false;
    tc_entity_id value = arr->items[current];
    if (current < index) {
        memmove(&arr->items[current], &arr->items[current + 1], (index - current) * sizeof(tc_entity_id));
    } else {
        memmove(&arr->items[index + 1], &arr->items[index], (current - index) * sizeof(tc_entity_id));
    }
    arr->items[index] = value;
    return true;
}

static void component_array_init(ComponentArray* arr) {
    arr->items = NULL;
    arr->count = 0;
    arr->capacity = 0;
}

static void component_array_free(ComponentArray* arr) {
    free(arr->items);
    arr->items = NULL;
    arr->count = 0;
    arr->capacity = 0;
}

static void component_array_push(ComponentArray* arr, tc_component* c) {
    if (arr->count >= arr->capacity) {
        size_t new_cap = arr->capacity == 0 ? INITIAL_COMPONENTS_CAPACITY : arr->capacity * 2;
        arr->items = realloc(arr->items, new_cap * sizeof(tc_component*));
        arr->capacity = new_cap;
    }
    arr->items[arr->count++] = c;
}

static void component_array_remove(ComponentArray* arr, tc_component* c) {
    for (size_t i = 0; i < arr->count; i++) {
        if (arr->items[i] == c) {
            if (i + 1 < arr->count) {
                memmove(&arr->items[i], &arr->items[i + 1], (arr->count - i - 1) * sizeof(tc_component*));
            }
            arr->count--;
            return;
        }
    }
}

static bool component_array_move(ComponentArray* arr, tc_component* c, size_t index) {
    if (!arr || !c || arr->count == 0)
        return false;
    size_t current = SIZE_MAX;
    for (size_t i = 0; i < arr->count; ++i) {
        if (arr->items[i] == c) {
            current = i;
            break;
        }
    }
    if (current == SIZE_MAX)
        return false;
    if (index >= arr->count)
        index = arr->count - 1;
    if (current == index)
        return true;
    tc_component* value = arr->items[current];
    if (current < index) {
        memmove(&arr->items[current], &arr->items[current + 1], (index - current) * sizeof(tc_component*));
    } else {
        memmove(&arr->items[index + 1], &arr->items[index], (current - index) * sizeof(tc_component*));
    }
    arr->items[index] = value;
    return true;
}

static bool string_array_contains(const StringArray* arr, const char* value) {
    if (!arr || !value)
        return false;
    for (size_t i = 0; i < arr->count; ++i) {
        if (arr->items[i] && strcmp(arr->items[i], value) == 0) {
            return true;
        }
    }
    return false;
}

static bool string_array_push(StringArray* arr, const char* value) {
    if (!arr || !value)
        return false;
    if (arr->count >= arr->capacity) {
        size_t new_cap = arr->capacity == 0 ? 4 : arr->capacity * 2;
        const char** new_items = (const char**)realloc(arr->items, new_cap * sizeof(const char*));
        if (!new_items)
            return false;
        arr->items = new_items;
        arr->capacity = new_cap;
    }
    arr->items[arr->count++] = value;
    return true;
}

static void string_array_pop(StringArray* arr) {
    if (!arr || arr->count == 0)
        return;
    arr->count--;
}

// ============================================================================
// Pool lifecycle
// ============================================================================

// Lay out one column at a time without wrapping either padding or byte count.
static bool plan_column(size_t* bytes, size_t count, size_t width, size_t alignment, size_t* offset) {
    size_t remainder = *bytes % alignment;
    size_t padding = remainder ? alignment - remainder : 0;
    if (padding > SIZE_MAX - *bytes)
        return false;
    *offset = *bytes + padding;
    if (count > (SIZE_MAX - *offset) / width)
        return false;
    *bytes = *offset + count * width;
    return true;
}

// Called on creation and whenever a full pool needs more slots. Only the
// columns move. Strings, child lists, components and archetypes keep their
// existing allocations and ownership.
static bool reserve_slots(tc_entity_pool* pool, size_t capacity) {
    if (capacity <= pool->capacity || capacity > UINT32_MAX) {
        tc_log_error("[tc_entity_pool] invalid slot capacity %zu", capacity);
        return false;
    }

    size_t bytes = 0;
#define PLAN_COLUMN(type, name)                                                                                        \
    size_t name##_offset;                                                                                              \
    if (!plan_column(&bytes, capacity, sizeof(type), _Alignof(type), &name##_offset)) {                                \
        tc_log_error("[tc_entity_pool] slot storage size overflow at %zu entities", capacity);                         \
        return false;                                                                                                  \
    }
    TC_ENTITY_SLOT_COLUMNS(PLAN_COLUMN)
#undef PLAN_COLUMN

    unsigned char* storage = pool->allocate(1, bytes);
    if (!storage) {
        tc_log_error("[tc_entity_pool] failed to allocate %zu bytes for %zu entities", bytes, capacity);
        return false;
    }

    tc_entity_pool next = *pool;
    next.slot_storage = storage;
#define MOVE_COLUMN(type, name)                                                                                        \
    next.name = (type*)(storage + name##_offset);                                                                      \
    if (pool->capacity)                                                                                                \
        memcpy(next.name, pool->name, pool->capacity * sizeof(type));
    TC_ENTITY_SLOT_COLUMNS(MOVE_COLUMN)
#undef MOVE_COLUMN

    for (size_t i = pool->capacity; i < capacity; ++i) {
        next.free_stack[next.free_count++] = (uint32_t)(capacity - 1 - (i - pool->capacity));
        next.parent_ids[i] = TC_ENTITY_ID_INVALID;
        next.soa_archetype_ids[i] = UINT32_MAX;
    }
    next.capacity = capacity;
    void* old_storage = pool->slot_storage;
    *pool = next;
    free(old_storage);
    return true;
}

// The pool is either empty or its entities have already been torn down.
static void free_pool_storage(tc_entity_pool* pool) {
    if (!pool)
        return;

    free(pool->slot_storage);
    entity_id_array_free(&pool->roots);

    // Free hash maps
    tc_str_map_free(pool->by_uuid);
    tc_u32_map_free(pool->by_pick_id);

    // Free SoA archetype storage
    for (size_t i = 0; i < pool->archetype_count; i++) {
        tc_archetype_destroy(pool->archetypes[i], tc_soa_global_registry());
    }
    free(pool->archetypes);
    tc_u64_map_free(pool->archetype_by_mask);

    free(pool);
}

tc_entity_pool* tc_entity_pool_create(size_t initial_capacity) {
    if (initial_capacity == 0)
        initial_capacity = 64;

    tc_entity_pool* pool = calloc(1, sizeof(*pool));
    if (!pool)
        goto allocation_failed;

    pool->allocate = calloc;
    if (!reserve_slots(pool, initial_capacity)) {
        free(pool);
        return NULL;
    }

    pool->by_uuid = tc_str_map_new(initial_capacity);
    if (!pool->by_uuid)
        goto allocation_failed;
    pool->by_pick_id = tc_u32_map_new(initial_capacity);
    if (!pool->by_pick_id)
        goto allocation_failed;
    pool->archetype_by_mask = tc_u64_map_new(16);
    if (!pool->archetype_by_mask)
        goto allocation_failed;

    pool->next_runtime_id = 1;
    pool->next_pick_id = 1;
    pool->registry_handle = TC_ENTITY_POOL_HANDLE_INVALID;
    pool->scene = TC_SCENE_HANDLE_INVALID;
    return pool;

allocation_failed:
    tc_log_error("[tc_entity_pool] failed to allocate storage for %zu entities", initial_capacity);
    free_pool_storage(pool);
    return NULL;
}

void tc_entity_pool_set_scene(tc_entity_pool* pool, tc_scene_handle scene) {
    if (!pool || tc_scene_handle_eq(pool->scene, scene))
        return;
    if (tc_scene_handle_valid(pool->scene) && tc_scene_entity_pool(pool->scene) == pool) {
        tc_log_error("[tc_entity_pool] cannot change the scene owning a pool");
        return;
    }
    pool->scene = scene;
}

tc_scene_handle tc_entity_pool_get_scene(tc_entity_pool* pool) {
    return pool ? pool->scene : TC_SCENE_HANDLE_INVALID;
}

void tc_entity_pool_destroy(tc_entity_pool* pool) {
    if (!pool)
        return;
    if (tc_entity_pool_handle_valid(pool->registry_handle)) {
        tc_log_error("[tc_entity_pool] cannot destroy a pool borrowed from the registry");
        return;
    }
    tc_entity_pool_destroy_owned(pool);
}

void tc_entity_pool_destroy_owned(tc_entity_pool* pool) {
    // Scene shutdown must follow the same lifecycle as ordinary entity
    // removal.  In particular, Python components can own UI callback graphs
    // and need on_removed to break those references before their entity-owned
    // reference is released.
    for (uint32_t index = 0; index < pool->capacity; ++index) {
        tc_entity_id entity = tc_entity_pool_id_at(pool, index);
        if (!tc_entity_id_valid(entity)) {
            continue;
        }

        ComponentArray* components = &pool->components[index];
        for (size_t component_index = 0; component_index < components->count; ++component_index) {
            tc_component* component = components->items[component_index];
            if (component != NULL) {
                tc_component_on_destroy(component);
            }
        }
        tc_entity_pool_free(pool, entity);
    }

    // All live entities have been removed above.  Free their now-empty slot
    // storage and the remaining pool-owned arrays.
    for (size_t i = 0; i < pool->capacity; i++) {
        free(pool->names[i]);
        free(pool->uuids[i]);
        entity_id_array_free(&pool->children[i]);

        // Destroy all components
        ComponentArray* comps = &pool->components[i];
        for (size_t j = 0; j < comps->count; j++) {
            tc_component* c = comps->items[j];
            if (!c)
                continue;
            tc_component_release(c);
        }
        component_array_free(&pool->components[i]);
    }

    free_pool_storage(pool);
}

// ============================================================================
// Allocation
// ============================================================================

static tc_entity_id allocate_entity_slot(tc_entity_pool* pool, const char* name, const char* uuid) {
    if (!pool) {
        tc_log_error("[tc_entity_pool_alloc_with_uuid] pool is null");
        return TC_ENTITY_ID_INVALID;
    }
    char generated[37];
    if (!uuid || !uuid[0]) {
        if (!tc_generate_uuid(generated))
            return TC_ENTITY_ID_INVALID;
        uuid = generated;
    }
    if (tc_entity_id_valid(tc_entity_pool_find_by_uuid(pool, uuid))) {
        tc_log_error("[tc_entity_pool_alloc_with_uuid] duplicate UUID rejected: %s", uuid);
        return TC_ENTITY_ID_INVALID;
    }
    if (pool->free_count == 0) {
        // UINT32_MAX is the invalid index, so it is also the largest count.
        size_t capacity = pool->capacity > UINT32_MAX / 2 ? UINT32_MAX : 2 * pool->capacity;
        if (!reserve_slots(pool, capacity))
            return TC_ENTITY_ID_INVALID;
    }

    // Peek at the slot. Neither its generation nor the ID counters are consumed
    // until the strings, hierarchy storage and both indexes are ready.
    uint32_t idx = pool->free_stack[pool->free_count - 1];
    tc_entity_id result = {idx, pool->generations[idx]};
    uint64_t packed = pack_entity_id(result);
    const char* stage = "name";
    char* new_uuid = NULL;
    char* new_name = tc_copy_string(name ? name : "entity", pool->allocate);
    if (!new_name)
        goto failed;
    stage = "UUID";
    new_uuid = tc_copy_string(uuid, pool->allocate);
    if (!new_uuid)
        goto failed;

    // Any live entity may become a root when its parent is removed. Reserve
    // enough space here so detaching those children never needs to allocate.
    stage = "roots";
    if (!entity_id_array_reserve(&pool->roots, pool->count + 1, pool->allocate))
        goto failed;

    stage = "pick ID index";
    if (!pool->next_pick_id || !tc_u32_map_insert_new(pool->by_pick_id, pool->next_pick_id, packed, pool->allocate))
        goto failed;
    stage = "UUID index";
    if (!tc_str_map_insert_new(pool->by_uuid, new_uuid, packed, pool->allocate)) {
        tc_u32_map_remove(pool->by_pick_id, pool->next_pick_id);
        goto failed;
    }

    // No further allocations or callbacks before publication.
    --pool->free_count;
    pool->visible[idx] = true;
    pool->presentation_hides[idx] = 0;
    pool->presentation_hidden[idx] = false;
    pool->enabled[idx] = true;
    pool->pickable[idx] = true;
    pool->selectable[idx] = true;
    pool->transform_dirty[idx] = true;
    pool->version_for_walking_to_proximal[idx] = 0;
    pool->version_for_walking_to_distal[idx] = 0;
    pool->version_only_my[idx] = 0;
    pool->priorities[idx] = 0;
    pool->layers[idx] = 0;
    pool->entity_flags[idx] = 0;
    pool->pick_ids[idx] = pool->next_pick_id++;

    // SoA: ensure clean state for reused slot
    pool->soa_archetype_ids[idx] = UINT32_MAX;
    pool->soa_archetype_rows[idx] = 0;
    pool->soa_type_masks[idx] = 0;

    pool->local_positions[idx] = vec3_zero();
    pool->local_rotations[idx] = tc_quat_identity();
    pool->local_scales[idx] = vec3_one();
    pool->world_positions[idx] = vec3_zero();
    pool->world_rotations[idx] = tc_quat_identity();
    pool->world_scales[idx] = vec3_one();
    pool->world_transform_kinds[idx] = TC_TRANSFORM_RIGID;
    pool->world_basis_x[idx] = (Vec3){1.0, 0.0, 0.0};
    pool->world_basis_y[idx] = (Vec3){0.0, 1.0, 0.0};
    pool->world_basis_z[idx] = (Vec3){0.0, 0.0, 1.0};

    free(pool->names[idx]);
    free(pool->uuids[idx]);
    pool->names[idx] = new_name;
    pool->uuids[idx] = new_uuid;
    pool->runtime_ids[idx] = pool->next_runtime_id++;
    pool->parent_ids[idx] = TC_ENTITY_ID_INVALID;

    entity_id_array_free(&pool->children[idx]);
    entity_id_array_init(&pool->children[idx]);

    component_array_free(&pool->components[idx]);
    component_array_init(&pool->components[idx]);

    pool->roots.items[pool->roots.count++] = result;
    pool->alive[idx] = true;
    ++pool->count;
    return result;

failed:
    free(new_name);
    free(new_uuid);
    tc_log_error("[tc_entity_pool_alloc_with_uuid] failed to prepare %s for slot %u", stage, idx);
    return TC_ENTITY_ID_INVALID;
}

tc_entity_id tc_entity_pool_alloc_with_uuid(tc_entity_pool* pool, const char* name, const char* uuid) {
    tc_entity_id result = allocate_entity_slot(pool, name, uuid);
    if (tc_entity_id_valid(result))
        publish_structure_changed(pool, TC_SCENE_STRUCTURE_ENTITY_CREATED, result, TC_ENTITY_ID_INVALID, NULL);
    return result;
}

tc_entity_id tc_entity_pool_alloc(tc_entity_pool* pool, const char* name) {
    return tc_entity_pool_alloc_with_uuid(pool, name, NULL);
}

static bool entity_survived_callback(tc_entity_pool* pool, tc_entity_handle owner) {
    return (!tc_entity_pool_handle_valid(owner.pool) || tc_entity_pool_registry_get(owner.pool) == pool) &&
           tc_entity_pool_alive(pool, owner.id);
}

// The caller takes the entity-owned reference out of its array first. A hook
// can then remove another component, the entity itself, or its entire scene.
static void detach_entity_component(tc_scene_handle scene, tc_component* c) {
    c->_removing_from_entity = true;
    if (tc_scene_handle_valid(scene))
        tc_scene_unregister_component(scene, c);
    else
        tc_component_on_removed(c);
    tc_component_on_removed_from_entity(c);
    c->owner = TC_ENTITY_HANDLE_INVALID;
    // A Python wrapper can outlive its entity without keeping an active
    // instance of the scene component type. Attachment links it again.
    if (c->native_language == TC_LANGUAGE_PYTHON)
        tc_component_unlink_from_registry(c);
    c->_removing_from_entity = false;
}

// Cache the inherited result for the hot scene filters. Only transitions
// propagate. A nested hold stops the walk until its own last owner releases it.
static void refresh_presentation(tc_entity_pool* pool, tc_entity_id id) {
    const uint32_t i = id.index;
    const tc_entity_id parent = pool->parent_ids[i];
    const bool hidden = pool->presentation_hides[i] != 0 ||
                        (tc_entity_pool_alive(pool, parent) && pool->presentation_hidden[parent.index]);
    if (pool->presentation_hidden[i] == hidden)
        return;
    pool->presentation_hidden[i] = hidden;
    const EntityIdArray* children = &pool->children[i];
    for (size_t j = 0; j < children->count; ++j) {
        const tc_entity_id child = children->items[j];
        if (tc_entity_pool_alive(pool, child))
            refresh_presentation(pool, child);
    }
}

bool tc_entity_push_presentation_hide(tc_entity_handle root) {
    tc_entity_pool* pool = tc_entity_pool_registry_get(root.pool);
    if (!tc_entity_pool_alive(pool, root.id) || pool->presentation_hides[root.id.index] == UINT32_MAX) {
        tc_log_error("[tc_entity_push_presentation_hide] invalid entity or counter overflow at slot %u", root.id.index);
        return false;
    }
    ++pool->presentation_hides[root.id.index];
    refresh_presentation(pool, root.id);
    return true;
}

bool tc_entity_pop_presentation_hide(tc_entity_handle root) {
    tc_entity_pool* pool = tc_entity_pool_registry_get(root.pool);
    if (!tc_entity_pool_alive(pool, root.id) || !pool->presentation_hides[root.id.index]) {
        tc_log_error("[tc_entity_pop_presentation_hide] invalid entity or unmatched pop at slot %u", root.id.index);
        return false;
    }
    --pool->presentation_hides[root.id.index];
    refresh_presentation(pool, root.id);
    return true;
}

bool tc_entity_requested_visible(tc_entity_handle entity) {
    const tc_entity_pool* pool = tc_entity_pool_registry_get(entity.pool);
    return tc_entity_pool_alive(pool, entity.id) && pool->visible[entity.id.index];
}

bool tc_entity_requested_pickable(tc_entity_handle entity) {
    const tc_entity_pool* pool = tc_entity_pool_registry_get(entity.pool);
    return tc_entity_pool_alive(pool, entity.id) && pool->pickable[entity.id.index];
}

void tc_entity_pool_free(tc_entity_pool* pool, tc_entity_id id) {
    if (!pool || !tc_entity_pool_alive(pool, id))
        return;

    uint32_t idx = id.index;
    tc_scene_handle scene = tc_entity_pool_get_scene(pool);
    const tc_entity_handle owner = tc_entity_handle_make(tc_entity_pool_registry_find(pool), id);
    tc_entity_id old_parent_id = pool->parent_ids[idx];

    // Remove all components properly
    ComponentArray* comps = &pool->components[idx];
    while (comps->count > 0) {
        tc_component* c = comps->items[0];
        component_array_remove(comps, c);
        if (!c) {
            tc_log(TC_LOG_ERROR, "[tc_entity_pool_free] NULL component in entity idx=%u", idx);
            continue;
        }
        detach_entity_component(scene, c);
        tc_component_release(c);
        if (!entity_survived_callback(pool, owner))
            return;
        comps = &pool->components[idx];
    }
    // Free components array itself
    free(comps->items);
    comps->items = NULL;
    comps->capacity = 0;

    // Remove from parent's children
    if (tc_entity_id_valid(old_parent_id) && tc_entity_pool_alive(pool, old_parent_id)) {
        entity_id_array_remove(&pool->children[old_parent_id.index], id);
    } else {
        entity_id_array_remove(&pool->roots, id);
    }

    // Keep local poses and invalidate each subtree in its new coordinate frame.
    for (size_t i = 0; i < pool->children[idx].count; i++) {
        tc_entity_id child = pool->children[idx].items[i];
        if (tc_entity_pool_alive(pool, child)) {
            pool->parent_ids[child.index] = TC_ENTITY_ID_INVALID;
            refresh_presentation(pool, child);
            pool->roots.items[pool->roots.count++] = child;
            tc_entity_pool_mark_dirty(pool, child);
        }
    }
    // Clear children array so reused slot doesn't inherit stale children
    entity_id_array_free(&pool->children[idx]);
    entity_id_array_init(&pool->children[idx]);

    // Remove from hash maps before marking as dead
    if (pool->uuids[idx]) {
        tc_str_map_remove(pool->by_uuid, pool->uuids[idx]);
        free(pool->uuids[idx]);
        pool->uuids[idx] = NULL;
    }
    tc_u32_map_remove(pool->by_pick_id, pool->pick_ids[idx]);

    // Free name string
    free(pool->names[idx]);
    pool->names[idx] = NULL;

    // Remove from SoA archetype if present
    if (pool->soa_type_masks[idx])
        tc_entity_pool_move_soa(pool, id, pool, id, NULL);

    publish_structure_changed(pool, TC_SCENE_STRUCTURE_ENTITY_DESTROYED, id, old_parent_id, NULL);

    pool->alive[idx] = false;
    pool->generations[idx]++;
    pool->free_stack[pool->free_count++] = idx;
    pool->count--;
}

bool tc_entity_pool_alive(const tc_entity_pool* pool, tc_entity_id id) {
    if (!pool || id.index >= pool->capacity)
        return false;
    return pool->alive[id.index] && pool->generations[id.index] == id.generation;
}

size_t tc_entity_pool_count(const tc_entity_pool* pool) {
    return pool ? pool->count : 0;
}

size_t tc_entity_pool_capacity(const tc_entity_pool* pool) {
    return pool ? pool->capacity : 0;
}

tc_entity_id tc_entity_pool_id_at(const tc_entity_pool* pool, uint32_t index) {
    if (!pool || index >= pool->capacity || !pool->alive[index]) {
        return TC_ENTITY_ID_INVALID;
    }
    return (tc_entity_id){index, pool->generations[index]};
}

// ============================================================================
// Data access
// ============================================================================

const char* tc_entity_pool_name(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("name", id);
        return NULL;
    }
    return pool->names[id.index];
}

void tc_entity_pool_set_name(tc_entity_pool* pool, tc_entity_id id, const char* name) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_name", id);
        return;
    }
    char* copy = name ? tc_copy_string(name, pool->allocate) : NULL;
    if (name && !copy) {
        tc_log_error("[tc_entity_pool_set_name] failed to copy name for slot %u", id.index);
        return;
    }
    free(pool->names[id.index]);
    pool->names[id.index] = copy;
}

const char* tc_entity_pool_uuid(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("uuid", id);
        return NULL;
    }
    return pool->uuids[id.index];
}

void tc_entity_pool_set_uuid(tc_entity_pool* pool, tc_entity_id id, const char* uuid) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_uuid", id);
        return;
    }
    if (!uuid || !uuid[0]) {
        tc_log_error("[tc_entity_pool_set_uuid] empty UUID rejected");
        return;
    }

    uint32_t idx = id.index;
    if (strcmp(pool->uuids[idx], uuid) == 0)
        return;
    if (tc_entity_id_valid(tc_entity_pool_find_by_uuid(pool, uuid))) {
        tc_log_error("[tc_entity_pool_set_uuid] duplicate UUID rejected: %s", uuid);
        return;
    }

    char* new_uuid = tc_copy_string(uuid, pool->allocate);
    if (!new_uuid || !tc_str_map_insert_new(pool->by_uuid, new_uuid, pack_entity_id(id), pool->allocate)) {
        free(new_uuid);
        tc_log_error("[tc_entity_pool_set_uuid] failed to register UUID for slot %u", idx);
        return;
    }
    tc_str_map_remove(pool->by_uuid, pool->uuids[idx]);
    free(pool->uuids[idx]);
    pool->uuids[idx] = new_uuid;
}

uint64_t tc_entity_pool_runtime_id(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->runtime_ids[id.index];
}

bool tc_entity_pool_visible(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->visible[id.index] && !pool->presentation_hidden[id.index];
}

void tc_entity_pool_set_visible(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->visible[id.index] = v;
}

bool tc_entity_pool_enabled(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->enabled[id.index];
}

void tc_entity_pool_set_enabled(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->enabled[id.index] = v;
}

bool tc_entity_pool_pickable(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->pickable[id.index] && !pool->presentation_hidden[id.index];
}

void tc_entity_pool_set_pickable(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->pickable[id.index] = v;
}

bool tc_entity_pool_selectable(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->selectable[id.index];
}

void tc_entity_pool_set_selectable(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->selectable[id.index] = v;
}

int tc_entity_pool_priority(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->priorities[id.index];
}

void tc_entity_pool_set_priority(tc_entity_pool* pool, tc_entity_id id, int v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->priorities[id.index] = v;
}

uint64_t tc_entity_pool_layer(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->layers[id.index];
}

void tc_entity_pool_set_layer(tc_entity_pool* pool, tc_entity_id id, uint64_t v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    if (v >= 64) {
        tc_log(TC_LOG_ERROR,
               "[tc_entity_pool_set_layer] rejected layer %llu for entity idx=%u: valid range is 0..63",
               (unsigned long long)v,
               id.index);
        return;
    }
    pool->layers[id.index] = v;
}

uint64_t tc_entity_pool_flags(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->entity_flags[id.index];
}

void tc_entity_pool_set_flags(tc_entity_pool* pool, tc_entity_id id, uint64_t v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->entity_flags[id.index] = v;
}

uint32_t tc_entity_pool_pick_id(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->pick_ids[id.index];
}

tc_entity_id tc_entity_pool_find_by_pick_id(const tc_entity_pool* pool, uint32_t pick_id) {
    if (!pool || pick_id == 0)
        return TC_ENTITY_ID_INVALID;

    uint64_t packed;
    if (tc_u32_map_get(pool->by_pick_id, pick_id, &packed)) {
        tc_entity_id id = unpack_entity_id(packed);
        // Verify entity is still alive with same generation
        if (tc_entity_pool_alive(pool, id)) {
            return id;
        }
    }
    return TC_ENTITY_ID_INVALID;
}

tc_entity_id tc_entity_pool_find_by_uuid(const tc_entity_pool* pool, const char* uuid) {
    if (!pool || !uuid || !uuid[0])
        return TC_ENTITY_ID_INVALID;

    uint64_t packed;
    if (tc_str_map_get(pool->by_uuid, uuid, &packed)) {
        tc_entity_id id = unpack_entity_id(packed);
        // Verify entity is still alive with same generation
        if (tc_entity_pool_alive(pool, id)) {
            return id;
        }
    }
    return TC_ENTITY_ID_INVALID;
}

// ============================================================================
// Transform
// ============================================================================

void tc_entity_pool_get_local_position(const tc_entity_pool* pool, tc_entity_id id, double* xyz) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_local_position", id);
        fill_vec3(xyz, 0.0, 0.0, 0.0);
        return;
    }
    Vec3 p = pool->local_positions[id.index];
    xyz[0] = p.x;
    xyz[1] = p.y;
    xyz[2] = p.z;
}

void tc_entity_pool_set_local_position(tc_entity_pool* pool, tc_entity_id id, const double* xyz) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_local_position", id);
        return;
    }
    pool->local_positions[id.index] = (Vec3){xyz[0], xyz[1], xyz[2]};
    tc_entity_pool_mark_dirty(pool, id);
}

void tc_entity_pool_get_local_rotation(const tc_entity_pool* pool, tc_entity_id id, double* xyzw) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_local_rotation", id);
        fill_rotation_identity(xyzw);
        return;
    }
    Quat r = pool->local_rotations[id.index];
    xyzw[0] = r.x;
    xyzw[1] = r.y;
    xyzw[2] = r.z;
    xyzw[3] = r.w;
}

void tc_entity_pool_set_local_rotation(tc_entity_pool* pool, tc_entity_id id, const double* xyzw) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_local_rotation", id);
        return;
    }
    pool->local_rotations[id.index] = (Quat){xyzw[0], xyzw[1], xyzw[2], xyzw[3]};
    tc_entity_pool_mark_dirty(pool, id);
}

void tc_entity_pool_get_local_scale(const tc_entity_pool* pool, tc_entity_id id, double* xyz) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_local_scale", id);
        fill_vec3(xyz, 1.0, 1.0, 1.0);
        return;
    }
    Vec3 s = pool->local_scales[id.index];
    xyz[0] = s.x;
    xyz[1] = s.y;
    xyz[2] = s.z;
}

void tc_entity_pool_set_local_scale(tc_entity_pool* pool, tc_entity_id id, const double* xyz) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_local_scale", id);
        return;
    }
    pool->local_scales[id.index] = (Vec3){xyz[0], xyz[1], xyz[2]};
    tc_entity_pool_mark_dirty(pool, id);
}

void tc_entity_pool_get_local_pose(
    const tc_entity_pool* pool, tc_entity_id id, double* position, double* rotation, double* scale) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_local_pose", id);
        return;
    }
    uint32_t idx = id.index;
    if (position) {
        Vec3 p = pool->local_positions[idx];
        position[0] = p.x;
        position[1] = p.y;
        position[2] = p.z;
    }
    if (rotation) {
        Quat q = pool->local_rotations[idx];
        rotation[0] = q.x;
        rotation[1] = q.y;
        rotation[2] = q.z;
        rotation[3] = q.w;
    }
    if (scale) {
        Vec3 s = pool->local_scales[idx];
        scale[0] = s.x;
        scale[1] = s.y;
        scale[2] = s.z;
    }
}

void tc_entity_pool_set_local_pose(
    tc_entity_pool* pool, tc_entity_id id, const double* position, const double* rotation, const double* scale) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_local_pose", id);
        return;
    }
    uint32_t idx = id.index;
    if (position) {
        pool->local_positions[idx] = (Vec3){position[0], position[1], position[2]};
    }
    if (rotation) {
        pool->local_rotations[idx] = (Quat){rotation[0], rotation[1], rotation[2], rotation[3]};
    }
    if (scale) {
        pool->local_scales[idx] = (Vec3){scale[0], scale[1], scale[2]};
    }
    tc_entity_pool_mark_dirty(pool, id);
}

// Forward declaration for lazy update
static void update_entity_transform(tc_entity_pool* pool, uint32_t idx);

static uint32_t increment_version(uint32_t v) {
    return (v + 1) % 0x7FFFFFFF;
}

// Spread changes toward leaves (distal) - increments version_for_walking_to_proximal
static void spread_changes_to_distal(tc_entity_pool* pool, uint32_t idx) {
    pool->version_for_walking_to_proximal[idx] = increment_version(pool->version_for_walking_to_proximal[idx]);
    pool->transform_dirty[idx] = true;

    EntityIdArray* ch = &pool->children[idx];
    for (size_t i = 0; i < ch->count; i++) {
        tc_entity_id child = ch->items[i];
        if (tc_entity_pool_alive(pool, child)) {
            spread_changes_to_distal(pool, child.index);
        }
    }
}

// Spread changes toward root (proximal) - increments version_for_walking_to_distal
static void spread_changes_to_proximal(tc_entity_pool* pool, uint32_t idx) {
    pool->version_for_walking_to_distal[idx] = increment_version(pool->version_for_walking_to_distal[idx]);

    tc_entity_id parent_id = pool->parent_ids[idx];
    if (tc_entity_id_valid(parent_id) && tc_entity_pool_alive(pool, parent_id)) {
        spread_changes_to_proximal(pool, parent_id.index);
    }
}

uint32_t tc_entity_pool_world_transform_revision(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("world_transform_revision", id);
        return 0;
    }
    return pool->version_for_walking_to_proximal[id.index];
}

void tc_entity_pool_mark_dirty(tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return;

    uint32_t idx = id.index;

    // Increment own version
    pool->version_only_my[idx] = increment_version(pool->version_only_my[idx]);

    // Spread to ancestors (they know something below changed)
    spread_changes_to_proximal(pool, idx);

    // Spread to descendants (they need to recalculate world transform)
    spread_changes_to_distal(pool, idx);
}

void tc_entity_pool_get_global_position(const tc_entity_pool* pool, tc_entity_id id, double* xyz) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_global_position", id);
        fill_vec3(xyz, 0.0, 0.0, 0.0);
        return;
    }
    // Lazy update if dirty
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    Vec3 p = pool->world_positions[id.index];
    xyz[0] = p.x;
    xyz[1] = p.y;
    xyz[2] = p.z;
}

void tc_entity_pool_get_global_rotation(const tc_entity_pool* pool, tc_entity_id id, double* xyzw) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_global_rotation", id);
        fill_rotation_identity(xyzw);
        return;
    }
    // Lazy update if dirty
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    Quat q = pool->world_rotations[id.index];
    xyzw[0] = q.x;
    xyzw[1] = q.y;
    xyzw[2] = q.z;
    xyzw[3] = q.w;
}

bool tc_entity_pool_try_get_decomposed_global_scale(const tc_entity_pool* pool, tc_entity_id id, double* xyz) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("try_get_decomposed_global_scale", id);
        return false;
    }
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    if (pool->world_transform_kinds[id.index] == TC_TRANSFORM_AFFINE) {
        return false;
    }
    Vec3 s = pool->world_scales[id.index];
    if (xyz) {
        xyz[0] = s.x;
        xyz[1] = s.y;
        xyz[2] = s.z;
    }
    return true;
}

static tc_basis3d world_basis_at(const tc_entity_pool* pool, uint32_t idx) {
    return tc_basis3d_new(pool->world_basis_x[idx], pool->world_basis_y[idx], pool->world_basis_z[idx]);
}

static tc_affine3d world_affine_at(const tc_entity_pool* pool, uint32_t idx) {
    return tc_affine3d_new(world_basis_at(pool, idx), pool->world_positions[idx]);
}

tc_transform_kind tc_entity_pool_get_world_transform_kind(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_world_transform_kind", id);
        return TC_TRANSFORM_RIGID;
    }
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    return (tc_transform_kind)pool->world_transform_kinds[id.index];
}

void tc_entity_pool_get_world_basis(const tc_entity_pool* pool, tc_entity_id id, tc_basis3d* basis) {
    if (!basis)
        return;
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_world_basis", id);
        *basis = tc_basis3d_identity();
        return;
    }
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    *basis = world_basis_at(pool, id.index);
}

void tc_entity_pool_get_world_affine(const tc_entity_pool* pool, tc_entity_id id, tc_affine3d* affine) {
    if (!affine)
        return;
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_world_affine", id);
        *affine = tc_affine3d_identity();
        return;
    }
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    *affine = world_affine_at(pool, id.index);
}

void tc_entity_pool_get_world_matrix(const tc_entity_pool* pool, tc_entity_id id, double* m16) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("get_world_matrix", id);
        fill_matrix_identity(m16);
        return;
    }
    // Lazy update if dirty
    if (pool->transform_dirty[id.index]) {
        update_entity_transform((tc_entity_pool*)pool, id.index);
    }
    tc_affine3d_to_matrix4(world_affine_at(pool, id.index), m16);
}

static bool quat_is_identity_rotation(Quat q) {
    return q.x == 0.0 && q.y == 0.0 && q.z == 0.0 && (q.w == 1.0 || q.w == -1.0);
}

static tc_transform_kind classify_scale(Vec3 scale) {
    if (scale.x == 1.0 && scale.y == 1.0 && scale.z == 1.0) {
        return TC_TRANSFORM_RIGID;
    }
    if (scale.x > 0.0 && scale.x == scale.y && scale.y == scale.z) {
        return TC_TRANSFORM_SIMILARITY;
    }
    return TC_TRANSFORM_AXIS_SCALED;
}

static void store_world_basis(tc_entity_pool* pool, uint32_t idx, tc_basis3d basis) {
    pool->world_basis_x[idx] = basis.x;
    pool->world_basis_y[idx] = basis.y;
    pool->world_basis_z[idx] = basis.z;
}

static void set_root_world_transform(tc_entity_pool* pool, uint32_t idx) {
    Vec3 scale = pool->local_scales[idx];
    pool->world_positions[idx] = pool->local_positions[idx];
    pool->world_rotations[idx] = pool->local_rotations[idx];
    pool->world_scales[idx] = scale;
    pool->world_transform_kinds[idx] = (uint8_t)classify_scale(scale);
    store_world_basis(pool, idx, tc_affine3d_trs(pool->local_positions[idx], pool->local_rotations[idx], scale).basis);
}

// Lazy update of a single entity's world transform
static void update_entity_transform(tc_entity_pool* pool, uint32_t idx) {
    if (!pool->transform_dirty[idx])
        return;

    tc_entity_id parent_id = pool->parent_ids[idx];

    if (!tc_entity_id_valid(parent_id)) {
        set_root_world_transform(pool, idx);
    } else if (!tc_entity_pool_alive(pool, parent_id)) {
        // Parent was deleted (generation mismatch) - treat as root
        tc_log(TC_LOG_WARN,
               "[update_entity_transform] idx=%u has stale parent (idx=%u gen=%u, current gen=%u) - treating as root",
               idx,
               parent_id.index,
               parent_id.generation,
               pool->generations[parent_id.index]);
        pool->parent_ids[idx] = TC_ENTITY_ID_INVALID; // Fix the stale reference
        refresh_presentation(pool, (tc_entity_id){idx, pool->generations[idx]});
        set_root_world_transform(pool, idx);
    } else {
        // Has valid parent - update parent first if dirty, then combine
        uint32_t parent_idx = parent_id.index;
        if (pool->transform_dirty[parent_idx]) {
            update_entity_transform(pool, parent_idx);
        }

        Vec3 lp = pool->local_positions[idx];
        Quat lr = pool->local_rotations[idx];
        Vec3 ls = pool->local_scales[idx];
        tc_affine3d parent = world_affine_at(pool, parent_idx);
        tc_affine3d local = tc_affine3d_trs(lp, lr, ls);
        tc_affine3d world = tc_affine3d_mul(parent, local);
        tc_transform_kind parent_kind = (tc_transform_kind)pool->world_transform_kinds[parent_idx];

        pool->world_positions[idx] = world.translation;
        pool->world_rotations[idx] = tc_quat_mul(pool->world_rotations[parent_idx], lr);
        store_world_basis(pool, idx, world.basis);

        if (parent_kind == TC_TRANSFORM_AFFINE ||
            (parent_kind == TC_TRANSFORM_AXIS_SCALED && !quat_is_identity_rotation(lr))) {
            pool->world_transform_kinds[idx] = TC_TRANSFORM_AFFINE;
            pool->world_scales[idx] = (Vec3){NAN, NAN, NAN};
        } else {
            Vec3 parent_scale = pool->world_scales[parent_idx];
            Vec3 world_scale = {parent_scale.x * ls.x, parent_scale.y * ls.y, parent_scale.z * ls.z};
            pool->world_scales[idx] = world_scale;
            pool->world_transform_kinds[idx] = (uint8_t)classify_scale(world_scale);
        }
    }

    pool->transform_dirty[idx] = false;
}

void tc_entity_pool_update_transforms(tc_entity_pool* pool) {
    if (!pool)
        return;

    // Use lazy update for each dirty entity
    for (uint32_t i = 0; i < pool->capacity; i++) {
        if (!pool->alive[i] || !pool->transform_dirty[i])
            continue;
        update_entity_transform(pool, i);
    }
}

// ============================================================================
// Hierarchy
// ============================================================================

tc_entity_id tc_entity_pool_parent(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("parent", id);
        return TC_ENTITY_ID_INVALID;
    }

    tc_entity_id parent_id = pool->parent_ids[id.index];
    if (!tc_entity_id_valid(parent_id))
        return TC_ENTITY_ID_INVALID;

    // Verify parent is still alive (generation check)
    if (!tc_entity_pool_alive(pool, parent_id)) {
        // Parent was deleted - orphan this entity
        ((tc_entity_pool*)pool)->parent_ids[id.index] = TC_ENTITY_ID_INVALID;
        refresh_presentation((tc_entity_pool*)pool, id);
        return TC_ENTITY_ID_INVALID;
    }

    return parent_id;
}

bool tc_entity_pool_set_parent_checked(tc_entity_pool* pool, tc_entity_id id, tc_entity_id parent) {
    if (!pool)
        return false;
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("set_parent", id);
        return false;
    }

    if (tc_entity_id_valid(parent) && !tc_entity_pool_alive(pool, parent))
        return false;
    for (tc_entity_id ancestor = parent; tc_entity_id_valid(ancestor) && tc_entity_pool_alive(pool, ancestor);
         ancestor = pool->parent_ids[ancestor.index]) {
        if (tc_entity_id_eq(ancestor, id))
            return false;
    }

    uint32_t idx = id.index;
    tc_entity_id old_parent_id = pool->parent_ids[idx];
    tc_entity_id new_parent_id =
        tc_entity_id_valid(parent) && tc_entity_pool_alive(pool, parent) ? parent : TC_ENTITY_ID_INVALID;
    if (tc_entity_id_eq(old_parent_id, new_parent_id))
        return true;

    EntityIdArray* destination =
        tc_entity_id_valid(new_parent_id) ? &pool->children[new_parent_id.index] : &pool->roots;
    if (!entity_id_array_reserve(destination, destination->count + 1, pool->allocate)) {
        tc_log_error("[tc_entity_pool_set_parent] failed to reserve destination for slot %u", idx);
        return false;
    }

    // Remove from old parent's children
    if (tc_entity_id_valid(old_parent_id) && tc_entity_pool_alive(pool, old_parent_id)) {
        entity_id_array_remove(&pool->children[old_parent_id.index], id);
    } else {
        entity_id_array_remove(&pool->roots, id);
    }

    pool->parent_ids[idx] = new_parent_id;
    destination->items[destination->count++] = id;
    refresh_presentation(pool, id);

    tc_entity_pool_mark_dirty(pool, id);

    if (old_parent_id.index != new_parent_id.index || old_parent_id.generation != new_parent_id.generation) {
        publish_structure_changed(pool, TC_SCENE_STRUCTURE_PARENT_CHANGED, id, new_parent_id, NULL);
    }
    return true;
}

void tc_entity_pool_set_parent(tc_entity_pool* pool, tc_entity_id id, tc_entity_id parent) {
    if (!tc_entity_pool_set_parent_checked(pool, id, parent)) {
        tc_log(TC_LOG_ERROR, "[tc_entity_pool_set_parent] rejected invalid parent relationship");
    }
}

size_t tc_entity_pool_children_count(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("children_count", id);
        return 0;
    }
    return pool->children[id.index].count;
}

tc_entity_id tc_entity_pool_child_at(const tc_entity_pool* pool, tc_entity_id id, size_t index) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("child_at", id);
        return TC_ENTITY_ID_INVALID;
    }
    if (index >= pool->children[id.index].count)
        return TC_ENTITY_ID_INVALID;
    return pool->children[id.index].items[index];
}

size_t tc_entity_pool_root_count(const tc_entity_pool* pool) {
    return pool ? pool->roots.count : 0;
}

tc_entity_id tc_entity_pool_root_at(const tc_entity_pool* pool, size_t index) {
    if (!pool || index >= pool->roots.count)
        return TC_ENTITY_ID_INVALID;
    tc_entity_id id = pool->roots.items[index];
    return tc_entity_pool_alive(pool, id) ? id : TC_ENTITY_ID_INVALID;
}

size_t tc_entity_pool_sibling_index(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return SIZE_MAX;
    tc_entity_id parent = pool->parent_ids[id.index];
    const EntityIdArray* siblings =
        tc_entity_id_valid(parent) && tc_entity_pool_alive(pool, parent) ? &pool->children[parent.index] : &pool->roots;
    for (size_t i = 0; i < siblings->count; i++) {
        if (tc_entity_id_eq(siblings->items[i], id))
            return i;
    }
    return SIZE_MAX;
}

bool tc_entity_pool_set_sibling_index(tc_entity_pool* pool, tc_entity_id id, size_t index) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    tc_entity_id parent = pool->parent_ids[id.index];
    EntityIdArray* siblings =
        tc_entity_id_valid(parent) && tc_entity_pool_alive(pool, parent) ? &pool->children[parent.index] : &pool->roots;
    if (!entity_id_array_move(siblings, id, index))
        return false;
    publish_structure_changed(pool, TC_SCENE_STRUCTURE_SIBLING_ORDER_CHANGED, id, parent, NULL);
    return true;
}

// ============================================================================
// Components
// ============================================================================

static tc_component*
tc_entity_pool_find_component_assignable_to(tc_entity_pool* pool, tc_entity_id id, const char* required_type_name) {
    if (!tc_entity_pool_alive(pool, id) || !required_type_name) {
        return NULL;
    }

    ComponentArray* components = &pool->components[id.index];
    for (size_t i = 0; i < components->count; ++i) {
        tc_component* current = components->items[i];
        if (!current)
            continue;

        const char* current_type_name = tc_component_type_name(current);
        if (tc_component_registry_is_a(current_type_name, required_type_name)) {
            return current;
        }
    }

    return NULL;
}

static bool component_slot_available(tc_entity_pool* pool, tc_entity_id id, tc_component* incoming,
                                     const tc_component* replaced) {
    const ComponentArray* components = &pool->components[id.index];
    const char* type = tc_component_source_type(incoming);
    for (size_t i = 0; i < components->count; ++i) {
        tc_component* current = components->items[i];
        if (current != replaced && strcmp(tc_component_source_type(current), type) == 0) {
            tc_log_error("[Entity] '%s' already has component '%s'", tc_entity_pool_name(pool, id), type);
            return false;
        }
    }
    return true;
}

static void tc_entity_pool_add_component_raw(tc_entity_pool* pool, tc_entity_id id, tc_component* c) {
    if (!tc_entity_pool_alive(pool, id) || !c) {
        if (!tc_entity_pool_alive(pool, id))
            WARN_DEAD_ENTITY("add_component", id);
        return;
    }

    // Set owner entity handle
    tc_entity_pool_handle pool_h = tc_entity_pool_registry_find(pool);
    c->owner = tc_entity_handle_make(pool_h, id);
    c->_removing_from_entity = false;

    // Retain component unless factory already did it
    if (!c->factory_retained) {
        tc_component_retain(c);
    }
    // Clear flag - next add will need retain again
    c->factory_retained = false;

    component_array_push(&pool->components[id.index], c);

    const char* type_name = tc_component_type_name(c);
    if (!tc_scene_attach_entity_component(pool->scene, c) ||
        !entity_survived_callback(pool, tc_entity_handle_make(pool_h, id)))
        return;

    publish_structure_changed(
        pool, TC_SCENE_STRUCTURE_COMPONENT_ADDED, id, pool->parent_ids[id.index], type_name);
}

static bool tc_entity_pool_add_component_with_requirements(
    tc_entity_pool* pool, tc_entity_id id, tc_component* c, StringArray* resolving_stack, bool dependency_created) {
    if (!tc_entity_pool_alive(pool, id) || !c) {
        if (!tc_entity_pool_alive(pool, id))
            WARN_DEAD_ENTITY("add_component", id);
        return false;
    }

    if (!component_slot_available(pool, id, c, NULL)) {
        if (dependency_created)
            tc_component_discard_unattached(c);
        return false;
    }
    tc_component_try_link_declared_type(c);
    if (!tc_component_ensure_source_id(c)) {
        if (dependency_created)
            tc_component_discard_unattached(c);
        return false;
    }

    const char* type_name = tc_component_type_name(c);
    if (type_name && string_array_contains(resolving_stack, type_name)) {
        tc_log(TC_LOG_ERROR, "[tc_entity_pool_add_component] component dependency cycle detected for '%s'", type_name);
        if (dependency_created) {
            tc_component_discard_unattached(c);
        }
        return false;
    }

    bool pushed = false;
    if (type_name) {
        if (!string_array_push(resolving_stack, type_name)) {
            tc_log(TC_LOG_ERROR, "[tc_entity_pool_add_component] failed to grow dependency stack for '%s'", type_name);
            if (dependency_created) {
                tc_component_discard_unattached(c);
            }
            return false;
        }
        pushed = true;
    }

    size_t requirement_count = type_name ? tc_component_registry_requirement_count(type_name) : 0;

    for (size_t i = 0; i < requirement_count; ++i) {
        const char* required_type_name = tc_component_registry_requirement_at(type_name, i);
        if (!required_type_name)
            continue;

        if (tc_entity_pool_find_component_assignable_to(pool, id, required_type_name)) {
            continue;
        }

        tc_component* dependency = tc_component_registry_create(required_type_name);
        if (!dependency) {
            tc_log(TC_LOG_ERROR,
                   "[tc_entity_pool_add_component] failed to create required component '%s' for '%s'",
                   required_type_name,
                   type_name ? type_name : "<unknown>");
            if (pushed)
                string_array_pop(resolving_stack);
            if (dependency_created) {
                tc_component_discard_unattached(c);
            }
            return false;
        }

        if (!tc_entity_pool_add_component_with_requirements(pool, id, dependency, resolving_stack, true)) {
            if (pushed)
                string_array_pop(resolving_stack);
            if (dependency_created) {
                tc_component_discard_unattached(c);
            }
            return false;
        }
    }

    if (pushed) {
        string_array_pop(resolving_stack);
    }

    // A dependency's on_added may have populated the slot while resolving requirements.
    if (requirement_count && (!tc_entity_pool_alive(pool, id) || !component_slot_available(pool, id, c, NULL))) {
        if (dependency_created)
            tc_component_discard_unattached(c);
        return false;
    }
    tc_entity_pool_add_component_raw(pool, id, c);
    return true;
}

bool tc_entity_pool_add_component_checked(tc_entity_pool* pool, tc_entity_id id, tc_component* c) {
    if (!pool || !tc_entity_pool_alive(pool, id) || !c) {
        if (pool && !tc_entity_pool_alive(pool, id))
            WARN_DEAD_ENTITY("add_component", id);
        return false;
    }

    if (tc_entity_id_valid(c->owner.id)) {
        tc_log_error("[tc_entity_pool_add_component] component '%s' already has an owner", tc_component_type_name(c));
        return false;
    }

    StringArray resolving_stack = {0};
    bool added = tc_entity_pool_add_component_with_requirements(pool, id, c, &resolving_stack, false);
    free(resolving_stack.items);

    if (!added) {
        tc_log(TC_LOG_WARN, "[tc_entity_pool_add_component] add component '%s' aborted", tc_component_type_name(c));
    }
    return added;
}

void tc_entity_pool_add_component(tc_entity_pool* pool, tc_entity_id id, tc_component* c) {
    (void)tc_entity_pool_add_component_checked(pool, id, c);
}

void tc_entity_pool_remove_component(tc_entity_pool* pool, tc_entity_id id, tc_component* c) {
    if (!tc_entity_pool_alive(pool, id) || !c || c->_removing_from_entity)
        return;
    const tc_entity_handle owner = tc_entity_handle_make(tc_entity_pool_registry_find(pool), id);
    if (!tc_entity_handle_eq(c->owner, owner))
        return;

    const char* component_type = tc_component_type_name(c);
    component_array_remove(&pool->components[id.index], c);
    detach_entity_component(pool->scene, c);
    if (entity_survived_callback(pool, owner))
        publish_structure_changed(
            pool, TC_SCENE_STRUCTURE_COMPONENT_REMOVED, id, pool->parent_ids[id.index], component_type);

    // Release component - may delete if ref_count reaches 0
    // Works for both Python (Py_DECREF) and C++ (--ref_count, delete if 0)
    tc_component_release(c);
}

bool tc_entity_pool_replace_component_at_checked(
    tc_entity_pool* pool, tc_entity_id id, size_t index, tc_component* expected, tc_component* replacement) {
    if (!pool || !tc_entity_pool_alive(pool, id) || !expected || !replacement) {
        return false;
    }

    ComponentArray* components = &pool->components[id.index];
    const tc_entity_handle owner = tc_entity_handle_make(tc_entity_pool_registry_find(pool), id);
    if (index >= components->count || components->items[index] != expected || expected->_removing_from_entity ||
        !tc_entity_handle_eq(expected->owner, owner) || tc_entity_id_valid(replacement->owner.id)) {
        return false;
    }

    if (!component_slot_available(pool, id, replacement, expected))
        return false;
    tc_component_try_link_declared_type(replacement);
    if (!tc_component_ensure_source_id(replacement))
        return false;

    const char* expected_type = tc_component_type_name(expected);
    const char* replacement_type = tc_component_type_name(replacement);
    const tc_scene_handle scene = tc_entity_pool_get_scene(pool);

    component_array_remove(components, expected);
    detach_entity_component(scene, expected);
    if (!entity_survived_callback(pool, owner) || tc_entity_id_valid(replacement->owner.id) ||
        !component_slot_available(pool, id, replacement, NULL)) {
        tc_component_release(expected);
        return false;
    }

    replacement->owner = owner;
    if (!replacement->factory_retained) {
        tc_component_retain(replacement);
    }
    replacement->factory_retained = false;
    components = &pool->components[id.index];
    if (index > components->count)
        index = components->count;
    component_array_push(components, replacement);
    const size_t following = components->count - index - 1;
    if (following) {
        memmove(&components->items[index + 1], &components->items[index], following * sizeof(tc_component*));
        components->items[index] = replacement;
    }

    const bool attached = tc_scene_attach_entity_component(scene, replacement);
    if (entity_survived_callback(pool, owner)) {
        publish_structure_changed(
            pool, TC_SCENE_STRUCTURE_COMPONENT_REMOVED, id, pool->parent_ids[id.index], expected_type);
        if (attached && entity_survived_callback(pool, owner))
            publish_structure_changed(
                pool, TC_SCENE_STRUCTURE_COMPONENT_ADDED, id, pool->parent_ids[id.index], replacement_type);
    }

    tc_component_release(expected);
    return true;
}

size_t tc_entity_pool_component_count(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("component_count", id);
        return 0;
    }
    return pool->components[id.index].count;
}

tc_component* tc_entity_pool_component_at(const tc_entity_pool* pool, tc_entity_id id, size_t index) {
    if (!tc_entity_pool_alive(pool, id)) {
        WARN_DEAD_ENTITY("component_at", id);
        return NULL;
    }
    if (index >= pool->components[id.index].count)
        return NULL;
    return pool->components[id.index].items[index];
}

size_t tc_entity_pool_component_index(const tc_entity_pool* pool, tc_entity_id id, const tc_component* c) {
    if (!pool || !tc_entity_pool_alive(pool, id) || !c)
        return SIZE_MAX;
    const ComponentArray* components = &pool->components[id.index];
    for (size_t index = 0; index < components->count; ++index) {
        if (components->items[index] == c)
            return index;
    }
    return SIZE_MAX;
}

bool tc_entity_pool_set_component_index(tc_entity_pool* pool, tc_entity_id id, tc_component* c, size_t index) {
    if (!pool)
        return false;
    const tc_entity_handle owner = tc_entity_handle_make(tc_entity_pool_registry_find(pool), id);
    if (!tc_entity_pool_alive(pool, id) || !c || !tc_entity_handle_eq(c->owner, owner)) {
        return false;
    }
    ComponentArray* components = &pool->components[id.index];
    const size_t previous = tc_entity_pool_component_index(pool, id, c);
    if (previous == SIZE_MAX)
        return false;
    if (index >= components->count)
        index = components->count - 1;
    if (previous == index)
        return true;
    if (!component_array_move(components, c, index))
        return false;
    publish_structure_changed(
        pool, TC_SCENE_STRUCTURE_COMPONENT_ORDER_CHANGED, id, pool->parent_ids[id.index], tc_component_type_name(c));
    return true;
}

// ============================================================================
// Migration between pools
// ============================================================================

static bool migration_uuids_available(const tc_entity_pool* src, tc_entity_id id, const tc_entity_pool* dst,
                                      size_t* count) {
    const char* uuid = src->uuids[id.index];
    if (tc_entity_id_valid(tc_entity_pool_find_by_uuid(dst, uuid))) {
        tc_log_error("[tc_entity_pool_migrate] destination already contains UUID: %s", uuid);
        return false;
    }
    ++*count;
    const EntityIdArray* children = &src->children[id.index];
    for (size_t i = 0; i < children->count; ++i) {
        tc_entity_id child = children->items[i];
        if (tc_entity_pool_alive(src, child) && !migration_uuids_available(src, child, dst, count))
            return false;
    }
    return true;
}

typedef struct {
    tc_entity_id source, destination;
    tc_archetype* target;
} MigrationNode;

typedef struct {
    MigrationNode* nodes;
    size_t prepared, published;
    size_t* rows_by_source_archetype;
    tc_migration_members members;
} MigrationPlan;

static bool prepare_subtree(tc_entity_pool* src, tc_entity_id id, tc_entity_pool* dst, MigrationPlan* plan) {
    const uint32_t i = id.index;
    tc_entity_id reserved = allocate_entity_slot(dst, src->names[i], src->uuids[i]);
    if (!tc_entity_id_valid(reserved))
        return false;
    // Keep the slot and its index entries reserved. Public lookups verify
    // liveness, so callbacks cannot see uninitialized descendants.
    dst->alive[reserved.index] = false;
    --dst->count;
    --dst->roots.count;
    MigrationNode* node = &plan->nodes[plan->prepared++];
    node->source = id;
    node->destination = reserved;

    const EntityIdArray* children = &src->children[i];
    if (!entity_id_array_reserve(&dst->children[reserved.index], children->count, dst->allocate))
        return false;
    const ComponentArray* components = &src->components[i];
    if (components->count) {
        ComponentArray* staged = &dst->components[reserved.index];
        staged->items = dst->allocate(components->count, sizeof(*staged->items));
        if (!staged->items)
            return false;
        staged->capacity = components->count;
        if (tc_scene_handle_valid(dst->scene)) {
            for (size_t j = 0; j < components->count; ++j) {
                if (!tc_scene_prepare_migration(dst->scene, components->items[j], &plan->members, dst->allocate))
                    return false;
            }
        }
    }
    if (src->soa_type_masks[i]) {
        node->target = tc_entity_pool_ensure_archetype(dst, src->soa_type_masks[i]);
        size_t rows = ++plan->rows_by_source_archetype[src->soa_archetype_ids[i]];
        if (!node->target || !tc_archetype_reserve_rows(node->target, node->target->count + rows,
                                                       tc_soa_global_registry(), dst->allocate))
            return false;
    }
    for (size_t j = 0; j < children->count; ++j) {
        tc_entity_id child = children->items[j];
        if (tc_entity_pool_alive(src, child) && !prepare_subtree(src, child, dst, plan))
            return false;
    }
    return true;
}

static void discard_reserved_slots(tc_entity_pool* dst, MigrationPlan* plan) {
    while (plan->prepared > plan->published) {
        uint32_t i = plan->nodes[--plan->prepared].destination.index;
        tc_str_map_remove(dst->by_uuid, dst->uuids[i]);
        tc_u32_map_remove(dst->by_pick_id, dst->pick_ids[i]);
        free(dst->uuids[i]);
        free(dst->names[i]);
        dst->uuids[i] = dst->names[i] = NULL;
        entity_id_array_free(&dst->children[i]);
        component_array_free(&dst->components[i]);
        dst->free_stack[dst->free_count++] = i;
    }
}

static tc_entity_id migrate_subtree(tc_entity_pool* src_pool, tc_entity_id src_id, tc_entity_pool* dst_pool,
                                    MigrationPlan* plan) {
    uint32_t src_idx = src_id.index;
    MigrationNode* node = &plan->nodes[plan->published];
    if (plan->published == plan->prepared || !tc_entity_id_eq(node->source, src_id) ||
        src_pool->soa_type_masks[src_idx] != (node->target ? node->target->type_mask : 0) ||
        !entity_id_array_reserve(&dst_pool->roots, dst_pool->count + 1, dst_pool->allocate)) {
        tc_log_error("[tc_entity_pool_migrate] branch changed while publishing migration");
        return TC_ENTITY_ID_INVALID;
    }
    tc_archetype* target = node->target;
    tc_entity_id dst_id = node->destination;
    uint32_t dst_idx = dst_id.index;
    ++plan->published;
    dst_pool->alive[dst_idx] = true;
    ++dst_pool->count;
    dst_pool->roots.items[dst_pool->roots.count++] = dst_id;

    // Copy flags
    dst_pool->visible[dst_idx] = src_pool->visible[src_idx];
    dst_pool->enabled[dst_idx] = src_pool->enabled[src_idx];
    dst_pool->pickable[dst_idx] = src_pool->pickable[src_idx];
    dst_pool->selectable[dst_idx] = src_pool->selectable[src_idx];
    dst_pool->priorities[dst_idx] = src_pool->priorities[src_idx];
    dst_pool->layers[dst_idx] = src_pool->layers[src_idx];
    dst_pool->entity_flags[dst_idx] = src_pool->entity_flags[src_idx];

    // Copy transform
    dst_pool->local_positions[dst_idx] = src_pool->local_positions[src_idx];
    dst_pool->local_rotations[dst_idx] = src_pool->local_rotations[src_idx];
    dst_pool->local_scales[dst_idx] = src_pool->local_scales[src_idx];
    dst_pool->transform_dirty[dst_idx] = true;

    // Publish only after the new handle owns its row, before any attachment hooks run.
    const tc_entity_handle src_owner = tc_entity_handle_make(tc_entity_pool_registry_find(src_pool), src_id);
    const tc_entity_handle dst_owner = tc_entity_handle_make(tc_entity_pool_registry_find(dst_pool), dst_id);
    if (target)
        tc_entity_pool_move_soa(src_pool, src_id, dst_pool, dst_id, target);
    publish_structure_changed(dst_pool, TC_SCENE_STRUCTURE_ENTITY_CREATED, dst_id, TC_ENTITY_ID_INVALID, NULL);
    if (!entity_survived_callback(dst_pool, dst_owner))
        return TC_ENTITY_ID_INVALID;
    if (!entity_survived_callback(src_pool, src_owner))
        return dst_id;

    // Move components (transfer ownership, don't copy).
    tc_scene_handle src_scene = tc_entity_pool_get_scene(src_pool);
    tc_scene_handle dst_scene = tc_entity_pool_get_scene(dst_pool);

    while (src_pool->components[src_idx].count > 0) {
        ComponentArray* src_comps = &src_pool->components[src_idx];
        tc_component* c = src_comps->items[0];
        component_array_remove(src_comps, c);
        c->_removing_from_entity = true;
        if (tc_scene_handle_valid(src_scene))
            tc_scene_unregister_component(src_scene, c);
        c->_removing_from_entity = false;
        if (!entity_survived_callback(dst_pool, dst_owner)) {
            if (entity_survived_callback(src_pool, src_owner)) {
                component_array_push(&src_pool->components[src_idx], c);
                tc_scene_register_component(src_scene, c);
            } else {
                tc_component_on_removed_from_entity(c);
                c->owner = TC_ENTITY_HANDLE_INVALID;
                tc_component_release(c);
            }
            return TC_ENTITY_ID_INVALID;
        }

        c->owner = dst_owner;
        component_array_push(&dst_pool->components[dst_idx], c);
        if (tc_scene_handle_valid(dst_scene))
            tc_scene_register_component(dst_scene, c);
        if (!entity_survived_callback(dst_pool, dst_owner))
            return TC_ENTITY_ID_INVALID;
        if (!entity_survived_callback(src_pool, src_owner))
            return dst_id;
    }

    // Recursively migrate children
    while (src_pool->children[src_idx].count > 0) {
        EntityIdArray* src_children = &src_pool->children[src_idx];
        tc_entity_id child_src_id = src_children->items[0];
        if (tc_entity_pool_alive(src_pool, child_src_id)) {
            tc_entity_id child_dst_id = migrate_subtree(src_pool, child_src_id, dst_pool, plan);
            if (!entity_survived_callback(dst_pool, dst_owner))
                return TC_ENTITY_ID_INVALID;
            if (!entity_survived_callback(src_pool, src_owner))
                return dst_id;
            if (!tc_entity_id_valid(child_dst_id) || !tc_entity_pool_set_parent_checked(dst_pool, child_dst_id, dst_id)) {
                tc_log_error("[tc_entity_pool_migrate] failed to migrate child hierarchy");
                return TC_ENTITY_ID_INVALID;
            }
            if (!entity_survived_callback(dst_pool, dst_owner))
                return TC_ENTITY_ID_INVALID;
            if (!entity_survived_callback(src_pool, src_owner))
                return dst_id;
        } else {
            entity_id_array_remove(src_children, child_src_id);
        }
    }

    // A hook may have attached fresh values to the departing source after its row moved.
    if (src_pool->soa_type_masks[src_idx])
        tc_entity_pool_move_soa(src_pool, src_id, src_pool, src_id, NULL);

    // Remove source entity from source hash maps
    tc_entity_id src_parent = src_pool->parent_ids[src_idx];
    if (tc_entity_id_valid(src_parent) && tc_entity_pool_alive(src_pool, src_parent)) {
        entity_id_array_remove(&src_pool->children[src_parent.index], src_id);
    } else {
        entity_id_array_remove(&src_pool->roots, src_id);
    }
    if (src_pool->uuids[src_idx]) {
        tc_str_map_remove(src_pool->by_uuid, src_pool->uuids[src_idx]);
    }
    tc_u32_map_remove(src_pool->by_pick_id, src_pool->pick_ids[src_idx]);

    // Free source entity (bumps generation, invalidates old handles)
    // Note: components were already moved, so no release will happen
    src_pool->alive[src_idx] = false;
    src_pool->generations[src_idx]++;
    src_pool->free_stack[src_pool->free_count++] = src_idx;
    src_pool->count--;

    return dst_id;
}

tc_entity_id tc_entity_pool_migrate(tc_entity_pool* src_pool, tc_entity_id src_id, tc_entity_pool* dst_pool) {
    if (!dst_pool || src_pool == dst_pool || !tc_entity_pool_alive(src_pool, src_id))
        return TC_ENTITY_ID_INVALID;
    size_t count = 0;
    if (!migration_uuids_available(src_pool, src_id, dst_pool, &count))
        return TC_ENTITY_ID_INVALID;
    if (count > UINT32_MAX - dst_pool->count) {
        tc_log_error("[tc_entity_pool_migrate] destination slot limit exceeded");
        return TC_ENTITY_ID_INVALID;
    }
    const size_t required = dst_pool->count + count;
    if (count > dst_pool->free_count) {
        size_t capacity = dst_pool->capacity > UINT32_MAX / 2 ? UINT32_MAX : 2 * dst_pool->capacity;
        if (!reserve_slots(dst_pool, capacity < required ? required : capacity))
            return TC_ENTITY_ID_INVALID;
    }

    const uint64_t runtime_id = dst_pool->next_runtime_id;
    const uint32_t pick_id = dst_pool->next_pick_id;
    const tc_entity_pool_handle handle = tc_entity_pool_registry_find(dst_pool);
    MigrationPlan plan = {0};
    plan.nodes = dst_pool->allocate(count, sizeof(*plan.nodes));
    if (src_pool->archetype_count)
        plan.rows_by_source_archetype = dst_pool->allocate(src_pool->archetype_count, sizeof(size_t));
    tc_entity_id result = TC_ENTITY_ID_INVALID;
    if (!plan.nodes || (src_pool->archetype_count && !plan.rows_by_source_archetype) ||
        !entity_id_array_reserve(&dst_pool->roots, required, dst_pool->allocate) ||
        !prepare_subtree(src_pool, src_id, dst_pool, &plan)) {
        tc_log_error("[tc_entity_pool_migrate] failed to prepare branch at slot %u", src_id.index);
        dst_pool->next_runtime_id = runtime_id;
        dst_pool->next_pick_id = pick_id;
    } else {
        result = migrate_subtree(src_pool, src_id, dst_pool, &plan);
    }
    if (!tc_entity_pool_handle_valid(handle) || tc_entity_pool_registry_get(handle) == dst_pool)
        discard_reserved_slots(dst_pool, &plan);
    free(plan.rows_by_source_archetype);
    free(plan.nodes);
    return result;
}

// ============================================================================
// Iteration
// ============================================================================

void tc_entity_pool_foreach(tc_entity_pool* pool, tc_entity_iter_fn callback, void* user_data) {
    if (!pool || !callback)
        return;

    for (size_t i = 0; i < pool->capacity; i++) {
        if (pool->alive[i]) {
            tc_entity_id id = {(uint32_t)i, pool->generations[i]};
            if (!callback(pool, id, user_data)) {
                break;
            }
        }
    }
}
