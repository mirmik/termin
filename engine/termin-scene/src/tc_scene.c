// tc_scene.c - Scene implementation using pool with generational indices
#include "core/tc_scene.h"
#include "core/tc_entity_pool_registry.h"
#include "core/tc_scene_extension.h"
#include "core/tc_scene_pool.h"
#include "tc_entity_pool_internal.h"
#include "tc_scene_update.h"
#include "tc_slot_generation.h"
#include "termin_scene/internal/tc_scene_ownership.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tc_profiler.h>
#include <tcbase/tc_event.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_resource_map.h>
#include <tcbase/tc_string.h>

// ============================================================================
// Dynamic array for components
// ============================================================================

#define INITIAL_CAPACITY 64

typedef struct {
    tc_component** items;
    size_t count;
    size_t capacity;
} ComponentList;

static void list_init(ComponentList* list) {
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static void list_free(ComponentList* list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static void list_push(ComponentList* list, tc_component* c) {
    if (list->count >= list->capacity) {
        size_t new_cap = list->capacity == 0 ? INITIAL_CAPACITY : list->capacity * 2;
        list->items = realloc(list->items, new_cap * sizeof(tc_component*));
        list->capacity = new_cap;
    }
    list->items[list->count++] = c;
}

static void list_insert_lifecycle_priority(ComponentList* list, tc_component* c, tc_component_lifecycle_stage stage) {
    if (list->count >= list->capacity) {
        size_t new_cap = list->capacity == 0 ? INITIAL_CAPACITY : list->capacity * 2;
        list->items = realloc(list->items, new_cap * sizeof(tc_component*));
        list->capacity = new_cap;
    }

    const int priority = c->lifecycle_priorities[stage];
    size_t index = 0;
    while (index < list->count) {
        const tc_component* existing = list->items[index];
        const int existing_priority = existing->lifecycle_priorities[stage];
        if (existing_priority < priority)
            break;
        if (existing_priority == priority && existing->lifecycle_registration_order > c->lifecycle_registration_order) {
            break;
        }
        index++;
    }
    memmove(&list->items[index + 1], &list->items[index], (list->count - index) * sizeof(tc_component*));
    list->items[index] = c;
    list->count++;
}

static void list_remove(ComponentList* list, tc_component* c) {
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i] == c) {
            memmove(&list->items[i], &list->items[i + 1], (list->count - i - 1) * sizeof(tc_component*));
            list->count--;
            return;
        }
    }
}

static bool list_contains(ComponentList* list, tc_component* c) {
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i] == c)
            return true;
    }
    return false;
}

static void
list_set_lifecycle_membership(ComponentList* list, tc_component* c, bool present, tc_component_lifecycle_stage stage) {
    bool contains = list_contains(list, c);
    if (present && !contains) {
        list_insert_lifecycle_priority(list, c, stage);
    } else if (!present && contains) {
        list_remove(list, c);
    }
}

// ============================================================================
// Scene Pool - Global singleton
// ============================================================================

#define MAX_SCENES 256

typedef struct tc_scene_slot {
    uint32_t generation;
    bool occupied;
    void* owner; // Lifetime authority. NULL for a standalone scene.
    bool delegated; // The owner has handed exclusive access to an executor.

    tc_entity_pool_handle pool_handle;
    tc_scene_mode mode;
    bool destroying;
    bool editor_start_pending;
    unsigned activity_dispatch_depth;
    ComponentList members;
    ComponentList pending_starts;
    uint64_t pending_start_revision;
    uint64_t pending_start_processed_revision[2];
    uint64_t pending_start_scan_count;
    uint64_t pending_start_visit_count;
    ComponentList update_list;
    ComponentList fixed_update_list;
    ComponentList late_update_list;
    double fixed_timestep;
    double time_scale;
    double accumulated_time;
    bool render_requested;
    uint64_t render_revision;
    size_t update_requests;
    tc_scene_work_callback work_callback;
    void* work_userdata;
    tc_resource_map* type_heads;
    tc_value metadata; // Extensible metadata storage (dict per scene)
    const char* name;
    const char* source_path;
    const char* uuid;
    tc_component* capability_heads[TC_COMPONENT_MAX_CAPABILITIES];
    size_t capability_counts[TC_COMPONENT_MAX_CAPABILITIES];
    uint64_t next_lifecycle_registration_order;
    tc_event_bus* event_bus;

    void* ext_instances[TC_SCENE_EXT_TYPE_COUNT];
} tc_scene_slot;

typedef struct {
    // Callbacks can create scenes while another scene is dispatching.
    // Reserve the bounded slot table once. Only used slots own resources.
    tc_scene_slot slots[MAX_SCENES];
    uint32_t free_stack[MAX_SCENES];
    size_t free_count;
    size_t slot_count;
    size_t live_count;
    size_t destroy_depth;
    bool shutting_down;
} ScenePool;

static ScenePool* g_pool = NULL;
static uint64_t g_next_scene_generation[MAX_SCENES];

#define SCENE_SLOT(idx) (&g_pool->slots[(idx)])
#define CAPABILITY_HEAD(idx, slot) SCENE_SLOT(idx)->capability_heads[(slot)]
#define CAPABILITY_COUNT(idx, slot) SCENE_SLOT(idx)->capability_counts[(slot)]
#define EXT_INSTANCE(idx, slot) SCENE_SLOT(idx)->ext_instances[(slot)]

static void scene_capability_attach(uint32_t idx, tc_component* c, uint32_t slot);
static void scene_capability_detach(uint32_t idx, tc_component* c, uint32_t slot);
static void scene_capability_sync_legacy_bridges(tc_component* c);

static void scene_slot_reset(tc_scene_slot* slot, uint32_t generation) {
    memset(slot, 0, sizeof(*slot));
    slot->generation = generation;
    slot->pool_handle = TC_ENTITY_POOL_HANDLE_INVALID;
    slot->mode = TC_SCENE_MODE_INACTIVE;
    slot->fixed_timestep = 1.0 / 60.0;
    slot->time_scale = 1.0;
}

static tc_entity_pool* scene_slot_entity_pool(const tc_scene_slot* slot) {
    return tc_entity_pool_registry_get(slot->pool_handle);
}

// ============================================================================
// Pool Lifecycle
// ============================================================================

void tc_scene_pool_init(void) {
    if (g_pool) {
        tc_log_warn("[tc_scene_pool] already initialized");
        return;
    }

    g_pool = (ScenePool*)calloc(1, sizeof(ScenePool));
    if (!g_pool) {
        tc_log_error("[tc_scene_pool] allocation failed");
        return;
    }
}

bool tc_scene_pool_try_shutdown(void) {
    // A standalone pool can invoke tc_shutdown after the scene pool has
    // already been released. Stop the outer bootstrap sequence re-entering.
    if (tc_entity_pool_registry_destroying_pool()) {
        tc_log_error("[tc_scene_pool] refused shutdown during entity pool destruction");
        return false;
    }
    if (!g_pool)
        return true;
    if (g_pool->shutting_down || g_pool->destroy_depth != 0) {
        tc_log_error("[tc_scene_pool] refused recursive shutdown during scene destruction");
        return false;
    }
    for (size_t i = 0; i < g_pool->slot_count; ++i) {
        if (g_pool->slots[i].owner) {
            tc_log_error("[tc_scene_pool] scene %zu is still owned", i);
            return false;
        }
    }

    // Destruction callbacks must not refill slots already visited by this pass.
    g_pool->shutting_down = true;
    for (size_t i = 0; i < g_pool->slot_count; i++) {
        if (g_pool->slots[i].occupied) {
            tc_scene_handle h = {(uint32_t)i, g_pool->slots[i].generation};
            tc_scene_free(h);
        }
    }

    free(g_pool);
    g_pool = NULL;
    return true;
}

void tc_scene_pool_shutdown(void) {
    tc_scene_pool_try_shutdown();
}

// ============================================================================
// Handle validation
// ============================================================================

