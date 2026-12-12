#include "termin/collision/collision_world.hpp"

#include <algorithm>
#include <limits>
#include <tcbase/tc_log.h>

namespace termin::collision {

    CollisionWorld* CollisionWorld::from_scene(tc_scene_handle scene) {
        return static_cast<CollisionWorld*>(tc_collision_world_ensure_scene(scene));
    }

    void CollisionWorld::set_scene(tc_scene_handle scene) {
        if (!tc_scene_handle_eq(scene_, scene))
            c_contacts_.clear();
        scene_ = scene;
    }

    void CollisionWorld::add(Collider* collider) {
        if (!collider || contains(collider))
            return;
        colliders_.push_back(collider);
        bvh_.insert(collider, collider->aabb());
    }

    void CollisionWorld::remove(Collider* collider) {
        if (!collider)
            return;
        auto it = std::find(colliders_.begin(), colliders_.end(), collider);
        if (it == colliders_.end())
            return;
        bvh_.remove(collider);
        colliders_.erase(it);
    }

    void CollisionWorld::update_pose(Collider* collider) {
        if (!collider || !bvh_.has_collider(collider))
            return;
        bvh_.update(collider, collider->aabb());
    }

    void CollisionWorld::update_all() {
        for (auto* collider : colliders_)
            bvh_.update(collider, collider->aabb());
    }

    void CollisionWorld::prepare_query(uint64_t layer_mask, const std::unordered_set<const Collider*>* excluded) const {
        if (!tc_scene_alive(scene_) || tc_scene_is_active(scene_))
            return;

        struct Query {
            tc_entity_pool* pool;
            uint64_t layer_mask;
            tc_component_cap_id capability;
            const std::unordered_set<const Collider*>* excluded;
        } query{tc_scene_entity_pool(scene_), layer_mask, tc_collision_shape_source_capability(), excluded};

        tc_scene_foreach_with_capability(scene_, query.capability, [](tc_component* component, void* data) {
            const auto& query = *static_cast<const Query*>(data);
            if (query.layer_mask != ~uint64_t{0}) {
                uint64_t layer = tc_entity_pool_layer(query.pool, component->owner.id);
                if (layer >= 64 || !(query.layer_mask & (uint64_t{1} << layer)))
                    return true;
            }
            auto* source = static_cast<tc_collision_shape_source*>(
                tc_component_get_capability(component, query.capability));
            if (!source || !source->prepare) {
                tc_log_error("[CollisionWorld] Collision shape source has no prepare callback");
                return true;
            }
            // Lazy preparation can itself evaluate bounds. Exclude suspended
            // bodies before attempting to project a rejected transform.
            if (query.excluded && source->get_attached_collider) {
                const auto* shape =
                    static_cast<const colliders::AttachedCollider*>(source->get_attached_collider(component));
                if (query.excluded->contains(shape))
                    return true;
            }
            source->prepare(component);
            return true;
        }, &query, TC_SCENE_FILTER_NONE);
    }

    bool CollisionWorld::contains(Collider* collider) const {
        return std::find(colliders_.begin(), colliders_.end(), collider) != colliders_.end();
    }

    size_t CollisionWorld::size() const {
        prepare_query();
        return colliders_.size();
    }

    void CollisionWorld::set_broad_phase_mode(BroadPhaseMode mode) {
        broad_phase_mode_ = mode;
    }

    BroadPhaseMode CollisionWorld::broad_phase_mode() const {
        return broad_phase_mode_;
    }

    std::vector<ContactPatch> CollisionWorld::detect_contacts() {
        return detect_contacts_excluding({});
    }

    std::vector<ContactPatch>
    CollisionWorld::detect_contacts_excluding(const std::unordered_set<const Collider*>& excluded) {
        prepare_query(~uint64_t{0}, excluded.empty() ? nullptr : &excluded);
        diagnostics_.clear();
        std::vector<ContactPatch> patches;
        if (broad_phase_mode_ == BroadPhaseMode::Naive) {
            for (size_t i = 0; i < colliders_.size(); ++i) {
                for (size_t j = i + 1; j < colliders_.size(); ++j) {
                    Collider* a = colliders_[i];
                    Collider* b = colliders_[j];
                    if (excluded.contains(a) || excluded.contains(b))
                        continue;
                    if (a->aabb().intersects(b->aabb()))
                        test_contact_pair(a, b, patches);
                }
            }
        } else {
            bvh_.query_pairs_if([&](const Collider* shape) { return !excluded.contains(shape); },
                                [&](Collider* a, Collider* b) { test_contact_pair(a, b, patches); });
        }
        return patches;
    }

