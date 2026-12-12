#include "guard_main.h"
#include <physics/tc_collision.h>
#include <physics/tc_collision_world.h>
#include <termin/collision/collision_world.hpp>
#include <termin/collision/collision_world_c.hpp>
#include <termin_collision/termin_collision.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>
#include "termin/collision/collision.hpp"
#include "termin/entity/entity.hpp"
#include "termin/geom/general_transform3.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

using guard::Approx;
using namespace termin::collision;
using namespace termin::colliders;
using termin::AABB;
using termin::Entity;
using termin::GeneralPose3;
using termin::GeneralTransform3;
using termin::Pose3;
using termin::Quat;
using termin::Ray3;
using termin::Vec3;

// ==================== BVH tests ====================

TEST_CASE("BVH empty") {
    BVH bvh;
    CHECK(bvh.empty());
    CHECK_EQ(bvh.node_count(), 0u);
}

TEST_CASE("BVH insert single") {
    BVH bvh;
    SphereCollider sphere(1.0); // at origin

    bvh.insert(&sphere, sphere.aabb());

    CHECK(!bvh.empty());
    CHECK_EQ(bvh.node_count(), 1u);
    CHECK(bvh.validate());
}

TEST_CASE("BVH insert multiple") {
    BVH bvh;
    SphereCollider s1(1.0); // at origin
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0)));

    bvh.insert(&s1, s1.aabb());
    bvh.insert(&s2, s2.aabb());
    bvh.insert(&s3, s3.aabb());

    CHECK_EQ(bvh.node_count(), 5u); // 3 leaves + 2 internal nodes
    CHECK(bvh.validate());
}

TEST_CASE("BVH remove") {
    BVH bvh;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));

    bvh.insert(&s1, s1.aabb());
    bvh.insert(&s2, s2.aabb());
    CHECK_EQ(bvh.node_count(), 3u);

    bvh.remove(&s1);
    CHECK_EQ(bvh.node_count(), 1u);
    CHECK(bvh.validate());

    bvh.remove(&s2);
    CHECK(bvh.empty());
}

TEST_CASE("BVH update no change") {
    BVH bvh;
    SphereCollider sphere(1.0);
    bvh.insert(&sphere, sphere.aabb());

    // Small movement within fattened AABB
    bool changed = bvh.update(&sphere, sphere.aabb());
    CHECK(!changed);
}

TEST_CASE("BVH update with movement") {
    BVH bvh;
    SphereCollider sphere(1.0);
    bvh.insert(&sphere, sphere.aabb());

    // Large movement outside fattened AABB
    sphere = SphereCollider(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0)));
    bool changed = bvh.update(&sphere, sphere.aabb());
    CHECK(changed);
    CHECK(bvh.validate());
}

TEST_CASE("BVH query_aabb") {
    BVH bvh;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0)));

    bvh.insert(&s1, s1.aabb());
    bvh.insert(&s2, s2.aabb());
    bvh.insert(&s3, s3.aabb());

    // Query overlapping s1
    std::vector<Collider*> result;
    AABB query_box(Vec3(-2, -2, -2), Vec3(2, 2, 2));
    bvh.query_aabb(query_box, [&](Collider* c) { result.push_back(c); });

    CHECK_EQ(result.size(), 1u);
    CHECK_EQ(result[0], &s1);
}

TEST_CASE("BVH query_aabb multiple") {
    BVH bvh;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(3, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0)));

    bvh.insert(&s1, s1.aabb());
    bvh.insert(&s2, s2.aabb());
    bvh.insert(&s3, s3.aabb());

    std::vector<Collider*> result;
    AABB query_box(Vec3(-2, -2, -2), Vec3(5, 2, 2));
    bvh.query_aabb(query_box, [&](Collider* c) { result.push_back(c); });

    CHECK_EQ(result.size(), 2u);
}