static inline bool handle_alive(tc_scene_handle h) {
    // Slots are fixed and zero-initialized. An exclusive borrower of a live
    // slot must not read the high-water mark while other slots are allocated.
    if (!g_pool || h.index >= MAX_SCENES)
        return false;
    return g_pool->slots[h.index].occupied && g_pool->slots[h.index].generation == h.generation;
}

bool tc_scene_pool_alive(tc_scene_handle h) {
    return handle_alive(h);
}

bool tc_scene_can_attach(tc_scene_handle h) {
    return handle_alive(h) && !SCENE_SLOT(h.index)->delegated && !SCENE_SLOT(h.index)->destroying;
}

bool tc_scene_alive(tc_scene_handle h) {
    return handle_alive(h);
}

// ============================================================================
// Scene Creation / Destruction
// ============================================================================

tc_scene_handle tc_scene_pool_alloc(const char* name) {
    if (tc_entity_pool_registry_shutting_down()) {
        tc_log_error("[tc_scene_pool] cannot create a scene during entity pool shutdown");
        return TC_SCENE_HANDLE_INVALID;
    }
    // Auto-init if needed
    if (!g_pool) {
        tc_scene_pool_init();
        if (!g_pool) {
            tc_log_error("[tc_scene_pool] initialization failed");
            return TC_SCENE_HANDLE_INVALID;
        }
    }

    if (g_pool->shutting_down) {
        tc_log_error("[tc_scene_pool] cannot create a scene during shutdown");
        return TC_SCENE_HANDLE_INVALID;
    }

    uint32_t idx;
    if (g_pool->free_count > 0) {
        idx = g_pool->free_stack[--g_pool->free_count];
    } else {
        // A previous registry lifetime may have retired some of these slots.
        while (g_pool->slot_count < MAX_SCENES &&
               !tc_slot_generation_available(g_next_scene_generation[g_pool->slot_count]))
            ++g_pool->slot_count;
        if (g_pool->slot_count >= MAX_SCENES) {
            tc_log_error("[tc_scene_pool] no free slots (capacity %d)", MAX_SCENES);
            return TC_SCENE_HANDLE_INVALID;
        }
        idx = (uint32_t)g_pool->slot_count++;
    }
    uint32_t gen = (uint32_t)g_next_scene_generation[idx];
    tc_scene_slot* slot = &g_pool->slots[idx];
    scene_slot_reset(slot, gen);

    slot->pool_handle = tc_entity_pool_registry_create(512);
    tc_entity_pool* entity_pool = scene_slot_entity_pool(slot);
    if (!tc_entity_pool_handle_valid(slot->pool_handle) || !entity_pool) {
        tc_log_error("[tc_scene_pool] failed to create entity pool for scene slot %u", idx);
        if (tc_entity_pool_handle_valid(slot->pool_handle)) {
            tc_entity_pool_registry_destroy(slot->pool_handle);
        }
        scene_slot_reset(slot, gen);
        g_pool->free_stack[g_pool->free_count++] = idx;
        return TC_SCENE_HANDLE_INVALID;
    }

    slot->type_heads = tc_resource_map_new(NULL);
    slot->event_bus = tc_event_bus_create();
    if (!slot->type_heads || !slot->event_bus) {
        tc_log_error("[tc_scene_pool] failed to allocate resources for scene slot %u", idx);
        tc_resource_map_free(slot->type_heads);
        tc_event_bus_destroy(slot->event_bus);
        tc_entity_pool_registry_destroy(slot->pool_handle);
        scene_slot_reset(slot, gen);
        g_pool->free_stack[g_pool->free_count++] = idx;
        return TC_SCENE_HANDLE_INVALID;
    }

    list_init(&slot->pending_starts);
    list_init(&slot->members);
    list_init(&slot->update_list);
    list_init(&slot->fixed_update_list);
    list_init(&slot->late_update_list);
    slot->metadata = tc_value_dict_new();
    slot->name = name ? tc_intern_string(name) : tc_intern_string("(unnamed)");

    tc_scene_handle h = {idx, gen};
    tc_entity_pool_set_scene(entity_pool, h);
    slot->occupied = true;
    g_pool->live_count++;
    return h;
}

// Ownership changes happen on the side that serializes pool operations.
// Only the job accesses the scene contents while the slot is delegated.
static bool transfer_allowed(tc_scene_handle h, void* previous) {
    // The manager may be installing a binding. Don't invoke log callbacks here.
    return handle_alive(h) && !g_pool->shutting_down && !SCENE_SLOT(h.index)->destroying &&
           SCENE_SLOT(h.index)->owner == previous;
}

bool tc_scene_delegate(tc_scene_handle h, void* job) {
    if (!job || !transfer_allowed(h, NULL)) {
        tc_log_error("[tc_scene] cannot delegate scene (%u,%u): stale or conflicting owner", h.index, h.generation);
        return false;
    }
    tc_scene_slot* slot = SCENE_SLOT(h.index);
    if (slot->mode != TC_SCENE_MODE_INACTIVE || slot->work_callback) {
        tc_log_error("[tc_scene] expected a detached inactive scene for delegation");
        return false;
    }
    slot->owner = job;
    slot->delegated = true;
    return true;
}

bool tc_scene_register_owner(tc_scene_handle h, void* previous, void* manager, tc_scene_work_callback notify) {
    if (!manager || !notify || !transfer_allowed(h, previous))
        return false;
    tc_scene_slot* slot = SCENE_SLOT(h.index);
    if (previous && !slot->delegated)
        return false;
    slot->owner = manager;
    slot->delegated = false;
    slot->work_callback = notify;
    slot->work_userdata = manager;
    return true;
}

bool tc_scene_release_owner(tc_scene_handle h, void* owner) {
    if (!owner || !transfer_allowed(h, owner)) {
        tc_log_error("[tc_scene] cannot release scene (%u,%u): stale or conflicting owner", h.index, h.generation);
        return false;
    }
    tc_scene_slot* slot = SCENE_SLOT(h.index);
    slot->owner = NULL;
    slot->delegated = false;
    slot->work_callback = NULL;
    slot->work_userdata = NULL;
    return true;
}

tc_scene_handle tc_scene_new(void) {
    return tc_scene_pool_alloc(NULL);
}

tc_scene_handle tc_scene_new_named(const char* name) {
    return tc_scene_pool_alloc(name);
}

void tc_scene_pool_free(tc_scene_handle h) {
    tc_scene_free(h);
}

static void scene_destroy(tc_scene_handle h) {
    uint32_t idx = h.index;
    g_pool->destroy_depth++;
    g_pool->slots[idx].destroying = true;
    tc_scene_set_mode(h, TC_SCENE_MODE_INACTIVE);
    tc_scene_slot* slot = &g_pool->slots[idx];

    // Components must be removed while the scene schedulers, type indices,
    // event bus, and extensions are still alive.  tc_entity_pool_destroy_owned()
    // invokes component destruction and removal callbacks before releasing
    // the entity-owned references.
    if (tc_entity_pool_registry_alive(slot->pool_handle)) {
        tc_entity_pool_registry_destroy_owned(slot->pool_handle);
    } else {
        tc_log_error("[tc_scene_free] scene (%u,%u) owns invalid entity pool handle (%u,%u)",
                     h.index,
                     h.generation,
                     slot->pool_handle.index,
                     slot->pool_handle.generation);
    }
    slot->pool_handle = TC_ENTITY_POOL_HANDLE_INVALID;

    // Components registered directly through the C API have no owning entity.
    while (slot->members.count > 0) {
        tc_component* member = slot->members.items[slot->members.count - 1];
        if (member)
            tc_scene_unregister_component(h, member);
        else
            --slot->members.count;
    }

    // Scene-owned extensions may now release resources that referenced
    // entities or components.
    tc_scene_ext_detach_all(h);

    // Free metadata.
    tc_value_free(&slot->metadata);

    // Stop delivering scene events after all component removal notifications.
    tc_event_bus_destroy(slot->event_bus);

    // Free component lists and type heads after components have unregistered.
    list_free(&slot->pending_starts);
    list_free(&slot->members);
    list_free(&slot->update_list);
    list_free(&slot->fixed_update_list);
    list_free(&slot->late_update_list);
    tc_resource_map_free(slot->type_heads);

    scene_slot_reset(slot, 0);
    if (tc_slot_advance_generation(&g_next_scene_generation[idx]))
        g_pool->free_stack[g_pool->free_count++] = idx;
    else
        tc_log_error("[tc_scene_pool] retired slot %u after generation exhaustion", idx);
    g_pool->live_count--;
    g_pool->destroy_depth--;
}

