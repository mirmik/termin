#include "fem_test_support.hpp"

#include <components/articulation_component.hpp>
#include <components/collider_component.hpp>
#include <components/rotator_component.hpp>
#include <inspect/tc_inspect_component_adapter.h>
#include <inspect/tc_inspect_init.h>
#include <termin/entity/unknown_component.hpp>
#include <termin/physics_fem/components.hpp>
#include <termin_collision/termin_collision.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>

extern "C" {
#include <core/tc_scene_render_mount.h>
}

namespace termin::physics_fem::test {

    void register_test_component_types() {
        static const bool registered = []() {
            tc_inspect_kind_core_init();
            tc_inspect_component_adapter_init();
            tc_scene_ext_registry_init();
            tc_scene_render_mount_extension_init();
            termin_collision_runtime_init();
            termin::register_builtin_scene_component_types();
            termin::ColliderComponent::register_type();
            termin::KinematicUnitComponent::register_type();
            termin::RotatorComponent::register_type();
            termin::ArticulationComponent::register_type();
            termin::FEMRigidBodyComponent::register_type();
            termin::FEMFixedJointComponent::register_type();
            termin::FEMRevoluteJointComponent::register_type();
            termin::FEMArticulationComponent::register_type();
            termin::FEMArticulationMotorComponent::register_type();
            termin::FEMJointLimitComponent::register_type();
            termin::FEMJointServoComponent::register_type();
            termin::FEMPhysicsWorldComponent::register_type();
            return true;
        }();
        (void)registered;
    }

    termin::ColliderComponent*
    add_sphere_collider(termin::Entity parent, const char* name, termin::Vec3 local_position) {
        using namespace termin;

        Entity collider_entity = parent.create_child(name);
        collider_entity.transform().set_local_position(local_position);
        auto* collider = new ColliderComponent();
        collider->collider_type = "Sphere";
        collider->box_size = {1.0, 1.0, 1.0};
        collider_entity.add_component(collider);
        return collider;
    }

} // namespace termin::physics_fem::test
