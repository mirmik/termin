// collision_world_c.cpp - C API implementation for CollisionWorld
#include "physics/tc_collision_world.h"
#include "termin/colliders/attached_collider.hpp"
#include <algorithm>
#include <termin/collision/collision_world.hpp>
#include <termin/collision/collision_world_c.hpp>
#include <vector>

using termin::collision::CollisionWorld;

// Local allocator functions registered with the scene component registry.
static tc_collision_world* collision_world_alloc() {
    return new CollisionWorld();
}

static void collision_world_free(tc_collision_world* cw) {
    delete static_cast<CollisionWorld*>(cw);
}

// Static registration: registers allocator when termin_collision loads.
namespace {
    struct CollisionWorldAllocatorRegistrar {
        CollisionWorldAllocatorRegistrar() {
            tc_collision_world_set_allocator(collision_world_alloc, collision_world_free);
        }
    };
    static CollisionWorldAllocatorRegistrar s_registrar;
} // namespace

std::span<tc_contact_manifold> CollisionWorld::detect_contacts_c() {
    auto cpp_manifolds = detect_contacts();
    c_contacts_.clear();
    c_contacts_.reserve(cpp_manifolds.size());

    for (const auto& cpp_m : cpp_manifolds) {
        tc_contact_manifold c_manifold = {};

        c_manifold.entity_a = TC_ENTITY_ID_INVALID;
        c_manifold.entity_b = TC_ENTITY_ID_INVALID;
        if (auto* attached_a = dynamic_cast<termin::colliders::AttachedCollider*>(cpp_m.collider_a)) {
            c_manifold.entity_a = attached_a->owner_entity_id();
        }
        if (auto* attached_b = dynamic_cast<termin::colliders::AttachedCollider*>(cpp_m.collider_b)) {
            c_manifold.entity_b = attached_b->owner_entity_id();
        }

        // Copy normal
        c_manifold.normal[0] = cpp_m.normal_world.x;
        c_manifold.normal[1] = cpp_m.normal_world.y;
        c_manifold.normal[2] = cpp_m.normal_world.z;

        // Copy contact points
        c_manifold.point_count = static_cast<int>(std::min<std::size_t>(cpp_m.points.size(), 4));
        for (int i = 0; i < c_manifold.point_count; ++i) {
            const auto& cpp_pt = cpp_m.points[i];
            const termin::Vec3 position = cpp_pt.representative_point_world();
            c_manifold.points[i].position[0] = position.x;
            c_manifold.points[i].position[1] = position.y;
            c_manifold.points[i].position[2] = position.z;
            c_manifold.points[i].penetration = cpp_pt.signed_gap;
        }

        c_contacts_.push_back(c_manifold);
    }
    return c_contacts_;
}

extern "C" {

TERMIN_COLLISION_API void* tc_collision_world_create(void) {
    return collision_world_alloc();
}

TERMIN_COLLISION_API void tc_collision_world_destroy(void* cw) {
    collision_world_free(static_cast<tc_collision_world*>(cw));
}

TERMIN_COLLISION_API void tc_collision_world_bind_scene(tc_collision_world* cw, tc_scene_handle scene) {
    if (!cw)
        return;
    static_cast<CollisionWorld*>(cw)->set_scene(scene);
}

TERMIN_COLLISION_API int tc_collision_world_size(void* cw) {
    if (!cw)
        return 0;
    return static_cast<int>(static_cast<CollisionWorld*>(cw)->size());
}

TERMIN_COLLISION_API void tc_collision_world_update_all(void* cw) {
    if (!cw)
        return;
    static_cast<CollisionWorld*>(cw)->update_all();
}

TERMIN_COLLISION_API size_t tc_collision_world_detect_contacts(void* cw, tc_contact_manifold** out_manifolds) {
    if (out_manifolds)
        *out_manifolds = nullptr;
    if (!cw)
        return 0;

    auto* world = static_cast<CollisionWorld*>(cw);
    auto snapshot = world->detect_contacts_c();
    if (out_manifolds && !snapshot.empty())
        *out_manifolds = snapshot.data();
    return snapshot.size();
}
}