void tc_scene_free(tc_scene_handle h) {
    if (!handle_alive(h) || SCENE_SLOT(h.index)->destroying)
        return;
    if (SCENE_SLOT(h.index)->owner) {
        tc_log_error("[tc_scene_free] cannot destroy a borrowed scene (%u,%u)", h.index, h.generation);
        return;
    }
    scene_destroy(h);
}

tc_event_bus* tc_scene_event_bus(tc_scene_handle h) {
    if (!handle_alive(h))
        return NULL;
    return g_pool->slots[h.index].event_bus;
}

void tc_scene_publish_event(tc_scene_handle h, const tc_event* event) {
    if (!handle_alive(h) || !event)
        return;
    tc_event_bus_publish(g_pool->slots[h.index].event_bus, event);
}

void* tc_scene_ext_slot_get(tc_scene_handle h, tc_scene_ext_type_id type_id) {
    if (!handle_alive(h))
        return NULL;
    if (type_id >= TC_SCENE_EXT_TYPE_COUNT)
        return NULL;
    return EXT_INSTANCE(h.index, (size_t)type_id);
}

bool tc_scene_ext_slot_set(tc_scene_handle h, tc_scene_ext_type_id type_id, void* instance) {
    if (!handle_alive(h))
        return false;
    if (type_id >= TC_SCENE_EXT_TYPE_COUNT)
        return false;
    EXT_INSTANCE(h.index, (size_t)type_id) = instance;
    return true;
}

void tc_scene_ext_slot_clear(tc_scene_handle h, tc_scene_ext_type_id type_id) {
    if (!handle_alive(h))
        return;
    if (type_id >= TC_SCENE_EXT_TYPE_COUNT)
        return;
    EXT_INSTANCE(h.index, (size_t)type_id) = NULL;
}

// ============================================================================
// Pool Queries
// ============================================================================

size_t tc_scene_pool_count(void) {
    return g_pool ? g_pool->live_count : 0;
}

const char* tc_scene_pool_get_name(tc_scene_handle h) {
    if (!handle_alive(h))
        return NULL;
    return g_pool->slots[h.index].name;
}

void tc_scene_pool_set_name(tc_scene_handle h, const char* name) {
    if (!handle_alive(h))
        return;
    g_pool->slots[h.index].name = name ? tc_intern_string(name) : tc_intern_string("(unnamed)");
}

const char* tc_scene_get_name(tc_scene_handle h) {
    return tc_scene_pool_get_name(h);
}

void tc_scene_set_name(tc_scene_handle h, const char* name) {
    tc_scene_pool_set_name(h, name);
}

const char* tc_scene_get_source_path(tc_scene_handle h) {
    if (!handle_alive(h))
        return NULL;
    return g_pool->slots[h.index].source_path;
}

void tc_scene_set_source_path(tc_scene_handle h, const char* path) {
    if (!handle_alive(h))
        return;
    g_pool->slots[h.index].source_path = (path && path[0]) ? tc_intern_string(path) : NULL;
}

// ============================================================================
// UUID
// ============================================================================

const char* tc_scene_get_uuid(tc_scene_handle h) {
    if (!handle_alive(h))
        return NULL;
    return g_pool->slots[h.index].uuid;
}

void tc_scene_set_uuid(tc_scene_handle h, const char* uuid) {
    if (!handle_alive(h))
        return;
    g_pool->slots[h.index].uuid = uuid ? tc_intern_string(uuid) : NULL;
}

// ============================================================================
// Pool Iteration
// ============================================================================

tc_scene_info* tc_scene_pool_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    *count = 0;

    if (!g_pool || g_pool->live_count == 0)
        return NULL;

    tc_scene_info* infos = (tc_scene_info*)calloc(g_pool->live_count, sizeof(tc_scene_info));
    if (!infos) {
        tc_log_error("[tc_scene_pool] failed to allocate diagnostic snapshot");
        return NULL;
    }

    size_t idx = 0;
    for (size_t i = 0; i < g_pool->slot_count && idx < g_pool->live_count; i++) {
        if (g_pool->slots[i].occupied) {
            tc_scene_handle h = {(uint32_t)i, g_pool->slots[i].generation};
            infos[idx].handle = h;
            if (!tc_scene_can_attach(h)) {
                ++idx;
                continue;
            }
            infos[idx].details_available = true;
            tc_entity_pool* entity_pool = scene_slot_entity_pool(&g_pool->slots[i]);
            infos[idx].name = g_pool->slots[i].name;
            infos[idx].entity_count = tc_entity_pool_count(entity_pool);
            infos[idx].pending_count = g_pool->slots[i].pending_starts.count;
            infos[idx].update_count = g_pool->slots[i].update_list.count;
            infos[idx].fixed_update_count = g_pool->slots[i].fixed_update_list.count;
            idx++;
        }
    }

    *count = idx;
    return infos;
}

// ============================================================================
// Entity Pool Access
// ============================================================================

tc_entity_pool* tc_scene_entity_pool(tc_scene_handle h) {
    if (!handle_alive(h))
        return NULL;
    return scene_slot_entity_pool(&g_pool->slots[h.index]);
}

tc_entity_pool_handle tc_scene_entity_pool_handle(tc_scene_handle h) {
    if (!handle_alive(h))
        return TC_ENTITY_POOL_HANDLE_INVALID;
    return g_pool->slots[h.index].pool_handle;
}

// ============================================================================
// Component Registration
// ============================================================================

static bool reserve_migration_list(ComponentList* list, size_t extra, tc_calloc_fn allocate) {
    if (extra > UINT32_MAX - list->count)
        return false;
    if (list->count + extra <= list->capacity)
        return true;
    size_t capacity = list->capacity ? list->capacity * 2 : INITIAL_CAPACITY;
    if (capacity < list->count + extra)
        capacity = list->count + extra;
    tc_component** items = allocate(capacity, sizeof(*items));
    if (!items)
        return false;
    if (list->count)
        memcpy(items, list->items, list->count * sizeof(*items));
    free(list->items);
    list->items = items;
    list->capacity = capacity;
    return true;
}

bool tc_scene_prepare_migration(tc_scene_handle scene, tc_component* c,
                                tc_migration_members* extra, tc_calloc_fn allocate) {
    if (!handle_alive(scene))
        return false;
    tc_scene_slot* slot = SCENE_SLOT(scene.index);
    const char* type = tc_component_type_name(c);
    // Reserve the key itself. A NULL head represents an empty type list.
    if (type && !tc_resource_map_get(slot->type_heads, type) &&
        !tc_resource_map_replace(slot->type_heads, type, NULL))
        return false;
    return reserve_migration_list(&slot->members, ++extra->members, allocate) &&
           (c->_started || reserve_migration_list(&slot->pending_starts, ++extra->pending, allocate)) &&
           (!c->has_update || reserve_migration_list(&slot->update_list, ++extra->update, allocate)) &&
           (!c->has_fixed_update || reserve_migration_list(&slot->fixed_update_list, ++extra->fixed, allocate)) &&
           (!c->has_late_update || reserve_migration_list(&slot->late_update_list, ++extra->late, allocate));
}