TEST_CASE("BVH query_ray") {
    BVH bvh;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(0, 5, 0)));

    bvh.insert(&s1, s1.aabb());
    bvh.insert(&s2, s2.aabb());
    bvh.insert(&s3, s3.aabb());

    Ray3 ray(Vec3(-10, 0, 0), Vec3(1, 0, 0));

    std::vector<Collider*> result;
    bvh.query_ray(ray, [&](Collider* c, double, double) { result.push_back(c); });

    CHECK_EQ(result.size(), 2u); // s1 and s2 are on the ray path
}

TEST_CASE("BVH query_all_pairs") {
    CollisionWorld world;
    SphereCollider s1(2.0);
    SphereCollider s2(2.0, GeneralPose3(Quat::identity(), Vec3(3, 0, 0)));  // Overlaps with s1
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0))); // Far away

    world.add(&s1);
    world.add(&s2);
    world.add(&s3);

    std::vector<std::pair<Collider*, Collider*>> pairs;
    world.bvh().query_all_pairs([&](Collider* a, Collider* b) { pairs.push_back({a, b}); });

    // s1 and s2 should be a pair (overlapping AABBs)
    CHECK(pairs.size() >= 1u);
}

// ==================== CollisionWorld tests ====================

TEST_CASE("CollisionWorld empty") {
    CollisionWorld world;
    CHECK_EQ(world.size(), 0u);

    auto manifolds = world.detect_contacts();
    CHECK(manifolds.empty());
}

TEST_CASE("CollisionWorld add/remove") {
    CollisionWorld world;
    SphereCollider sphere(1.0);

    world.add(&sphere);
    CHECK_EQ(world.size(), 1u);
    CHECK(world.contains(&sphere));

    world.remove(&sphere);
    CHECK_EQ(world.size(), 0u);
    CHECK(!world.contains(&sphere));
}

TEST_CASE("CollisionWorld broad phase mode") {
    CollisionWorld world;

    CHECK(world.broad_phase_mode() == BroadPhaseMode::BVH);

    world.set_broad_phase_mode(BroadPhaseMode::Naive);
    CHECK(world.broad_phase_mode() == BroadPhaseMode::Naive);

    world.set_broad_phase_mode(BroadPhaseMode::BVH);
    CHECK(world.broad_phase_mode() == BroadPhaseMode::BVH);
}

TEST_CASE("CollisionWorld detect_contacts no collision") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));

    world.add(&s1);
    world.add(&s2);

    auto manifolds = world.detect_contacts();
    CHECK(manifolds.empty());
}

TEST_CASE("CollisionWorld detect_contacts with collision") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0))); // Overlapping

    world.add(&s1);
    world.add(&s2);

    auto manifolds = world.detect_contacts();
    CHECK_EQ(manifolds.size(), 1u);

    const auto& m = manifolds[0];
    CHECK_EQ(m.points.size(), 1u);
    CHECK(m.points[0].signed_gap < 0); // Negative = penetrating
}

TEST_CASE("CollisionWorld reports a finite contact for a sphere at the center of a box") {
    CollisionWorld world;
    SphereCollider sphere(0.5);
    BoxCollider box(Vec3(1.0, 1.0, 1.0));
    world.add(&sphere);
    world.add(&box);

    for (auto mode : {BroadPhaseMode::Naive, BroadPhaseMode::BVH}) {
        world.set_broad_phase_mode(mode);
        const auto patches = world.detect_contacts();
        REQUIRE(patches.size() == 1u);
        CHECK(world.diagnostics().empty());
        const auto& patch = patches.front();
        REQUIRE(patch.points.size() == 1u);
        const auto& point = patch.points.front();
        CHECK_EQ(patch.normal_world.norm(), Approx(1.0));
        CHECK_EQ(point.signed_gap, Approx(-1.5));
        CHECK_EQ((point.point_on_b_world - point.point_on_a_world).dot(patch.normal_world), Approx(-1.5));
        if (patch.collider_a == &sphere) {
            CHECK(point.point_on_a_world == Vec3(-0.5, 0.0, 0.0));
            CHECK(point.point_on_b_world == Vec3(1.0, 0.0, 0.0));
        } else {
            CHECK(point.point_on_a_world == Vec3(1.0, 0.0, 0.0));
            CHECK(point.point_on_b_world == Vec3(-0.5, 0.0, 0.0));
        }
    }
}

