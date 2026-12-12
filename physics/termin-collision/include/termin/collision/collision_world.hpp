#pragma once

#include "bvh.hpp"
#include "contact_patch.hpp"
#include "core/tc_entity_pool.h"
#include "core/tc_scene.h"
#include "physics/tc_collision.h"
#include "physics/tc_collision_world.h"
#include "termin/colliders/attached_collider.hpp"
#include "termin/colliders/colliders.hpp"
#include "termin_collision/termin_collision.h"
#include <array>
#include <span>
#include <unordered_set>
#include <vector>

namespace termin {
    namespace collision {

        using colliders::Collider;

        struct RaycastQuery {
            uint64_t layer_mask = ~uint64_t{0};
        };

        enum class BroadPhaseMode {
            BVH = 0,
            Naive = 1,
        };

        enum class CollisionDiagnosticCode {
            InvalidContactNormal,
        };

        struct CollisionDiagnostic {
            CollisionDiagnosticCode code = CollisionDiagnosticCode::InvalidContactNormal;
            Collider* collider_a = nullptr;
            Collider* collider_b = nullptr;
            Vec3 normal_world = Vec3::zero();
        };

        class TERMIN_COLLISION_API CollisionWorld {
        private:
            BVH bvh_;
            BroadPhaseMode broad_phase_mode_ = BroadPhaseMode::BVH;
            tc_scene_handle scene_ = TC_SCENE_HANDLE_INVALID;
            std::vector<Collider*> colliders_;
            std::vector<CollisionDiagnostic> diagnostics_;
            std::vector<tc_contact_manifold> c_contacts_;

        public:
            CollisionWorld() = default;

            static CollisionWorld* from_scene(tc_scene_handle scene);
            void set_scene(tc_scene_handle scene);
            void add(Collider* collider);
            void remove(Collider* collider);
            void update_pose(Collider* collider);
            void update_all();
            bool contains(Collider* collider) const;
            size_t size() const;
            void set_broad_phase_mode(BroadPhaseMode mode);
            BroadPhaseMode broad_phase_mode() const;
            std::vector<ContactPatch> detect_contacts();
            // The caller can suspend solver participation without hiding scene
            // shapes from raycasts or other consumers of this collision world.
            std::vector<ContactPatch> detect_contacts_excluding(const std::unordered_set<const Collider*>& excluded);

            // C queries share a per-world snapshot. Native geometric queries
            // do not touch it, and reading the snapshot never runs detection.
            std::span<tc_contact_manifold> detect_contacts_c();
            std::span<tc_contact_manifold> last_contacts_c() {
                return c_contacts_;
            }
            const std::vector<CollisionDiagnostic>& diagnostics() const;

        private:
            void prepare_query(uint64_t layer_mask = ~uint64_t{0},
                               const std::unordered_set<const Collider*>* excluded = nullptr) const;
            void test_contact_pair(Collider* a, Collider* b, std::vector<ContactPatch>& patches);

            struct ClipVertex {
                Vec3 position;
            };
            struct ClipPlane {
                Vec3 normal;
                double distance;
                double signed_distance(const Vec3& p) const;
            };

            static std::array<Vec3, 4> get_face_vertices(const Vec3& center,
                                                         const std::array<Vec3, 3>& axes,
                                                         const Vec3& half_size,
                                                         int face_index);
            static Vec3 get_face_normal(const std::array<Vec3, 3>& axes, int face_index);
            static int find_reference_face(const std::array<Vec3, 3>& axes, const Vec3& direction);
            static int find_incident_face(const std::array<Vec3, 3>& axes, const Vec3& direction);
            static std::array<ClipPlane, 4> build_clip_planes(const std::array<Vec3, 4>& face_verts,
                                                              const Vec3& face_normal);
            static Vec3 intersect_edge_plane(const Vec3& a, const Vec3& b, const ClipPlane& plane);
            static std::vector<Vec3> sutherland_hodgman_clip(const std::array<Vec3, 4>& subject,
                                                             const std::array<ClipPlane, 4>& clip_planes);
            void generate_box_box_contacts(Collider* a, Collider* b, const ColliderHit& hit, ContactPatch& patch);

        public:
            std::vector<Collider*> query_aabb(const AABB& aabb) const;
            std::vector<RayHit> raycast(const Ray3& ray) const;
            std::vector<RayHit> raycast(const Ray3& ray, const RaycastQuery& query) const;
            RayHit raycast_closest(const Ray3& ray) const;
            RayHit raycast_closest(const Ray3& ray, const RaycastQuery& query) const;
            const BVH& bvh() const;
            const std::vector<Collider*>& colliders() const;

        private:
            bool accepts_raycast_collider(Collider* collider, const RaycastQuery& query) const;
        };

    } // namespace collision
} // namespace termin