static bool register_component_indices(tc_scene_handle h, tc_component* c) {
    if (!handle_alive(h) || !c)
        return false;

    if (handle_alive(c->lifecycle_scene)) {
        if (tc_scene_handle_eq(c->lifecycle_scene, h))
            return false;
        tc_log(TC_LOG_ERROR,
               "[tc_scene_register_component] component is already registered with scene (%u,%u); requested (%u,%u)",
               c->lifecycle_scene.index,
               c->lifecycle_scene.generation,
               h.index,
               h.generation);
        return false;
    }

    uint32_t idx = h.index;
    c->lifecycle_scene = h;
    c->_scene_active = false;
    c->lifecycle_member_index = UINT32_MAX;
    const uint64_t registration = ++g_pool->slots[idx].next_lifecycle_registration_order;
    c->lifecycle_registration_order = registration;
    scene_capability_sync_legacy_bridges(c);

    // Add to pending_start if not started
    if (!c->_started && !list_contains(&g_pool->slots[idx].pending_starts, c)) {
        list_push(&g_pool->slots[idx].pending_starts, c);
        tc_scene_mark_component_startability_changed(h);
    }

    // Add to update lists based on flags
    if (c->has_update && !list_contains(&g_pool->slots[idx].update_list, c)) {
        list_insert_lifecycle_priority(&g_pool->slots[idx].update_list, c, TC_COMPONENT_LIFECYCLE_UPDATE);
    }
    if (c->has_fixed_update && !list_contains(&g_pool->slots[idx].fixed_update_list, c)) {
        list_insert_lifecycle_priority(&g_pool->slots[idx].fixed_update_list, c, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE);
    }
    if (c->has_late_update && !list_contains(&g_pool->slots[idx].late_update_list, c)) {
        list_insert_lifecycle_priority(&g_pool->slots[idx].late_update_list, c, TC_COMPONENT_LIFECYCLE_LATE_UPDATE);
    }
    for (uint32_t slot = 0; slot < TC_COMPONENT_MAX_CAPABILITIES; slot++) {
        scene_capability_attach(idx, c, slot);
    }

    // Add to type list (intrusive doubly-linked list)
    const char* type_name = tc_component_type_name(c);
    if (type_name && c->type_prev == NULL && c->type_next == NULL) {
        tc_component* head = (tc_component*)tc_resource_map_get(g_pool->slots[idx].type_heads, type_name);
        if (head && head != c) {
            c->type_next = head;
            head->type_prev = c;
        }
        if (!tc_resource_map_replace(g_pool->slots[idx].type_heads, type_name, c))
            tc_log_error("[tc_scene] failed to index component type %s", type_name);
    }
    tc_scene_notify_work_changed(h);
    tc_scene_ext_on_component_registered(h, c);
    return handle_alive(h) && tc_scene_handle_eq(c->lifecycle_scene, h) &&
           c->lifecycle_registration_order == registration;
}

static void set_component_active(tc_component* c, bool active) {
    if (c->_scene_active == active)
        return;
    c->_scene_active = active;
    if (active)
        tc_component_on_scene_active(c);
    else
        tc_component_on_scene_inactive(c);
}

// Entity-owned components can drop their last reference from inside a hook.
// Directly registered C components retain their caller's lifetime contract.
static bool retain_entity_owned_component(tc_component* c) {
    if (!tc_entity_id_valid(c->owner.id))
        return false;
    tc_component_retain(c);
    return true;
}

static void finish_component_attachment(tc_scene_handle h, tc_component* c) {
    if (!handle_alive(h) || !tc_scene_handle_eq(c->lifecycle_scene, h))
        return;
    ComponentList* members = &g_pool->slots[h.index].members;
    if (members->count >= UINT32_MAX) {
        tc_log_error("[tc_scene] too many component memberships");
        return;
    }
    c->lifecycle_member_index = (uint32_t)members->count;
    list_push(members, c);
    set_component_active(c, tc_scene_is_active(h));
}

void tc_scene_register_component(tc_scene_handle h, tc_component* c) {
    if (!c)
        return;
    const bool retained = retain_entity_owned_component(c);
    if (register_component_indices(h, c))
        finish_component_attachment(h, c);
    if (retained)
        tc_component_release(c);
}

bool tc_scene_attach_entity_component(tc_scene_handle h, tc_component* c) {
    // An attachment hook can remove itself or activate the scene. The
    // component joins the activity traversal only after the structural hooks.
    tc_component_retain(c);
    const tc_entity_handle owner = c->owner;
    const bool registered = register_component_indices(h, c);
    if (tc_scene_handle_valid(h) && !registered) {
        tc_component_release(c);
        return false;
    }
    const uint64_t registration = c->lifecycle_registration_order;
    tc_component_on_added_to_entity(c);
    if (tc_entity_handle_eq(c->owner, owner) && c->lifecycle_registration_order == registration) {
        tc_component_on_added(c);
        if (registered && tc_entity_handle_eq(c->owner, owner) && c->lifecycle_registration_order == registration)
            finish_component_attachment(h, c);
    }
    const bool attached = tc_entity_handle_eq(c->owner, owner) && c->lifecycle_registration_order == registration;
    tc_component_release(c);
    return attached;
}

void tc_scene_unregister_component(tc_scene_handle h, tc_component* c) {
    if (!handle_alive(h) || !c)
        return;

    if (!tc_scene_handle_eq(c->lifecycle_scene, h)) {
        tc_log(TC_LOG_ERROR,
               "[tc_scene_unregister_component] component belongs to scene (%u,%u); requested (%u,%u)",
               c->lifecycle_scene.index,
               c->lifecycle_scene.generation,
               h.index,
               h.generation);
        return;
    }
    if (c->lifecycle_registration_order == 0)
        return;
    const bool retained = retain_entity_owned_component(c);
    c->lifecycle_registration_order = 0;

    uint32_t idx = h.index;
    tc_scene_slot* slot = &g_pool->slots[idx];
    uint32_t member_index = c->lifecycle_member_index;
    if (member_index != UINT32_MAX) {
        c->lifecycle_member_index = UINT32_MAX;
        if (slot->activity_dispatch_depth) {
            // A callback can remove a member still ahead of the traversal.
            slot->members.items[member_index] = NULL;
        } else {
            tc_component* last = slot->members.items[--slot->members.count];
            if (member_index < slot->members.count) {
                slot->members.items[member_index] = last;
                last->lifecycle_member_index = member_index;
            }
        }
    }
    set_component_active(c, false);
    tc_scene_ext_on_component_unregistering(h, c);
    c->lifecycle_scene = TC_SCENE_HANDLE_INVALID;
    if (!handle_alive(h)) {
        // A departure hook closed the scene; its remaining members have
        // already unlinked themselves and its scheduler storage is gone.
        tc_component_on_removed(c);
        if (retained)
            tc_component_release(c);
        return;
    }

    list_remove(&g_pool->slots[idx].pending_starts, c);
    list_remove(&g_pool->slots[idx].update_list, c);
    list_remove(&g_pool->slots[idx].fixed_update_list, c);
    list_remove(&g_pool->slots[idx].late_update_list, c);

    for (uint32_t slot = 0; slot < TC_COMPONENT_MAX_CAPABILITIES; slot++) {
        scene_capability_detach(idx, c, slot);
    }

    // Remove from type list
    const char* type_name = tc_component_type_name(c);
    if (type_name) {
        tc_component* head = (tc_component*)tc_resource_map_get(g_pool->slots[idx].type_heads, type_name);
        if (head == c) {
            if (c->type_next) {
                c->type_next->type_prev = NULL;
                tc_resource_map_replace(g_pool->slots[idx].type_heads, type_name, c->type_next);
            } else {
                tc_resource_map_remove(g_pool->slots[idx].type_heads, type_name);
            }
        } else {
            if (c->type_prev)
                c->type_prev->type_next = c->type_next;
            if (c->type_next)
                c->type_next->type_prev = c->type_prev;
        }
        c->type_prev = NULL;
        c->type_next = NULL;
    }

    tc_component_on_removed(c);
    tc_scene_notify_work_changed(h);
    if (retained)
        tc_component_release(c);
}