TEST_CASE("Sphere inside a rotated and scaled box separates through the nearest world-space face") {
    const Pose3 pose{Quat::from_axis_angle(Vec3::unit_z(), 0.7), Vec3(3.0, -4.0, 2.0)};
    const BoxCollider box(Vec3(1.0, 1.0, 1.0), GeneralPose3(pose.ang, pose.lin, Vec3(4.0, 1.0, 2.0)));
    const Vec3 center = pose.transform_point(Vec3(3.2, -0.5, 0.2));
    SphereCollider sphere(0.25, GeneralPose3(Quat::identity(), center, Vec3(2.0, 3.0, 4.0)));

    const ColliderHit hit = sphere.closest_to_collider(box);
    const ColliderHit reverse = box.closest_to_collider(sphere);
    const Vec3 normal = pose.transform_vector(Vec3::unit_y());
    CHECK((hit.normal - normal).norm() < 1e-12);
    CHECK((hit.point_on_a - (center + normal * 0.5)).norm() < 1e-12);
    CHECK((hit.point_on_b - pose.transform_point(Vec3(3.2, -1.0, 0.2))).norm() < 1e-12);
    CHECK_EQ(hit.distance, Approx(-1.0));
    CHECK_EQ((hit.point_on_b - hit.point_on_a).dot(hit.normal), Approx(hit.distance));
    CHECK(reverse.normal == -hit.normal);
    CHECK(reverse.point_on_a == hit.point_on_b);
    CHECK(reverse.point_on_b == hit.point_on_a);
    CHECK_EQ(reverse.distance, hit.distance);

    sphere.transform.lin += hit.normal * hit.distance;
    CHECK(std::abs(sphere.closest_to_collider(box).distance) < 1e-12);
}

TEST_CASE("Sphere at or outside a box face keeps the surface contact convention") {
    const BoxCollider box(Vec3(1.0, 1.0, 1.0));
    for (const double x : {1.0, 1.0 + 1e-12, 1.25, 1.5, 2.0}) {
        const SphereCollider sphere(0.5, GeneralPose3(Quat::identity(), Vec3(x, 0.0, 0.0)));
        const ColliderHit hit = sphere.closest_to_collider(box);
        CHECK(hit.normal == Vec3(-1.0, 0.0, 0.0));
        CHECK(hit.point_on_a == Vec3(x - 0.5, 0.0, 0.0));
        CHECK(hit.point_on_b == Vec3(1.0, 0.0, 0.0));
        CHECK_EQ(hit.distance, Approx(x - 1.5));
    }
}

TEST_CASE("CollisionWorld detect_contacts multiple") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(0, 1.5, 0)));

    world.add(&s1);
    world.add(&s2);
    world.add(&s3);

    auto manifolds = world.detect_contacts();
    CHECK_EQ(manifolds.size(), 2u); // s1-s2 and s1-s3
}

TEST_CASE("CollisionWorld naive broad phase detects contacts with current AABBs") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0)));

    world.add(&s1);
    world.add(&s2);

    auto manifolds = world.detect_contacts();
    CHECK(manifolds.empty());

    // Move s2 without updating the BVH. Naive mode should use current collider
    // AABBs.
    s2 = SphereCollider(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));

    manifolds = world.detect_contacts();
    CHECK(manifolds.empty());

    world.set_broad_phase_mode(BroadPhaseMode::Naive);
    manifolds = world.detect_contacts();
    CHECK_EQ(manifolds.size(), 1u);
}

TEST_CASE("CollisionWorld naive broad phase matches BVH broad phase") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(0, 1.5, 0)));
    SphereCollider s4(1.0, GeneralPose3(Quat::identity(), Vec3(10, 0, 0)));

    world.add(&s1);
    world.add(&s2);
    world.add(&s3);
    world.add(&s4);

    auto bvh_manifolds = world.detect_contacts();

    world.set_broad_phase_mode(BroadPhaseMode::Naive);
    auto naive_manifolds = world.detect_contacts();

    CHECK_EQ(naive_manifolds.size(), bvh_manifolds.size());
}

