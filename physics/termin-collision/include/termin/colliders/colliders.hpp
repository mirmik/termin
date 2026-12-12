#pragma once

/**
 * @file colliders.hpp
 * @brief Convenience header для всех коллайдеров.
 */

#include "attached_collider.hpp"
#include "box_collider.hpp"
#include "capsule_collider.hpp"
#include "collider.hpp"
#include "collider_primitive.hpp"
#include "convex_hull_collider.hpp"
#include "gjk.hpp"
#include "sphere_collider.hpp"
#include "union_collider.hpp"

namespace termin {
    namespace colliders {

        inline ColliderHit ConvexHullCollider::closest_to_box_impl(const BoxCollider& box) const {
            ColliderHit hit = gjk_collide(box, *this);
            std::swap(hit.point_on_a, hit.point_on_b);
            hit.normal = hit.normal * (-1.0);
            return hit;
        }

        inline ColliderHit ConvexHullCollider::closest_to_sphere_impl(const SphereCollider& sphere) const {
            ColliderHit hit = gjk_collide(sphere, *this);
            std::swap(hit.point_on_a, hit.point_on_b);
            hit.normal = hit.normal * (-1.0);
            return hit;
        }

        inline ColliderHit ConvexHullCollider::closest_to_capsule_impl(const CapsuleCollider& capsule) const {
            ColliderHit hit = gjk_collide(capsule, *this);
            std::swap(hit.point_on_a, hit.point_on_b);
            hit.normal = hit.normal * (-1.0);
            return hit;
        }

    } // namespace colliders
} // namespace termin