void tc_component_set_lifecycle_capabilities(tc_component* c,
                                             bool has_update,
                                             bool has_fixed_update,
                                             bool has_late_update) {
    if (!c)
        return;

    c->has_update = has_update;
    c->has_fixed_update = has_fixed_update;
    c->has_late_update = has_late_update;

    tc_scene_handle scene = c->lifecycle_scene;
    if (!handle_alive(scene))
        return;

    uint32_t idx = scene.index;
    list_set_lifecycle_membership(&g_pool->slots[idx].update_list, c, has_update, TC_COMPONENT_LIFECYCLE_UPDATE);
    list_set_lifecycle_membership(
        &g_pool->slots[idx].fixed_update_list, c, has_fixed_update, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE);
    list_set_lifecycle_membership(
        &g_pool->slots[idx].late_update_list, c, has_late_update, TC_COMPONENT_LIFECYCLE_LATE_UPDATE);
    tc_scene_notify_work_changed(scene);
}

int tc_component_get_lifecycle_priority(const tc_component* c, tc_component_lifecycle_stage stage) {
    if (!c || stage < 0 || stage >= TC_COMPONENT_LIFECYCLE_STAGE_COUNT)
        return 0;
    return c->lifecycle_priorities[stage];
}

bool tc_component_set_lifecycle_priority(tc_component* c, tc_component_lifecycle_stage stage, int priority) {
    if (!c || stage < 0 || stage >= TC_COMPONENT_LIFECYCLE_STAGE_COUNT)
        return false;
    if (c->lifecycle_priorities[stage] == priority)
        return true;

    c->lifecycle_priorities[stage] = priority;
    if (!handle_alive(c->lifecycle_scene))
        return true;

    ComponentList* list = NULL;
    bool present = false;
    tc_scene_slot* scene = &g_pool->slots[c->lifecycle_scene.index];
    switch (stage) {
    case TC_COMPONENT_LIFECYCLE_UPDATE:
        list = &scene->update_list;
        present = c->has_update;
        break;
    case TC_COMPONENT_LIFECYCLE_FIXED_UPDATE:
        list = &scene->fixed_update_list;
        present = c->has_fixed_update;
        break;
    case TC_COMPONENT_LIFECYCLE_LATE_UPDATE:
        list = &scene->late_update_list;
        present = c->has_late_update;
        break;
    default:
        return false;
    }
    if (present && list_contains(list, c)) {
        list_remove(list, c);
        list_insert_lifecycle_priority(list, c, stage);
    }
    return true;
}

// ============================================================================
// Update Loop
// ============================================================================

// A printf string precision counts bytes. If the first excluded byte is a
// continuation, omit the entire code point that crosses the boundary.
static int profile_utf8_prefix(const char* text, int limit) {
    int n = 0;
    while (n < limit && text[n])
        ++n;
    while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80)
        --n;
    return n;
}

static void component_profile_name(const tc_component* component, char out_name[TC_PROFILER_MAX_NAME_LEN]) {
    const char* type_name = tc_component_type_name(component);
    const char* entity_name = tc_entity_handle_valid(component->owner) ? tc_entity_name(component->owner) : "detached";
    if (!entity_name)
        entity_name = "detached";

    const int type_len = profile_utf8_prefix(type_name, 24);
    const char* id = component->source_id;
    char address[TC_PROFILER_MAX_NAME_LEN];
    int id_len;
    int entity_limit = 20;
    if (id && id[0]) {
        id_len = profile_utf8_prefix(id, 8);
    } else {
        // Keep directly registered components distinct even without a source id.
        id_len = snprintf(address, sizeof(address), "%p", (const void*)component);
        id = address;
        entity_limit = 16;
    }

    // Reserve delimiters, the complete identifier and the terminating NUL.
    const int remaining = TC_PROFILER_MAX_NAME_LEN - (int)sizeof(" @  []") - type_len - id_len;
    if (entity_limit > remaining)
        entity_limit = remaining;
    const int entity_len = profile_utf8_prefix(entity_name, entity_limit);
    snprintf(out_name, TC_PROFILER_MAX_NAME_LEN, "%.*s @ %.*s [%.*s]", type_len, type_name, entity_len, entity_name,
             id_len, id);
}

static void profile_component_begin(const tc_component* component) {
    char name[TC_PROFILER_MAX_NAME_LEN];
    component_profile_name(component, name);
    tc_profiler_begin_section(name);
}

static bool process_pending_start(tc_scene_handle h, bool editor_mode, bool profile, tc_scene_update_error* error) {
    const uint32_t idx = h.index;
    tc_scene_slot* slot = &g_pool->slots[idx];
    ComponentList* pending = &slot->pending_starts;
    const size_t mode_index = editor_mode ? 1 : 0;
    const uint64_t revision = slot->pending_start_revision;
    if (slot->pending_start_processed_revision[mode_index] == revision)
        return true;

    size_t count = pending->count;
    if (count == 0) {
        slot->pending_start_processed_revision[mode_index] = revision;
        return true;
    }

    tc_component** copy = malloc(count * sizeof(tc_component*));
    if (!copy) {
        tc_log_error("[tc_scene] failed to allocate pending-start snapshot for scene slot %u", idx);
        return false;
    }
    memcpy(copy, pending->items, count * sizeof(tc_component*));
    slot->pending_start_processed_revision[mode_index] = revision;
    slot->pending_start_scan_count++;

    bool ok = true;
    for (size_t i = 0; i < count; i++) {
        tc_component* c = copy[i];
        slot->pending_start_visit_count++;
        if (!list_contains(pending, c))
            continue;
        if (!c->enabled)
            continue;
        if (editor_mode && !c->active_in_editor)
            continue;

        const bool retained = retain_entity_owned_component(c);
        if (profile)
            profile_component_begin(c);
        ok = tc_scene_try_start(c, error);
        if (profile)
            tc_profiler_end_section();
        if (ok && handle_alive(h))
            list_remove(pending, c);
        if (retained)
            tc_component_release(c);
        if (!ok || !handle_alive(h))
            break;
    }

    free(copy);
    if (!ok)
        tc_scene_mark_component_startability_changed(h);
    return ok;
}

static inline bool component_entity_enabled(tc_component* c) {
    if (!tc_entity_handle_valid(c->owner))
        return true;
    tc_entity_pool* pool = tc_entity_pool_registry_get(c->owner.pool);
    if (!pool)
        return true;
    return tc_entity_pool_enabled(pool, c->owner.id);
}

static inline bool component_passes_filter(tc_component* c, int filter_flags) {
    if (!c)
        return false;
    if ((filter_flags & TC_SCENE_FILTER_ENABLED) && !c->enabled)
        return false;
    if ((filter_flags & TC_SCENE_FILTER_ACTIVE_IN_EDITOR) && !c->active_in_editor)
        return false;
    if ((filter_flags & TC_SCENE_FILTER_ENTITY_ENABLED) && !component_entity_enabled(c))
        return false;
    if ((filter_flags & TC_SCENE_FILTER_VISIBLE) && tc_entity_handle_valid(c->owner) && !tc_entity_visible(c->owner))
        return false;
    return true;
}

static void scene_capability_attach(uint32_t idx, tc_component* c, uint32_t slot) {
    if (!c)
        return;
    if ((c->capability_mask & (UINT64_C(1) << slot)) == 0)
        return;
    if (CAPABILITY_HEAD(idx, slot) == c || c->capability_prev[slot] || c->capability_next[slot])
        return;

    tc_component* head = CAPABILITY_HEAD(idx, slot);
    int priority = c->capability_priorities[slot];

    if (!head || priority > head->capability_priorities[slot]) {
        c->capability_prev[slot] = NULL;
        c->capability_next[slot] = head;
        if (head) {
            head->capability_prev[slot] = c;
        }
        CAPABILITY_HEAD(idx, slot) = c;
        CAPABILITY_COUNT(idx, slot)++;
        return;
    }

    tc_component* prev = head;
    while (prev->capability_next[slot] && prev->capability_next[slot]->capability_priorities[slot] >= priority) {
        prev = prev->capability_next[slot];
    }

    tc_component* next = prev->capability_next[slot];
    c->capability_prev[slot] = prev;
    c->capability_next[slot] = next;
    prev->capability_next[slot] = c;
    if (next) {
        next->capability_prev[slot] = c;
    }
    CAPABILITY_COUNT(idx, slot)++;
}