TEST_CASE("CollisionWorld update_pose") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));

    world.add(&s1);
    world.add(&s2);

    auto manifolds = world.detect_contacts();
    CHECK(manifolds.empty());

    // Move s2 to overlap with s1
    s2 = SphereCollider(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));
    world.update_pose(&s2);

    manifolds = world.detect_contacts();
    CHECK_EQ(manifolds.size(), 1u);
}

TEST_CASE("CollisionWorld query_aabb") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));

    world.add(&s1);
    world.add(&s2);

    auto result = world.query_aabb(AABB(Vec3(-2, -2, -2), Vec3(2, 2, 2)));
    CHECK_EQ(result.size(), 1u);
    CHECK_EQ(result[0], &s1);
}

TEST_CASE("CollisionWorld raycast") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(0, 5, 0)));

    world.add(&s1);
    world.add(&s2);
    world.add(&s3);

    Ray3 ray(Vec3(-10, 0, 0), Vec3(1, 0, 0));
    auto hits = world.raycast(ray);

    CHECK_EQ(hits.size(), 2u); // s1 and s2
    // Should be sorted by distance
    CHECK(hits[0].distance < hits[1].distance);
}

TEST_CASE("CollisionWorld raycast_closest") {
    CollisionWorld world;
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(5, 0, 0)));

    world.add(&s1);
    world.add(&s2);

    Ray3 ray(Vec3(-10, 0, 0), Vec3(1, 0, 0));
    auto hit = world.raycast_closest(ray);

    CHECK(hit.hit());
    CHECK_EQ(hit.collider, &s1);
    CHECK_EQ(hit.distance,
             Approx(9.0).epsilon(1e-6)); // Ray starts at -10, hits at -1
}

TEST_CASE("CollisionWorld raycast miss") {
    CollisionWorld world;
    SphereCollider s1(1.0);

    world.add(&s1);

    Ray3 ray(Vec3(-10, 5, 0), Vec3(1, 0, 0)); // Misses the sphere
    auto hit = world.raycast_closest(ray);

    CHECK(!hit.hit());
}

// ==================== Mixed collider tests ====================

TEST_CASE("CollisionWorld mixed colliders") {
    CollisionWorld world;
    SphereCollider sphere(1.0);
    // Overlapping with sphere: box center at (1.2, 0, 0), half_size
    // (0.5,0.5,0.5) extends to 0.7 in x
    BoxCollider box(Vec3(0.5, 0.5, 0.5), GeneralPose3(Quat::identity(), Vec3(1.2, 0, 0)));
    // Overlapping with sphere: capsule axis at y=1.2, radius 0.5 => surface at
    // y=0.7
    CapsuleCollider capsule(0.5, 0.5, GeneralPose3(Quat::identity(), Vec3(0, 1.2, 0)));

    world.add(&sphere);
    world.add(&box);
    world.add(&capsule);

    auto manifolds = world.detect_contacts();
    CHECK_EQ(manifolds.size(), 2u); // sphere-box and sphere-capsule
}

// ==================== AttachedCollider tests ====================

TEST_CASE("AttachedCollider basic") {
    // Create entity pool for test
    tc_entity_pool_handle pool_h = tc_entity_pool_registry_create(16);
    tc_entity_pool* pool = tc_entity_pool_registry_get(pool_h);

    // Create entity at position (5, 0, 0)
    tc_entity_id eid = tc_entity_pool_alloc(pool, "test_entity");
    double pos[3] = {5.0, 0.0, 0.0};
    tc_entity_pool_set_local_position(pool, eid, pos);
    tc_entity_pool_update_transforms(pool);

    GeneralTransform3 transform(pool_h, eid);
    SphereCollider sphere(1.0);
    AttachedCollider attached(&sphere, &transform);

    // Center should be translated
    Vec3 center = attached.center();
    CHECK_EQ(center.x, Approx(5.0).epsilon(1e-12));
    CHECK_EQ(center.y, Approx(0.0).epsilon(1e-12));
    CHECK_EQ(center.z, Approx(0.0).epsilon(1e-12));

    tc_entity_pool_registry_destroy(pool_h);
}

