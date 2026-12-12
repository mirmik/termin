#pragma once

#include "core/tc_scene.h"
#include <memory>
#include <string>
#include <termin/colliders/colliders.hpp>
#include <termin/collision/collision_world.hpp>
#include <termin/entity/component.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/entity/entity.hpp>
#include <termin/geom/general_transform3.hpp>
#include <termin/geom/vec3.hpp>
#include <termin/render/render_lifecycle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

extern "C" {
#include "tc_types.h"
#include <tgfx/resources/tc_mesh.h>
}

namespace termin {

    // ColliderComponent - attaches a collider primitive to an entity.
    // The collider follows the entity's transform via AttachedCollider.
    //
    // Size is determined by entity scale:
    // - Box: box_size * entity.scale (non-uniform)
    // - Sphere: unit sphere scaled by min(scale.x, scale.y, scale.z)
    // - Capsule: height scaled by scale.z, radius by min(scale.x, scale.y)
    class ENTITY_API ColliderComponent : public CxxComponent, public RenderLifecycle {
    public:
        // Collider type: "Box", "Sphere", "Capsule", "ConvexHull"
        std::string collider_type = "Box";

        // Box size in local coordinates (multiplied by entity scale)
        Vec3 box_size = {1.0, 1.0, 1.0};

        // Collider offset (local space, relative to entity origin)
        bool collider_offset_enabled = false;
        Vec3 collider_offset_position = {0, 0, 0};
        Vec3 collider_offset_euler = {0, 0, 0}; // Euler degrees (XYZ)

        // Source mesh for ConvexHull collider
        // "Field" uses convex_hull_mesh. "MeshComponent" uses the sibling MeshComponent mesh.
        std::string convex_hull_mesh_source = "Field";
        TcMesh convex_hull_mesh;

    private:
        struct SceneGeometry {
            std::unique_ptr<colliders::ColliderPrimitive> primitive;
            // AttachedCollider borrows both the primitive and the transform.
            GeneralTransform3 transform;
            std::unique_ptr<colliders::AttachedCollider> attached;
            tc_scene_handle scene = TC_SCENE_HANDLE_INVALID;
            tc_event_subscription mesh_changed_subscription = {0};
            tc_event_subscription structure_changed_subscription = {0};
            uint64_t revision = 0;
            uint32_t bvh_transform_revision = 0;
            std::string last_reported_error;
        };
        mutable SceneGeometry _geometry;

    public:
        // Inspect fields are registered from register_type().
        // Note: collider_type is registered manually with choices.
        // Sphere and Capsule sizes are determined by entity scale (no separate fields)

        ColliderComponent();
        ~ColliderComponent() override;

        static void register_type();

        // Lifecycle
        void start() override;
        void on_added() override;
        void on_removed() override;
        void on_scene_active() override;
        void on_scene_inactive() override;
        void prepare_render(const RenderPrepareContext& context) override;

        // Accessors
        colliders::ColliderPrimitive* collider() const {
            _ensure_collider(false);
            return _geometry.primitive.get();
        }
        colliders::AttachedCollider* attached_collider() const {
            _ensure_collider(false);
            return _geometry.attached.get();
        }
        uint64_t collider_revision() const {
            return _geometry.revision;
        }

        // Release motion published by a simulation without recreating detached geometry.
        void reset_motion();

        // Rebuild collider after type or parameter change
        void rebuild_collider();

        // Set collider type and rebuild
        void set_collider_type(const std::string& type);

        // Set box size (full size, not half-size)
        void set_box_size(const Vec3& size);
        Vec3 get_box_size() const {
            return box_size;
        }
        void set_convex_hull_mesh_source(const std::string& source);
        void set_convex_hull_mesh(const TcMesh& mesh);
        void set_collider_offset_enabled(bool value);
        void set_collider_offset_position(const Vec3& value);
        void set_collider_offset_euler(const Vec3& value);

    private:
        bool _uses_mesh_component_mesh() const;

        void _rebuild_collider(bool report_failure) const;
        void _ensure_collider(bool report_failure) const;
        void _prepare_query();
        void _invalidate_collider(bool report_failure);
        void _discard_collider() const;
        void _release_scene_geometry();
        void _report_build_failure_once(const std::string& message) const;
        void _subscribe_to_scene_events() const;
        void _unsubscribe_from_scene_events() const;
        void _handle_mesh_component_changed(const tc_event* event);
        void _handle_scene_structure_changed(const tc_event* event);
        static void _mesh_component_changed_callback(const tc_event* event, void* user_data);
        static void _scene_structure_changed_callback(const tc_event* event, void* user_data);

        // Create collider primitive based on current type and parameters
        std::unique_ptr<colliders::ColliderPrimitive> _create_collider(std::string& failure_reason) const;

        // Get collision world from scene
        collision::CollisionWorld* _get_collision_world() const;

        // Remove attached collider from collision world
        void _remove_from_collision_world() const;

        // Add attached collider to collision world
        void _add_to_collision_world() const;
    };

} // namespace termin
