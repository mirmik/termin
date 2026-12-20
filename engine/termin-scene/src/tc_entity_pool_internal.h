#pragma once

#include "core/tc_archetype.h"
#include "core/tc_entity_pool.h"
#include "tc_hash_map_internal.h"

#include <tcbase/tc_types.h>

// Owner-only destruction paths. Keep both handles resolvable until the last
// component removal callback has finished.
void tc_entity_pool_registry_destroy_owned(tc_entity_pool_handle handle);
void tc_entity_pool_destroy_owned(tc_entity_pool* pool);
bool tc_entity_pool_registry_shutting_down(void);
bool tc_entity_pool_registry_destroying_pool(void);

// Index the newly owned component before its attachment hooks, then join
// the scene's current activity after both hooks have completed.
bool tc_scene_attach_entity_component(tc_scene_handle scene, tc_component* component);

typedef struct {
    size_t members, pending, update, fixed, late;
} tc_migration_members;

bool tc_scene_prepare_migration(tc_scene_handle scene, tc_component* component,
                                tc_migration_members* extra, tc_calloc_fn allocate);
bool tc_archetype_reserve_rows(tc_archetype* arch, size_t required, const tc_soa_type_registry* reg,
                               tc_calloc_fn allocate);

// Move a live row between distinct archetypes. Return the entity swapped into its old slot.
tc_entity_id tc_archetype_move_row(tc_archetype* src,
                                   uint32_t src_row,
                                   tc_archetype* dst,
                                   tc_entity_id dst_id,
                                   uint32_t* dst_row,
                                   const tc_soa_type_registry* reg);

tc_archetype* tc_entity_pool_ensure_archetype(tc_entity_pool* pool, uint64_t mask);
// Change a row's type set or transfer it to a new entity in another pool.
// The destination must be the same entity or an empty slot. NULL target removes all values.
void tc_entity_pool_move_soa(
    tc_entity_pool* src, tc_entity_id src_id, tc_entity_pool* dst, tc_entity_id dst_id, tc_archetype* target);

typedef tc_vec3 Vec3;
typedef tc_quat Quat;

typedef struct {
    Vec3 position;
    Quat rotation;
    Vec3 scale;
} Pose3;

typedef struct {
    tc_entity_id* items;
    size_t count;
    size_t capacity;
} EntityIdArray;

typedef struct {
    tc_component** items;
    size_t count;
    size_t capacity;
} ComponentArray;

typedef struct {
    const char** items;
    size_t count;
    size_t capacity;
} StringArray;

// Each slot has the same index in all columns. Keep their declarations,
// layout and relocation driven by this one list.
#define TC_ENTITY_SLOT_COLUMNS(X)                                                                                      \
    X(uint32_t, free_stack)                                                                                            \
    X(uint32_t, generations)                                                                                           \
    X(bool, alive)                                                                                                     \
    X(bool, visible)                                                                                                   \
    X(uint32_t, presentation_hides)                                                                                    \
    X(bool, presentation_hidden)                                                                                       \
    X(bool, enabled)                                                                                                   \
    X(bool, pickable)                                                                                                  \
    X(bool, selectable)                                                                                                \
    X(bool, transform_dirty)                                                                                           \
    X(uint32_t, version_for_walking_to_proximal)                                                                       \
    X(uint32_t, version_for_walking_to_distal)                                                                         \
    X(uint32_t, version_only_my)                                                                                       \
    X(int, priorities)                                                                                                 \
    X(uint64_t, layers)                                                                                                \
    X(uint64_t, entity_flags)                                                                                          \
    X(uint32_t, pick_ids)                                                                                              \
    X(Vec3, local_positions)                                                                                           \
    X(Quat, local_rotations)                                                                                           \
    X(Vec3, local_scales)                                                                                              \
    X(Vec3, world_positions)                                                                                           \
    X(Quat, world_rotations)                                                                                           \
    X(Vec3, world_scales)                                                                                              \
    X(uint8_t, world_transform_kinds)                                                                                  \
    X(Vec3, world_basis_x)                                                                                             \
    X(Vec3, world_basis_y)                                                                                             \
    X(Vec3, world_basis_z)                                                                                             \
    X(char*, names)                                                                                                    \
    X(char*, uuids)                                                                                                    \
    X(uint64_t, runtime_ids)                                                                                           \
    X(tc_entity_id, parent_ids)                                                                                        \
    X(EntityIdArray, children)                                                                                         \
    X(ComponentArray, components)                                                                                      \
    X(uint32_t, soa_archetype_ids)                                                                                     \
    X(uint32_t, soa_archetype_rows)                                                                                    \
    X(uint64_t, soa_type_masks)

struct tc_entity_pool {
    size_t capacity;
    size_t count;
    size_t free_count;
    uint64_t next_runtime_id;
    uint32_t next_pick_id;

    // Allocate slot storage, entity metadata and index entries from the same source.
    tc_calloc_fn allocate;
    void* slot_storage;
#define DECLARE_COLUMN(type, name) type* name;
    TC_ENTITY_SLOT_COLUMNS(DECLARE_COLUMN)
#undef DECLARE_COLUMN

    EntityIdArray roots;
    tc_str_map* by_uuid;
    tc_u32_map* by_pick_id;
    tc_entity_pool_handle registry_handle;
    tc_scene_handle scene;

    tc_archetype** archetypes;
    size_t archetype_count;
    size_t archetype_capacity;
    tc_u64_map* archetype_by_mask;
};