TEST_CASE("AttachedCollider in CollisionWorld") {
    // Create entity pool for test
    tc_entity_pool_handle pool_h = tc_entity_pool_registry_create(16);
    tc_entity_pool* pool = tc_entity_pool_registry_get(pool_h);

    // Create two entities
    tc_entity_id eid1 = tc_entity_pool_alloc(pool, "entity1");
    tc_entity_id eid2 = tc_entity_pool_alloc(pool, "entity2");

    // Entity 2 at position (5, 0, 0) - far from entity 1
    double pos2[3] = {5.0, 0.0, 0.0};
    tc_entity_pool_set_local_position(pool, eid2, pos2);
    tc_entity_pool_update_transforms(pool);

    GeneralTransform3 t1(pool_h, eid1);
    GeneralTransform3 t2(pool_h, eid2);
    SphereCollider s1(1.0);
    SphereCollider s2(1.0);
    AttachedCollider a1(&s1, &t1);
    AttachedCollider a2(&s2, &t2);

    CollisionWorld world;
    world.add(&a1);
    world.add(&a2);

    // No collision - they're far apart
    auto manifolds = world.detect_contacts();
    CHECK(manifolds.empty());

    // Move entity 2 to overlap with entity 1
    double pos2_new[3] = {1.5, 0.0, 0.0};
    tc_entity_pool_set_local_position(pool, eid2, pos2_new);
    tc_entity_pool_update_transforms(pool);
    world.update_pose(&a2);

    manifolds = world.detect_contacts();
    CHECK_EQ(manifolds.size(), 1u);

    tc_entity_pool_registry_destroy(pool_h);
}

namespace {
    void check_mixed_pair(Collider& a, Collider& b, const ColliderHit& expected) {
        const auto check_hit = [&](const ColliderHit& hit, bool reversed) {
            CHECK_EQ(hit.distance, Approx(expected.distance).epsilon(1e-8));
            CHECK((hit.normal - (reversed ? -expected.normal : expected.normal)).norm() < 1e-8);
            CHECK((hit.point_on_a - (reversed ? expected.point_on_b : expected.point_on_a)).norm() < 1e-8);
            CHECK((hit.point_on_b - (reversed ? expected.point_on_a : expected.point_on_b)).norm() < 1e-8);
        };
        for (bool reverse : {false, true}) {
            Collider* first = reverse ? &b : &a;
            Collider* second = reverse ? &a : &b;
            check_hit(first->closest_to_collider(*second), reverse);
            for (auto mode : {BroadPhaseMode::Naive, BroadPhaseMode::BVH}) {
                CollisionWorld world;
                world.set_broad_phase_mode(mode);
                world.add(first);
                world.add(second);
                const auto patches = world.detect_contacts();
                if (!expected.colliding()) {
                    CHECK(patches.empty());
                    continue;
                }
                REQUIRE_EQ(patches.size(), 1u);
                const auto& patch = patches.front();
                CHECK(((patch.collider_a == &a && patch.collider_b == &b) ||
                       (patch.collider_a == &b && patch.collider_b == &a)));
                REQUIRE_EQ(patch.points.size(), 1u);
                const auto& point = patch.points.front();
                check_hit({point.point_on_a_world, point.point_on_b_world, patch.normal_world, point.signed_gap},
                          patch.collider_a == &b);
            }
        }
    }
} // namespace