    const std::vector<CollisionDiagnostic>& CollisionWorld::diagnostics() const {
        return diagnostics_;
    }

    void CollisionWorld::test_contact_pair(Collider* a, Collider* b, std::vector<ContactPatch>& patches) {
        ColliderHit hit = a->closest_to_collider(*b);
        if (!hit.colliding())
            return;
        ContactPatch patch;
        patch.collider_a = a;
        patch.collider_b = b;
        patch.normal_world = hit.normal;
        if (a->type() == colliders::ColliderType::Box && b->type() == colliders::ColliderType::Box) {
            generate_box_box_contacts(a, b, hit, patch);
        } else {
            ContactCandidate point;
            point.point_on_a_world = hit.point_on_a;
            point.point_on_b_world = hit.point_on_b;
            point.signed_gap = hit.distance;
            patch.points.push_back(point);
        }
        std::optional<ContactPatch> reduced = reduce_contact_patch(patch);
        if (!reduced) {
            diagnostics_.push_back({CollisionDiagnosticCode::InvalidContactNormal, a, b, hit.normal});
            tc_log_error("[CollisionWorld] rejected contact pair with invalid normal "
                         "(%g, %g, %g); collider_a=%p collider_b=%p",
                         hit.normal.x,
                         hit.normal.y,
                         hit.normal.z,
                         static_cast<void*>(a),
                         static_cast<void*>(b));
            return;
        }
        patches.push_back(std::move(*reduced));
    }

    double CollisionWorld::ClipPlane::signed_distance(const Vec3& p) const {
        return normal.dot(p) + distance;
    }

    std::array<Vec3, 4> CollisionWorld::get_face_vertices(const Vec3& center,
                                                          const std::array<Vec3, 3>& axes,
                                                          const Vec3& half_size,
                                                          int face_index) {
        std::array<Vec3, 4> verts;
        double hx = half_size.x, hy = half_size.y, hz = half_size.z;
        Vec3 ax = axes[0], ay = axes[1], az = axes[2];
        switch (face_index) {
        case 0:
            verts[0] = center + ax * hx - ay * hy - az * hz;
            verts[1] = center + ax * hx + ay * hy - az * hz;
            verts[2] = center + ax * hx + ay * hy + az * hz;
            verts[3] = center + ax * hx - ay * hy + az * hz;
            break;
        case 1:
            verts[0] = center - ax * hx + ay * hy - az * hz;
            verts[1] = center - ax * hx - ay * hy - az * hz;
            verts[2] = center - ax * hx - ay * hy + az * hz;
            verts[3] = center - ax * hx + ay * hy + az * hz;
            break;
        case 2:
            verts[0] = center + ax * hx + ay * hy - az * hz;
            verts[1] = center - ax * hx + ay * hy - az * hz;
            verts[2] = center - ax * hx + ay * hy + az * hz;
            verts[3] = center + ax * hx + ay * hy + az * hz;
            break;
        case 3:
            verts[0] = center - ax * hx - ay * hy - az * hz;
            verts[1] = center + ax * hx - ay * hy - az * hz;
            verts[2] = center + ax * hx - ay * hy + az * hz;
            verts[3] = center - ax * hx - ay * hy + az * hz;
            break;
        case 4:
            verts[0] = center - ax * hx - ay * hy + az * hz;
            verts[1] = center + ax * hx - ay * hy + az * hz;
            verts[2] = center + ax * hx + ay * hy + az * hz;
            verts[3] = center - ax * hx + ay * hy + az * hz;
            break;
        case 5:
            verts[0] = center - ax * hx + ay * hy - az * hz;
            verts[1] = center + ax * hx + ay * hy - az * hz;
            verts[2] = center + ax * hx - ay * hy - az * hz;
            verts[3] = center - ax * hx - ay * hy - az * hz;
            break;
        }
        return verts;
    }

    Vec3 CollisionWorld::get_face_normal(const std::array<Vec3, 3>& axes, int face_index) {
        switch (face_index) {
        case 0:
            return axes[0];
        case 1:
            return axes[0] * (-1.0);
        case 2:
            return axes[1];
        case 3:
            return axes[1] * (-1.0);
        case 4:
            return axes[2];
        case 5:
            return axes[2] * (-1.0);
        }
        return Vec3(0, 0, 1);
    }

