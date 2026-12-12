#include "physics/tc_collision.h"
#include "physics/tc_collision_world.h"
#include <termin/collision/collision_world.hpp>
#include <termin/collision/collision_world_c.hpp>

using namespace termin::collision;

extern "C" {

TERMIN_COLLISION_API void tc_scene_collision_update(tc_scene_handle scene) {
    void* cw = tc_collision_world_get_scene(scene);
    if (!cw)
        return;

    auto* world = static_cast<CollisionWorld*>(cw);
    world->update_all();
}

TERMIN_COLLISION_API void tc_scene_collision_set_broad_phase_mode(tc_scene_handle scene, int mode) {
    void* cw = tc_collision_world_ensure_scene(scene);
    if (!cw)
        return;

    auto* world = static_cast<CollisionWorld*>(cw);
    switch (mode) {
    case TC_COLLISION_BROAD_PHASE_NAIVE:
        world->set_broad_phase_mode(BroadPhaseMode::Naive);
        break;
    case TC_COLLISION_BROAD_PHASE_BVH:
    default:
        world->set_broad_phase_mode(BroadPhaseMode::BVH);
        break;
    }
}

TERMIN_COLLISION_API int tc_scene_collision_get_broad_phase_mode(tc_scene_handle scene) {
    void* cw = tc_collision_world_get_scene(scene);
    if (!cw)
        return TC_COLLISION_BROAD_PHASE_BVH;

    auto* world = static_cast<CollisionWorld*>(cw);
    return world->broad_phase_mode() == BroadPhaseMode::Naive ? TC_COLLISION_BROAD_PHASE_NAIVE
                                                              : TC_COLLISION_BROAD_PHASE_BVH;
}

TERMIN_COLLISION_API int tc_scene_has_collisions(tc_scene_handle scene) {
    return tc_collision_world_detect_contacts(tc_collision_world_ensure_scene(scene), nullptr) != 0;
}

TERMIN_COLLISION_API size_t tc_scene_collision_count(tc_scene_handle scene) {
    auto* world = static_cast<CollisionWorld*>(tc_collision_world_get_scene(scene));
    return world ? world->last_contacts_c().size() : 0;
}

TERMIN_COLLISION_API tc_contact_manifold* tc_scene_detect_collisions(tc_scene_handle scene, size_t* out_count) {
    tc_contact_manifold* contacts = nullptr;
    size_t count = tc_collision_world_detect_contacts(tc_collision_world_ensure_scene(scene), &contacts);
    if (out_count)
        *out_count = count;
    return contacts;
}

TERMIN_COLLISION_API tc_contact_manifold* tc_scene_get_collision(tc_scene_handle scene, size_t index) {
    auto* world = static_cast<CollisionWorld*>(tc_collision_world_get_scene(scene));
    if (!world)
        return nullptr;
    auto contacts = world->last_contacts_c();
    return index < contacts.size() ? &contacts[index] : nullptr;
}

} // extern "C"