TEST_CASE("Mixed collider pairs preserve world-space witnesses and contact order") {
    const auto pool_handle = tc_entity_pool_registry_create(16);
    auto* pool = tc_entity_pool_registry_get(pool_handle);
    const auto id = tc_entity_pool_alloc(pool, "offset");
    double pos[3] = {5.0, 0.0, 0.0};
    tc_entity_pool_set_local_position(pool, id, pos);
    tc_entity_pool_update_transforms(pool);
    GeneralTransform3 transform(pool_handle, id);

    SphereCollider local(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));
    AttachedCollider attached(&local, &transform);
    const GeneralPose3 pose(Quat::identity(), Vec3(5, 0, 0));
    BoxCollider box(Vec3(1, 1, 1), pose);
    SphereCollider sphere(1.0, pose);
    CapsuleCollider capsule(1.0, 1.0, pose);
    BoxCollider remote(Vec3(1, 1, 1), GeneralPose3(Quat::identity(), Vec3(20, 0, 0)));
    UnionCollider right({&remote, &attached});
    UnionCollider left({&sphere});
    const ColliderHit expected{{6, 0, 0}, {5.5, 0, 0}, {1, 0, 0}, -0.5};
    check_mixed_pair(box, attached, expected);
    check_mixed_pair(sphere, attached, expected);
    check_mixed_pair(capsule, attached, expected);
    check_mixed_pair(box, right, expected);
    check_mixed_pair(left, attached, expected);
    check_mixed_pair(left, right, expected);

    auto hull = ConvexHullCollider::from_points(
        {{-1, -1, -1}, {1, -1, -1}, {-1, 1, -1}, {1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {-1, 1, 1}, {1, 1, 1}}, pose);
    SphereCollider world_sphere(1.0, GeneralPose3(Quat::identity(), Vec3(6.5, 0, 0)));
    const auto hull_hit = hull.closest_to_collider(world_sphere);
    REQUIRE(hull_hit.colliding());
    check_mixed_pair(hull, attached, hull_hit);
    check_mixed_pair(hull, right, hull_hit);

    pos[0] = 7.0;
    tc_entity_pool_set_local_position(pool, id, pos);
    tc_entity_pool_update_transforms(pool);
    check_mixed_pair(sphere, right, {{6, 0, 0}, {7.5, 0, 0}, {1, 0, 0}, 1.5});

    UnionCollider empty;
    CHECK(std::isinf(sphere.closest_to_collider(empty).distance));
    CHECK(std::isinf(empty.closest_to_collider(sphere).distance));
    tc_entity_pool_registry_destroy(pool_handle);
}

TEST_CASE("AttachedCollider projects affine ancestry through lossy scale") {
    tc_entity_pool_handle pool_h = tc_entity_pool_registry_create(4);
    tc_entity_pool* pool = tc_entity_pool_registry_get(pool_h);
    tc_entity_id parent = tc_entity_pool_alloc(pool, "scaled_parent");
    tc_entity_id child = tc_entity_pool_alloc(pool, "rotated_child");
    CHECK(tc_entity_pool_set_parent_checked(pool, child, parent));

    const double parent_scale[3] = {2.0, 1.0, 0.5};
    tc_entity_pool_set_local_scale(pool, parent, parent_scale);
    const double sin_eighth_turn = std::sin(0.125 * std::acos(-1.0));
    const double cos_eighth_turn = std::cos(0.125 * std::acos(-1.0));
    const double child_rotation[4] = {0.0, 0.0, sin_eighth_turn, cos_eighth_turn};
    tc_entity_pool_set_local_rotation(pool, child, child_rotation);

    GeneralTransform3 transform(pool_h, child);
    BoxCollider box(Vec3(0.5, 0.5, 0.5));
    AttachedCollider attached(&box, &transform);
    const GeneralPose3 projected = attached.world_transform();
    const double expected_xy_scale = std::sqrt(2.5);

    CHECK(transform.kind() == termin::TransformKind::Affine);
    CHECK_EQ(projected.scale.x, Approx(expected_xy_scale).epsilon(1e-12));
    CHECK_EQ(projected.scale.y, Approx(expected_xy_scale).epsilon(1e-12));
    CHECK_EQ(projected.scale.z, Approx(0.5).epsilon(1e-12));
    CHECK_EQ(projected.ang.z, Approx(sin_eighth_turn).epsilon(1e-12));
    CHECK_EQ(projected.ang.w, Approx(cos_eighth_turn).epsilon(1e-12));

    tc_entity_pool_registry_destroy(pool_h);
}