static void scene_capability_detach(uint32_t idx, tc_component* c, uint32_t slot) {
    if (!c)
        return;

    tc_component* prev = c->capability_prev[slot];
    tc_component* next = c->capability_next[slot];
    bool was_head = CAPABILITY_HEAD(idx, slot) == c;

    if (!was_head && !prev && !next) {
        return;
    }

    if (prev) {
        prev->capability_next[slot] = next;
    } else if (was_head) {
        CAPABILITY_HEAD(idx, slot) = next;
    }

    if (next) {
        next->capability_prev[slot] = prev;
    }

    c->capability_prev[slot] = NULL;
    c->capability_next[slot] = NULL;

    if (CAPABILITY_COUNT(idx, slot) > 0) {
        CAPABILITY_COUNT(idx, slot)--;
    }
}

static void scene_capability_sync_legacy_bridges(tc_component* c) {
    if (!c)
        return;
}

// A slot has a stable address, but the callback can close its scene and
// create a different one there. Never dispatch the old frame to its successor.
static bool dispatch_updates(tc_scene_handle h,
                             const ComponentList* list,
                             tc_component_lifecycle_stage stage,
                             float dt,
                             bool editor_mode,
                             bool profile,
                             tc_scene_update_error* error) {
    for (size_t i = 0; i < list->count; ++i) {
        tc_component* c = list->items[i];
        if (!c->enabled || (editor_mode && !c->active_in_editor) || !component_entity_enabled(c))
            continue;

        const bool retained = retain_entity_owned_component(c);
        if (profile)
            profile_component_begin(c);
        const bool ok = tc_scene_try_update(c, dt, stage, error);
        if (profile)
            tc_profiler_end_section();
        if (retained)
            tc_component_release(c);
        if (!ok || !handle_alive(h))
            return false;
    }
    return true;
}

// Components receive float intervals even though the scene clock uses double.
static bool valid_component_step(double dt) {
    return isfinite(dt) && dt >= FLT_TRUE_MIN && dt <= FLT_MAX;
}

void tc_scene_run_frame(tc_scene_handle h, double wall_dt, bool editor_mode, tc_scene_update_error* error) {
    if (tc_scene_get_mode(h) != (editor_mode ? TC_SCENE_MODE_STOP : TC_SCENE_MODE_PLAY))
        return;
    const uint32_t idx = h.index;
    const double scale = editor_mode ? 1.0 : g_pool->slots[idx].time_scale;
    const double fixed_dt = g_pool->slots[idx].fixed_timestep;
    if (!isfinite(wall_dt) || wall_dt < 0.0) {
        tc_log_error("[tc_scene] scene %u rejected invalid frame interval %g", idx, wall_dt);
        return;
    }
    const double dt = wall_dt * scale;
    if (wall_dt > 0.0 && scale > 0.0 && !valid_component_step(dt)) {
        tc_log_error("[tc_scene] scene %u frame interval out of range (dt=%g, scale=%g)", idx, wall_dt, scale);
        return;
    }

    // Reject the whole frame if a fixed step is smaller than the clock's
    // resolution. A step budget alone would keep that debt forever.
    const double previous = g_pool->slots[idx].accumulated_time;
    const double total = previous + dt;
    if (dt > 0.0 && total == previous) {
        tc_log_error("[tc_scene] scene %u cannot accumulate interval %g at time %g", idx, dt, previous);
        return;
    }
    if (!isfinite(total) || total * DBL_EPSILON >= fixed_dt) {
        tc_log_error("[tc_scene] scene %u cannot advance fixed step %g at accumulated time %g", idx, fixed_dt, total);
        return;
    }

    const bool profile = tc_profiler_enabled();
    // 1. Process pending start
    if (profile)
        tc_profiler_begin_section("Start");
    const bool started = process_pending_start(h, editor_mode, profile, error);
    if (profile)
        tc_profiler_end_section();

    if (!started || !handle_alive(h))
        return;

    // 2. Fixed update loop
    if (profile)
        tc_profiler_begin_section("Fixed Update");
    tc_scene_slot* slot = &g_pool->slots[idx];
    slot->accumulated_time += dt;
    int steps = 0;
    bool ok = true;
    while (scale != 0.0 && slot->accumulated_time >= fixed_dt) {
        if (steps == TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE) {
            tc_log_warn("[tc_scene] scene %u deferred fixed updates after %d steps (%g s remaining)",
                        idx,
                        steps,
                        slot->accumulated_time);
            break;
        }
        // Consume before dispatch so a callback resetting the clock cannot
        // leave a negative balance when it returns.
        slot->accumulated_time -= fixed_dt;
        ++steps;
        ok = dispatch_updates(
            h, &slot->fixed_update_list, TC_COMPONENT_LIFECYCLE_FIXED_UPDATE, (float)fixed_dt, editor_mode, profile, error);
        if (!ok)
            break;
    }
    if (profile)
        tc_profiler_end_section();
    if (!ok)
        return;

    // 3. Regular update
    if (profile)
        tc_profiler_begin_section("Update");
    ok = dispatch_updates(h, &slot->update_list, TC_COMPONENT_LIFECYCLE_UPDATE, (float)dt, editor_mode, profile, error);
    if (profile)
        tc_profiler_end_section();
    if (!ok)
        return;

    // Extension update hooks
    if (profile)
        tc_profiler_begin_section("Extensions");
    tc_scene_ext_on_scene_update(h, dt);
    if (profile)
        tc_profiler_end_section();
    if (!handle_alive(h))
        return;

    // 4. Late update runs after all regular component and extension updates.
    if (profile)
        tc_profiler_begin_section("Late Update");
    dispatch_updates(h, &slot->late_update_list, TC_COMPONENT_LIFECYCLE_LATE_UPDATE, (float)dt, editor_mode, profile, error);
    if (profile)
        tc_profiler_end_section();
}

void tc_scene_update(tc_scene_handle h, double dt) {
    tc_scene_run_frame(h, dt, false, NULL);
}

void tc_scene_editor_update(tc_scene_handle h, double dt) {
    tc_scene_run_frame(h, dt, true, NULL);
}

void tc_scene_set_work_callback(tc_scene_handle h, tc_scene_work_callback callback, void* userdata) {
    if (!handle_alive(h) || SCENE_SLOT(h.index)->owner) {
        tc_log_error("[tc_scene] cannot override the work callback of an owned or expired scene");
        return;
    }
    g_pool->slots[h.index].work_callback = callback;
    g_pool->slots[h.index].work_userdata = userdata;
}

void tc_scene_notify_work_changed(tc_scene_handle h) {
    if (!handle_alive(h)) return;
    tc_scene_slot* slot = &g_pool->slots[h.index];
    if (slot->work_callback) slot->work_callback(slot->work_userdata);
}

void tc_scene_acquire_update_request(tc_scene_handle h) {
    if (!handle_alive(h)) return;
    g_pool->slots[h.index].update_requests++;
    tc_scene_notify_work_changed(h);
}

void tc_scene_release_update_request(tc_scene_handle h) {
    if (!handle_alive(h)) return;
    if (g_pool->slots[h.index].update_requests == 0) {
        tc_log_error("[tc_scene] unbalanced update request release");
        return;
    }
    g_pool->slots[h.index].update_requests--;
    tc_scene_notify_work_changed(h);
}

