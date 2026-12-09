#include "core/tc_scene_extension.h"
#include "physics/tc_collision_world.h"

#include <stddef.h>
#include <stdlib.h>

#include <tcbase/tc_log.h>

static tc_collision_world_alloc_fn s_collision_world_alloc_fn = NULL;
static tc_collision_world_free_fn s_collision_world_free_fn = NULL;

typedef struct tc_collision_world_ext_instance {
    tc_collision_world* world;
} tc_collision_world_ext_instance;

static void* collision_world_ext_create(tc_scene_handle scene, void* type_userdata) {
    (void)scene;
    (void)type_userdata;

    tc_collision_world_ext_instance* inst =
        (tc_collision_world_ext_instance*)calloc(1, sizeof(tc_collision_world_ext_instance));
    if (!inst) {
        tc_log_error("[tc_collision_world] failed to allocate extension instance");
        return NULL;
    }

    return inst;
}

static void collision_world_ext_destroy(void* ext, void* type_userdata) {
    (void)type_userdata;
    if (!ext)
        return;

    tc_collision_world_ext_instance* inst = (tc_collision_world_ext_instance*)ext;
    if (inst->world) {
        tc_collision_world_free(inst->world);
        inst->world = NULL;
    }
    free(inst);
}

static void collision_world_ext_on_scene_update(void* ext, double dt, void* type_userdata) {
    (void)dt;
    (void)type_userdata;
    if (!ext)
        return;

    tc_collision_world_ext_instance* inst = (tc_collision_world_ext_instance*)ext;
    if (inst->world)
        tc_collision_world_update_all(inst->world);
}

static bool collision_world_requires_continuous_update(void* ext, void* type_userdata) {
    (void)ext;
    (void)type_userdata;
    // Transform synchronization has no clock of its own. It runs on every
    // requested scene update, but does not keep an unchanged editor scene awake.
    return false;
}

void tc_collision_world_extension_init(void) {
    if (tc_scene_ext_is_registered(TC_SCENE_EXT_TYPE_COLLISION_WORLD))
        return;

    tc_scene_ext_vtable vtable = {
        .create = collision_world_ext_create,
        .destroy = collision_world_ext_destroy,
        .on_scene_update = collision_world_ext_on_scene_update,
        .requires_continuous_update = collision_world_requires_continuous_update,
    };

    if (!tc_scene_ext_register(
            TC_SCENE_EXT_TYPE_COLLISION_WORLD, "collision_world", "", &vtable, NULL)) {
        tc_log_error("[tc_collision_world] failed to register collision_world extension type");
        return;
    }
}

void tc_collision_world_set_allocator(tc_collision_world_alloc_fn alloc_fn, tc_collision_world_free_fn free_fn) {
    s_collision_world_alloc_fn = alloc_fn;
    s_collision_world_free_fn = free_fn;
}

tc_collision_world* tc_collision_world_new(void) {
    if (!s_collision_world_alloc_fn) {
        tc_log(TC_LOG_WARN, "tc_collision_world_new: allocator not registered");
        return NULL;
    }
    return s_collision_world_alloc_fn();
}

void tc_collision_world_free(tc_collision_world* cw) {
    if (!s_collision_world_free_fn) {
        tc_log(TC_LOG_WARN, "tc_collision_world_free: deallocator not registered");
        return;
    }
    if (cw) {
        s_collision_world_free_fn(cw);
    }
}

tc_collision_world* tc_collision_world_get_scene(tc_scene_handle scene) {
    tc_collision_world_ext_instance* inst =
        (tc_collision_world_ext_instance*)tc_scene_ext_get(scene, TC_SCENE_EXT_TYPE_COLLISION_WORLD);
    return inst ? inst->world : NULL;
}

static tc_collision_world_ext_instance* ensure_extension(tc_scene_handle scene) {
    if (!tc_scene_ext_has(scene, TC_SCENE_EXT_TYPE_COLLISION_WORLD) &&
        !tc_scene_ext_attach(scene, TC_SCENE_EXT_TYPE_COLLISION_WORLD))
        return NULL;
    return (tc_collision_world_ext_instance*)tc_scene_ext_get(scene, TC_SCENE_EXT_TYPE_COLLISION_WORLD);
}

tc_collision_world* tc_collision_world_ensure_scene(tc_scene_handle scene) {
    tc_collision_world_ext_instance* inst = ensure_extension(scene);
    if (!inst)
        return NULL;
    if (!inst->world) {
        inst->world = tc_collision_world_new();
        if (inst->world)
            tc_collision_world_bind_scene(inst->world, scene);
    }
    return inst->world;
}

bool tc_collision_world_set_scene(tc_scene_handle scene, tc_collision_world* cw) {
    tc_collision_world_ext_instance* inst = ensure_extension(scene);
    if (!inst) {
        return false;
    }

    if (inst->world && inst->world != cw) {
        tc_collision_world_free(inst->world);
    }
    inst->world = cw;
    if (cw)
        tc_collision_world_bind_scene(cw, scene);
    return true;
}

tc_component_cap_id tc_collision_shape_source_capability(void) {
    static tc_component_cap_id id = TC_COMPONENT_CAPABILITY_INVALID_ID;
    if (id == TC_COMPONENT_CAPABILITY_INVALID_ID)
        id = tc_component_capability_register("collision_shape_source");
    return id;
}