TEST_CASE("AttachedCollider projects rotated local collider under axis scale") {
    tc_entity_pool_handle pool_h = tc_entity_pool_registry_create(2);
    tc_entity_pool* pool = tc_entity_pool_registry_get(pool_h);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "axis_scaled");
    const double scale[3] = {2.0, 1.0, 0.5};
    tc_entity_pool_set_local_scale(pool, entity, scale);

    const double half_sqrt2 = std::sqrt(0.5);
    BoxCollider box(Vec3(0.5, 0.5, 0.5), GeneralPose3(Quat(0.0, 0.0, half_sqrt2, half_sqrt2), Vec3::zero()));
    GeneralTransform3 transform(pool_h, entity);
    AttachedCollider attached(&box, &transform);
    const GeneralPose3 projected = attached.world_transform();

    CHECK_EQ(projected.scale.x, Approx(2.0).epsilon(1e-12));
    CHECK_EQ(projected.scale.y, Approx(1.0).epsilon(1e-12));
    CHECK_EQ(projected.scale.z, Approx(0.5).epsilon(1e-12));
    CHECK_EQ(projected.ang.z, Approx(half_sqrt2).epsilon(1e-12));
    CHECK_EQ(projected.ang.w, Approx(half_sqrt2).epsilon(1e-12));

    tc_entity_pool_registry_destroy(pool_h);
}

TEST_CASE("AttachedCollider rejects singular lossy projection") {
    tc_entity_pool_handle pool_h = tc_entity_pool_registry_create(2);
    tc_entity_pool* pool = tc_entity_pool_registry_get(pool_h);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "singular");
    const double scale[3] = {2.0, 0.0, 0.5};
    tc_entity_pool_set_local_scale(pool, entity, scale);

    BoxCollider box(Vec3(0.5, 0.5, 0.5));
    GeneralTransform3 transform(pool_h, entity);
    AttachedCollider attached(&box, &transform);
    bool threw = false;
    try {
        (void)attached.center();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    tc_entity_pool_registry_destroy(pool_h);
}

// ==================== ContactPatch tests ====================

TEST_CASE("ContactPatch same_pair") {
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(1, 0, 0)));
    SphereCollider s3(1.0, GeneralPose3(Quat::identity(), Vec3(2, 0, 0)));

    ContactPatch m1;
    m1.collider_a = &s1;
    m1.collider_b = &s2;

    ContactPatch m2;
    m2.collider_a = &s2;
    m2.collider_b = &s1; // Same pair, reversed

    ContactPatch m3;
    m3.collider_a = &s1;
    m3.collider_b = &s3; // Different pair

    CHECK(m1.same_pair(m2));
    CHECK(!m1.same_pair(m3));
}

TEST_CASE("ContactPatch pair_key") {
    SphereCollider s1(1.0);
    SphereCollider s2(1.0, GeneralPose3(Quat::identity(), Vec3(1, 0, 0)));

    ContactPatch m1;
    m1.collider_a = &s1;
    m1.collider_b = &s2;

    ContactPatch m2;
    m2.collider_a = &s2;
    m2.collider_b = &s1;

    // Same pair should have same key
    CHECK_EQ(m1.pair_key(), m2.pair_key());
}

// ==================== AABB on colliders tests ====================

TEST_CASE("SphereCollider aabb") {
    SphereCollider sphere(0.5, GeneralPose3(Quat::identity(), Vec3(1, 2, 3)));
    AABB box = sphere.aabb();

    CHECK_EQ(box.min_point.x, Approx(0.5).epsilon(1e-12));
    CHECK_EQ(box.min_point.y, Approx(1.5).epsilon(1e-12));
    CHECK_EQ(box.min_point.z, Approx(2.5).epsilon(1e-12));
    CHECK_EQ(box.max_point.x, Approx(1.5).epsilon(1e-12));
    CHECK_EQ(box.max_point.y, Approx(2.5).epsilon(1e-12));
    CHECK_EQ(box.max_point.z, Approx(3.5).epsilon(1e-12));
}