    int CollisionWorld::find_reference_face(const std::array<Vec3, 3>& axes, const Vec3& direction) {
        int best_face = 0;
        double best_dot = -std::numeric_limits<double>::infinity();
        for (int i = 0; i < 6; ++i) {
            double d = get_face_normal(axes, i).dot(direction);
            if (d > best_dot) {
                best_dot = d;
                best_face = i;
            }
        }
        return best_face;
    }

    int CollisionWorld::find_incident_face(const std::array<Vec3, 3>& axes, const Vec3& direction) {
        int best_face = 0;
        double best_dot = std::numeric_limits<double>::infinity();
        for (int i = 0; i < 6; ++i) {
            double d = get_face_normal(axes, i).dot(direction);
            if (d < best_dot) {
                best_dot = d;
                best_face = i;
            }
        }
        return best_face;
    }

    std::array<CollisionWorld::ClipPlane, 4> CollisionWorld::build_clip_planes(const std::array<Vec3, 4>& face_verts,
                                                                               const Vec3& face_normal) {
        std::array<ClipPlane, 4> planes;
        for (int i = 0; i < 4; ++i) {
            Vec3 v0 = face_verts[i];
            Vec3 edge = face_verts[(i + 1) % 4] - v0;
            Vec3 plane_normal = edge.cross(face_normal).normalized();
            planes[i].normal = plane_normal;
            planes[i].distance = -plane_normal.dot(v0);
        }
        return planes;
    }

    Vec3 CollisionWorld::intersect_edge_plane(const Vec3& a, const Vec3& b, const ClipPlane& plane) {
        double da = plane.signed_distance(a);
        double db = plane.signed_distance(b);
        return a + (b - a) * (da / (da - db));
    }

    std::vector<Vec3> CollisionWorld::sutherland_hodgman_clip(const std::array<Vec3, 4>& subject,
                                                              const std::array<ClipPlane, 4>& clip_planes) {
        std::vector<Vec3> output(subject.begin(), subject.end());
        for (const auto& plane : clip_planes) {
            if (output.empty())
                break;
            std::vector<Vec3> input = std::move(output);
            output.clear();
            for (size_t i = 0; i < input.size(); ++i) {
                const Vec3& a = input[i];
                const Vec3& b = input[(i + 1) % input.size()];
                double da = plane.signed_distance(a), db = plane.signed_distance(b);
                bool a_inside = da <= 0, b_inside = db <= 0;
                if (a_inside && b_inside)
                    output.push_back(b);
                else if (a_inside && !b_inside)
                    output.push_back(intersect_edge_plane(a, b, plane));
                else if (!a_inside && b_inside) {
                    output.push_back(intersect_edge_plane(a, b, plane));
                    output.push_back(b);
                }
            }
        }
        return output;
    }