tc_scene_work_state tc_scene_get_work_state(tc_scene_handle h) {
    tc_scene_work_state result = {0};
    if (!handle_alive(h)) return result;
    tc_scene_slot* slot = &g_pool->slots[h.index];
    result.render_requested = slot->render_requested;
    if (slot->mode == TC_SCENE_MODE_INACTIVE) return result;
    const bool editor = slot->mode == TC_SCENE_MODE_STOP;
    const size_t mode_index = editor ? 1 : 0;
    result.pending_update = slot->pending_start_revision != slot->pending_start_processed_revision[mode_index];
    result.continuous_update = slot->mode == TC_SCENE_MODE_PLAY || slot->update_requests != 0;
    ComponentList* lists[] = {&slot->update_list, &slot->fixed_update_list, &slot->late_update_list};
    for (size_t j = 0; j < 3 && !result.continuous_update; ++j) {
        for (size_t i = 0; i < lists[j]->count; ++i) {
            tc_component* c = lists[j]->items[i];
            if (c->enabled && (!editor || c->active_in_editor) && component_entity_enabled(c)) {
                result.continuous_update = true;
                break;
            }
        }
    }
    result.continuous_update = result.continuous_update || tc_scene_ext_requires_continuous_update(h);
    return result;
}

void tc_scene_request_render(tc_scene_handle h) {
    if (!handle_alive(h))
        return;
    ++g_pool->slots[h.index].render_revision;
    tc_scene_request_frame(h);
}

uint64_t tc_scene_render_revision(tc_scene_handle h) {
    return handle_alive(h) ? g_pool->slots[h.index].render_revision : 0;
}

void tc_scene_request_frame(tc_scene_handle h) {
    if (!handle_alive(h))
        return;
    g_pool->slots[h.index].render_requested = true;
    tc_scene_notify_work_changed(h);
}

bool tc_scene_consume_render_request(tc_scene_handle h) {
    if (!handle_alive(h))
        return false;
    bool requested = g_pool->slots[h.index].render_requested;
    g_pool->slots[h.index].render_requested = false;
    return requested;
}

void tc_scene_foreach_with_capability(
    tc_scene_handle h, tc_component_cap_id cap_id, tc_component_iter_fn callback, void* user_data, int filter_flags) {
    if (!handle_alive(h) || !callback)
        return;

    uint32_t slot = 0;
    if (!tc_component_capability_slot(cap_id, &slot))
        return;

    uint32_t idx = h.index;
    for (tc_component* c = CAPABILITY_HEAD(idx, slot); c != NULL; c = c->capability_next[slot]) {
        if (!component_passes_filter(c, filter_flags))
            continue;
        if (!callback(c, user_data))
            return;
    }
}

size_t tc_scene_capability_count(tc_scene_handle h, tc_component_cap_id cap_id) {
    if (!handle_alive(h))
        return 0;
    uint32_t slot = 0;
    if (!tc_component_capability_slot(cap_id, &slot))
        return 0;
    return CAPABILITY_COUNT(h.index, slot);
}

void tc_scene_reindex_component_capabilities(tc_scene_handle h, tc_component* c) {
    if (!handle_alive(h) || !c)
        return;

    uint32_t idx = h.index;
    scene_capability_sync_legacy_bridges(c);

    for (uint32_t slot = 0; slot < TC_COMPONENT_MAX_CAPABILITIES; slot++) {
        scene_capability_detach(idx, c, slot);
    }
    for (uint32_t slot = 0; slot < TC_COMPONENT_MAX_CAPABILITIES; slot++) {
        scene_capability_attach(idx, c, slot);
    }
}

void tc_scene_reindex_component_capability(tc_scene_handle h, tc_component* c, tc_component_cap_id cap_id) {
    if (!handle_alive(h) || !c)
        return;

    uint32_t slot = 0;
    if (!tc_component_capability_slot(cap_id, &slot))
        return;

    uint32_t idx = h.index;
    scene_capability_sync_legacy_bridges(c);
    scene_capability_detach(idx, c, slot);
    scene_capability_attach(idx, c, slot);
}

void tc_scene_unindex_component_capability(tc_scene_handle h, tc_component* c, tc_component_cap_id cap_id) {
    if (!handle_alive(h) || !c)
        return;

    uint32_t slot = 0;
    if (!tc_component_capability_slot(cap_id, &slot))
        return;

    scene_capability_detach(h.index, c, slot);
}

// ============================================================================
// Notification helpers
// ============================================================================

static bool notify_editor_start_callback(tc_entity_pool* pool, tc_entity_id id, void* user_data) {
    (void)user_data;
    size_t count = tc_entity_pool_component_count(pool, id);
    for (size_t i = 0; i < count; i++) {
        tc_component* c = tc_entity_pool_component_at(pool, id, i);
        if (c && c->vtable && c->vtable->on_editor_start) {
            c->vtable->on_editor_start(c);
        }
    }
    return true;
}

void tc_scene_notify_editor_start(tc_scene_handle h) {
    if (!handle_alive(h))
        return;
    if (tc_scene_get_mode(h) != TC_SCENE_MODE_STOP) {
        g_pool->slots[h.index].editor_start_pending = true;
        return;
    }
    g_pool->slots[h.index].editor_start_pending = false;
    tc_entity_pool_foreach(scene_slot_entity_pool(&g_pool->slots[h.index]), notify_editor_start_callback, NULL);
}

static void sync_scene_activity(tc_scene_handle h) {
    if (!handle_alive(h))
        return;
    tc_scene_slot* slot = &g_pool->slots[h.index];
    ++slot->activity_dispatch_depth;
    const size_t count = slot->members.count;
    for (size_t i = 0; i < count; ++i) {
        tc_component* c = slot->members.items[i];
        if (c) {
            const bool retained = retain_entity_owned_component(c);
            set_component_active(c, tc_scene_is_active(h));
            if (retained)
                tc_component_release(c);
            // A hook can destroy the scene and reuse the same slot.
            if (!handle_alive(h))
                return;
        }
    }
    if (--slot->activity_dispatch_depth == 0) {
        size_t live = 0;
        for (size_t i = 0; i < slot->members.count; ++i) {
            if (slot->members.items[i]) {
                slot->members.items[i]->lifecycle_member_index = (uint32_t)live;
                slot->members.items[live++] = slot->members.items[i];
            }
        }
        slot->members.count = live;
    }
}

void tc_scene_notify_scene_inactive(tc_scene_handle h) {
    if (!tc_scene_is_active(h))
        sync_scene_activity(h);
}

void tc_scene_notify_scene_active(tc_scene_handle h) {
    if (tc_scene_is_active(h))
        sync_scene_activity(h);
}

// ============================================================================
// Fixed Timestep Configuration
// ============================================================================

double tc_scene_fixed_timestep(tc_scene_handle h) {
    if (!handle_alive(h))
        return 1.0 / 60.0;
    return g_pool->slots[h.index].fixed_timestep;
}

void tc_scene_set_fixed_timestep(tc_scene_handle h, double dt) {
    if (!handle_alive(h))
        return;
    if (!valid_component_step(dt)) {
        tc_log_error("[tc_scene] fixed timestep must fit a positive finite float, got %g", dt);
        return;
    }
    if (g_pool->slots[h.index].accumulated_time * DBL_EPSILON >= dt) {
        tc_log_error("[tc_scene] fixed timestep %g is too small for the current accumulated time %g",
                     dt,
                     g_pool->slots[h.index].accumulated_time);
        return;
    }
    g_pool->slots[h.index].fixed_timestep = dt;
}

double tc_scene_time_scale(tc_scene_handle h) {
    if (!handle_alive(h))
        return 1.0;
    return g_pool->slots[h.index].time_scale;
}

void tc_scene_set_time_scale(tc_scene_handle h, double scale) {
    if (!handle_alive(h))
        return;
    if (!isfinite(scale) || scale < 0.0) {
        tc_log_error("[tc_scene] time scale must be finite and non-negative");
        return;
    }
    g_pool->slots[h.index].time_scale = scale;
}

double tc_scene_accumulated_time(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0.0;
    return g_pool->slots[h.index].accumulated_time;
}