TEST_CASE("BoxCollider aabb identity") {
    BoxCollider box(Vec3(1, 2, 3)); // half_size, at origin
    AABB aabb = box.aabb();

    CHECK_EQ(aabb.min_point.x, Approx(-1.0).epsilon(1e-12));
    CHECK_EQ(aabb.min_point.y, Approx(-2.0).epsilon(1e-12));
    CHECK_EQ(aabb.min_point.z, Approx(-3.0).epsilon(1e-12));
    CHECK_EQ(aabb.max_point.x, Approx(1.0).epsilon(1e-12));
    CHECK_EQ(aabb.max_point.y, Approx(2.0).epsilon(1e-12));
    CHECK_EQ(aabb.max_point.z, Approx(3.0).epsilon(1e-12));
}

TEST_CASE("CapsuleCollider aabb") {
    CapsuleCollider capsule(1.0,
                            0.5); // half_height=1, radius=0.5, axis along Z
    AABB aabb = capsule.aabb();

    CHECK_EQ(aabb.min_point.x, Approx(-0.5).epsilon(1e-12));
    CHECK_EQ(aabb.min_point.y, Approx(-0.5).epsilon(1e-12));
    CHECK_EQ(aabb.min_point.z, Approx(-1.5).epsilon(1e-12));
    CHECK_EQ(aabb.max_point.x, Approx(0.5).epsilon(1e-12));
    CHECK_EQ(aabb.max_point.y, Approx(0.5).epsilon(1e-12));
    CHECK_EQ(aabb.max_point.z, Approx(1.5).epsilon(1e-12));
}

TEST_CASE("C contact snapshots belong to one world and expire with its scene") {
    tc_scene_ext_registry_init();
    termin_collision_runtime_init();
    auto first = tc_scene_new_named("First");
    auto second = tc_scene_new_named("Second");
    auto* a = CollisionWorld::from_scene(first);
    auto* b = CollisionWorld::from_scene(second);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    SphereCollider left(1.0);
    SphereCollider right(1.0, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));
    a->add(&left);
    a->add(&right);
    b->add(&left);

    size_t count = 0;
    auto* pair = tc_scene_detect_collisions(first, &count);
    REQUIRE(pair != nullptr);
    CHECK_EQ(count, 1u);
    CHECK_EQ(tc_scene_collision_count(second), 0u);
    CHECK(tc_scene_get_collision(second, 0) == nullptr);
    CHECK_EQ(tc_scene_has_collisions(second), 0);
    CHECK_EQ(tc_scene_collision_count(first), 1u);
    REQUIRE(tc_scene_get_collision(first, 0) == pair);
    CHECK(tc_scene_get_collision(first, count) == nullptr);
    CHECK_EQ(pair[0].point_count, 1);
    CHECK_EQ(pair[0].points[0].penetration, Approx(-0.5));
    CHECK_EQ(pair[0].points[0].position[0], Approx(0.75));
    CHECK(!tc_entity_id_valid(pair[0].entity_a));

    b->add(&right);
    tc_contact_manifold* other = nullptr;
    CHECK_EQ(tc_collision_world_detect_contacts(b, &other), 1u);
    REQUIRE(other != nullptr);
    CHECK(other != pair);
    CHECK(tc_scene_get_collision(second, 0) == other);
    CHECK(!tc_entity_id_valid(other[0].entity_b));

    tc_scene_free(first);
    auto replacement = tc_scene_new_named("Replacement");
    CHECK_EQ(replacement.index, first.index);
    CHECK(!tc_scene_handle_eq(first, replacement));
    CHECK_EQ(tc_scene_collision_count(first), 0u);
    CHECK(tc_scene_get_collision(first, 0) == nullptr);
    CHECK_EQ(tc_scene_collision_count(replacement), 0u);
    CHECK_EQ(tc_scene_has_collisions(replacement), 0);
    CHECK(tc_scene_get_collision(second, 0) == other);
    CHECK_EQ(tc_scene_collision_count(second), 1u);

    b->remove(&right);
    CHECK_EQ(tc_scene_collision_count(second), 1u);
    CHECK_EQ(tc_scene_has_collisions(second), 0);
    CHECK_EQ(tc_scene_collision_count(second), 0u);
    tc_scene_free(replacement);
    tc_scene_free(second);
    termin_collision_runtime_shutdown();
    tc_scene_ext_registry_shutdown();
}