    void
    CollisionWorld::generate_box_box_contacts(Collider* a, Collider* b, const ColliderHit& hit, ContactPatch& patch) {
        const colliders::BoxCollider* box_a = nullptr;
        const colliders::BoxCollider* box_b = nullptr;
        GeneralPose3 transform_a, transform_b;
        if (auto* attached_a = dynamic_cast<colliders::AttachedCollider*>(a)) {
            box_a = dynamic_cast<const colliders::BoxCollider*>(attached_a->collider());
            transform_a = attached_a->world_transform();
        } else {
            box_a = dynamic_cast<const colliders::BoxCollider*>(a);
            if (box_a)
                transform_a = box_a->transform;
        }
        if (auto* attached_b = dynamic_cast<colliders::AttachedCollider*>(b)) {
            box_b = dynamic_cast<const colliders::BoxCollider*>(attached_b->collider());
            transform_b = attached_b->world_transform();
        } else {
            box_b = dynamic_cast<const colliders::BoxCollider*>(b);
            if (box_b)
                transform_b = box_b->transform;
        }
        auto add_fallback = [&]() {
            ContactCandidate point;
            point.point_on_a_world = hit.point_on_a;
            point.point_on_b_world = hit.point_on_b;
            point.signed_gap = hit.distance;
            patch.points.push_back(point);
        };
        if (!box_a || !box_b) {
            add_fallback();
            return;
        }
        colliders::BoxCollider world_box_a(box_a->half_size, transform_a);
        colliders::BoxCollider world_box_b(box_b->half_size, transform_b);
        Vec3 center_a = world_box_a.center(), center_b = world_box_b.center();
        auto axes_a = world_box_a.get_axes_world(), axes_b = world_box_b.get_axes_world();
        Vec3 half_a = world_box_a.effective_half_size(), half_b = world_box_b.effective_half_size();
        Vec3 normal = hit.normal;
        int ref_face_idx = find_reference_face(axes_a, normal);
        Vec3 ref_normal = get_face_normal(axes_a, ref_face_idx);
        int inc_face_idx = find_incident_face(axes_b, ref_normal);
        auto ref_verts = get_face_vertices(center_a, axes_a, half_a, ref_face_idx);
        auto inc_verts = get_face_vertices(center_b, axes_b, half_b, inc_face_idx);
        auto clip_planes = build_clip_planes(ref_verts, ref_normal);
        auto clipped = sutherland_hodgman_clip(inc_verts, clip_planes);
        ClipPlane ref_plane{ref_normal, -ref_normal.dot(ref_verts[0])};
        for (std::size_t clipped_index = 0; clipped_index < clipped.size(); ++clipped_index) {
            const Vec3& p = clipped[clipped_index];
            double depth = ref_plane.signed_distance(p);
            if (depth < 0) {
                ContactCandidate candidate;
                candidate.point_on_b_world = p;
                candidate.point_on_a_world = p - hit.normal * depth;
                candidate.signed_gap = depth;
                candidate.features.feature_a = static_cast<uint32_t>(ref_face_idx);
                candidate.features.feature_b =
                    (static_cast<uint32_t>(inc_face_idx) << 16U) | static_cast<uint32_t>(clipped_index);
                patch.points.push_back(candidate);
            }
        }
        if (patch.points.empty())
            add_fallback();
    }

    std::vector<Collider*> CollisionWorld::query_aabb(const AABB& aabb) const {
        prepare_query();
        std::vector<Collider*> result;
        bvh_.query_aabb(aabb, [&](Collider* c) { result.push_back(c); });
        return result;
    }

    std::vector<RayHit> CollisionWorld::raycast(const Ray3& ray) const {
        return raycast(ray, RaycastQuery{});
    }

    std::vector<RayHit> CollisionWorld::raycast(const Ray3& ray, const RaycastQuery& query) const {
        prepare_query(query.layer_mask);
        std::vector<RayHit> hits;
        bvh_.query_ray(ray, [&](Collider* collider, double, double) {
            if (!accepts_raycast_collider(collider, query))
                return;
            colliders::RayHit collider_hit = collider->closest_to_ray(ray);
            if (!collider_hit.hit())
                return;
            RayHit hit;
            hit.collider = collider;
            hit.point = collider_hit.point_on_ray;
            hit.normal = collider_hit.normal;
            hit.distance = (hit.point - ray.origin).norm();
            hits.push_back(hit);
        });
        std::sort(hits.begin(), hits.end(), [](const RayHit& a, const RayHit& b) { return a.distance < b.distance; });
        return hits;
    }

    RayHit CollisionWorld::raycast_closest(const Ray3& ray) const {
        return raycast_closest(ray, RaycastQuery{});
    }

    RayHit CollisionWorld::raycast_closest(const Ray3& ray, const RaycastQuery& query) const {
        auto hits = raycast(ray, query);
        return hits.empty() ? RayHit{} : hits[0];
    }

    const BVH& CollisionWorld::bvh() const {
        prepare_query();
        return bvh_;
    }
    const std::vector<Collider*>& CollisionWorld::colliders() const {
        prepare_query();
        return colliders_;
    }

    bool CollisionWorld::accepts_raycast_collider(Collider* collider, const RaycastQuery& query) const {
        if (query.layer_mask == ~uint64_t{0} || !tc_scene_handle_valid(scene_))
            return true;
        auto* attached = dynamic_cast<colliders::AttachedCollider*>(collider);
        if (!attached)
            return true;
        tc_entity_id entity_id = attached->owner_entity_id();
        if (!tc_entity_id_valid(entity_id))
            return true;
        tc_entity_pool* pool = tc_scene_entity_pool(scene_);
        if (!pool)
            return true;
        uint64_t layer = tc_entity_pool_layer(pool, entity_id);
        if (layer >= 64)
            return false;
        return (query.layer_mask & (uint64_t{1} << layer)) != 0;
    }

} // namespace termin::collision