void tc_scene_reset_accumulated_time(tc_scene_handle h) {
    if (!handle_alive(h))
        return;
    g_pool->slots[h.index].accumulated_time = 0.0;
}

// ============================================================================
// Component Queries
// ============================================================================

size_t tc_scene_entity_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return tc_entity_pool_count(scene_slot_entity_pool(&g_pool->slots[h.index]));
}

size_t tc_scene_pending_start_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return g_pool->slots[h.index].pending_starts.count;
}

uint64_t tc_scene_pending_start_scan_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return g_pool->slots[h.index].pending_start_scan_count;
}

uint64_t tc_scene_pending_start_visit_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return g_pool->slots[h.index].pending_start_visit_count;
}

size_t tc_scene_update_list_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return g_pool->slots[h.index].update_list.count;
}

size_t tc_scene_fixed_update_list_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return g_pool->slots[h.index].fixed_update_list.count;
}

size_t tc_scene_late_update_list_count(tc_scene_handle h) {
    if (!handle_alive(h))
        return 0;
    return g_pool->slots[h.index].late_update_list.count;
}

// ============================================================================
// Entity Queries
// ============================================================================

typedef struct {
    const char* target_name;
    tc_entity_id found_id;
} FindByNameData;

static bool find_by_name_callback(tc_entity_pool* pool, tc_entity_id id, void* user_data) {
    FindByNameData* data = (FindByNameData*)user_data;
    const char* name = tc_entity_pool_name(pool, id);
    if (name && strcmp(name, data->target_name) == 0) {
        data->found_id = id;
        return false;
    }
    return true;
}

tc_entity_id tc_scene_find_entity_by_name(tc_scene_handle h, const char* name) {
    if (!handle_alive(h) || !name)
        return TC_ENTITY_ID_INVALID;

    FindByNameData data;
    data.target_name = name;
    data.found_id = TC_ENTITY_ID_INVALID;

    tc_entity_pool_foreach(scene_slot_entity_pool(&g_pool->slots[h.index]), find_by_name_callback, &data);
    return data.found_id;
}

// ============================================================================
// Component Type Lists
// ============================================================================

tc_component* tc_scene_first_component_of_type(tc_scene_handle h, const char* type_name) {
    if (!handle_alive(h) || !type_name)
        return NULL;
    return (tc_component*)tc_resource_map_get(g_pool->slots[h.index].type_heads, type_name);
}

size_t tc_scene_count_components_of_type(tc_scene_handle h, const char* type_name) {
    size_t count = 0;
    for (tc_component* c = tc_scene_first_component_of_type(h, type_name); c != NULL; c = c->type_next) {
        count++;
    }
    return count;
}

void tc_scene_foreach_component_of_type(tc_scene_handle h,
                                        const char* type_name,
                                        tc_component_iter_fn callback,
                                        void* user_data) {
    if (!handle_alive(h) || !type_name || !callback)
        return;

    const char* types[64];
    size_t type_count = tc_component_registry_get_type_and_descendants(type_name, types, 64);

    if (type_count == 0) {
        for (tc_component* c = tc_scene_first_component_of_type(h, type_name); c != NULL; c = c->type_next) {
            if (!callback(c, user_data))
                return;
        }
        return;
    }

    for (size_t i = 0; i < type_count; i++) {
        for (tc_component* c = tc_scene_first_component_of_type(h, types[i]); c != NULL; c = c->type_next) {
            if (!callback(c, user_data))
                return;
        }
    }
}

// ============================================================================
// Component Type Enumeration
// ============================================================================

typedef struct {
    tc_scene_component_type* types;
    size_t count;
    size_t capacity;
} ComponentTypeCollector;

static bool collect_component_type(const char* key, void* value, void* user_data) {
    ComponentTypeCollector* collector = (ComponentTypeCollector*)user_data;
    tc_component* head = (tc_component*)value;

    size_t count = 0;
    for (tc_component* c = head; c != NULL; c = c->type_next) {
        count++;
    }

    if (count == 0)
        return true;

    if (collector->count >= collector->capacity) {
        size_t new_cap = collector->capacity == 0 ? 16 : collector->capacity * 2;
        tc_scene_component_type* new_types =
            (tc_scene_component_type*)realloc(collector->types, new_cap * sizeof(tc_scene_component_type));
        if (!new_types)
            return false;
        collector->types = new_types;
        collector->capacity = new_cap;
    }

    collector->types[collector->count].type_name = key;
    collector->types[collector->count].count = count;
    collector->count++;

    return true;
}

tc_scene_component_type* tc_scene_get_all_component_types(tc_scene_handle h, size_t* out_count) {
    if (!out_count)
        return NULL;
    *out_count = 0;

    if (!handle_alive(h))
        return NULL;

    ComponentTypeCollector collector = {NULL, 0, 0};
    tc_resource_map_foreach(g_pool->slots[h.index].type_heads, collect_component_type, &collector);

    *out_count = collector.count;
    return collector.types;
}

// ============================================================================
// Scene Mode
// ============================================================================

tc_scene_mode tc_scene_get_mode(tc_scene_handle h) {
    if (!handle_alive(h))
        return TC_SCENE_MODE_INACTIVE;
    return g_pool->slots[h.index].mode;
}

bool tc_scene_is_active(tc_scene_handle h) {
    return tc_scene_get_mode(h) != TC_SCENE_MODE_INACTIVE;
}

bool tc_scene_is_playing(tc_scene_handle h) {
    return tc_scene_get_mode(h) == TC_SCENE_MODE_PLAY;
}

void tc_scene_set_mode(tc_scene_handle h, tc_scene_mode mode) {
    if (!handle_alive(h))
        return;
    if (mode != TC_SCENE_MODE_INACTIVE && mode != TC_SCENE_MODE_STOP && mode != TC_SCENE_MODE_PLAY) {
        tc_log_error("[tc_scene] invalid scene mode: %d", (int)mode);
        return;
    }
    if (mode != TC_SCENE_MODE_INACTIVE && !tc_scene_can_attach(h)) {
        tc_log_error("[tc_scene] cannot activate a delegated or closing scene");
        return;
    }
    tc_scene_mode old_mode = g_pool->slots[h.index].mode;
    if (mode == old_mode)
        return;
    g_pool->slots[h.index].mode = mode;
    tc_scene_request_render(h);
    if (mode == TC_SCENE_MODE_INACTIVE || old_mode == TC_SCENE_MODE_INACTIVE)
        sync_scene_activity(h);
    if (tc_scene_get_mode(h) == TC_SCENE_MODE_STOP && g_pool->slots[h.index].editor_start_pending)
        tc_scene_notify_editor_start(h);
    if (handle_alive(h) && tc_scene_get_mode(h) == mode) {
        const tc_scene_mode_changed_event change = {old_mode, mode};
        const tc_event event = {TC_EVENT_SCENE_MODE_CHANGED, NULL, &change, sizeof(change), 0};
        tc_scene_publish_event(h, &event);
    }
}

void tc_scene_mark_component_startability_changed(tc_scene_handle h) {
    if (!handle_alive(h))
        return;
    tc_scene_slot* slot = &g_pool->slots[h.index];
    slot->pending_start_revision++;
    tc_scene_notify_work_changed(h);
    if (slot->pending_start_revision == 0) {
        slot->pending_start_revision = 1;
        slot->pending_start_processed_revision[0] = 0;
        slot->pending_start_processed_revision[1] = 0;
    }
}

// ============================================================================
// Metadata
// ============================================================================

tc_value* tc_scene_get_metadata(tc_scene_handle h) {
    if (!handle_alive(h))
        return NULL;
    return &g_pool->slots[h.index].metadata;
}

void tc_scene_set_metadata(tc_scene_handle h, tc_value value) {
    if (!handle_alive(h))
        return;
    tc_value_free(&g_pool->slots[h.index].metadata);
    g_pool->slots[h.index].metadata = value;
}
