#include <termin/physics_fem/articulation_scene.hpp>
#include <termin/physics_fem/components.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include <components/collider_component.hpp>
#include <components/kinematic_unit_component.hpp>
#include <termin/robotics/articulation3d.hpp>
#include <termin/tc_scene.hpp>

namespace termin {

    const FEMWorldModel* FEMPhysicsWorldComponent::initial_model() const noexcept {
        return initialized_ && initial_model_ ? &*initial_model_ : nullptr;
    }

    std::string_view FEMPhysicsWorldComponent::initial_model_diagnostic() const noexcept {
        if (!initialized_) {
            return "physics world is not initialized";
        }
        return model_compilation_diagnostic();
    }

    std::string_view FEMPhysicsWorldComponent::model_compilation_diagnostic() const noexcept {
        if (!initial_model_ && initial_model_diagnostic_.empty()) {
            return "world description requires one floating articulation and no independent bodies or joints";
        }
        return initial_model_diagnostic_;
    }

    bool FEMPhysicsWorldComponent::collider_in_world(Entity candidate, const ColliderComponent& collider) const noexcept {
        const std::uint64_t layer = candidate.layer();
        return candidate.enabled() && collider.enabled() && layer < 64 &&
               (collision_layer_mask & (std::uint64_t{1} << layer)) != 0 && owns_entity(candidate);
    }

    FEMPhysicsWorldComponent::ColliderAttachment FEMPhysicsWorldComponent::collider_attachment(Entity candidate) noexcept {
        ColliderAttachment result;
        for (Entity ancestor = candidate; ancestor.valid() && (result.body == nullptr || result.unit == nullptr);
             ancestor = ancestor.parent()) {
            if (result.body == nullptr) {
                result.body = ancestor.get_component<FEMRigidBodyComponent>();
            }
            if (result.unit == nullptr) {
                result.unit = ancestor.get_component<KinematicUnitComponent>();
            }
        }
        return result;
    }

    void FEMPhysicsWorldComponent::capture_initial_model(const FEMArticulationSceneCompilation& compiled,
                                                         const robotics::Articulation3D& articulation,
                                                         const std::vector<FEMWorldActuatorModel>& actuators,
                                                         std::size_t discovered_body_count) {
        if (articulations_.size() != 1 || !fixed_joints_.empty() || !revolute_joints_.empty() ||
            compiled.base_body == nullptr || !articulation.has_floating_base() ||
            discovered_body_count != 1 + compiled.bindings.size()) {
            return;
        }

        FEMWorldModel model{
            .base_entity_id = compiled.base_entity.runtime_id(),
            .gravity = gravity,
            .contact_friction_coefficient = contact_friction_coefficient,
            .adjacent_unit_collision_enabled = adjacent_unit_collision_enabled,
            .floating_base = *articulation.floating_base(),
            .units = articulation.units(),
            .initial_state = articulation.state(),
            .actuators = actuators,
        };
        model.joints.reserve(compiled.bindings.size());
        for (const auto& binding : compiled.bindings) {
            model.joints.push_back({binding.joint_entity.runtime_id(), binding.body_entity.runtime_id(),
                                    binding.coordinate_scale});
        }

        auto reject_collider = [&](Entity candidate, std::string_view reason) {
            const char* name = candidate.name();
            initial_model_diagnostic_ = "collider '" + std::string(name ? name : "unnamed") + "': " + std::string(reason);
        };
        for (Entity candidate : entity().scene().get_all_entities()) {
            const auto* collider = candidate.get_component<ColliderComponent>();
            if (collider == nullptr || !collider_in_world(candidate, *collider)) {
                continue;
            }
            const auto* attached = collider->attached_collider();
            if (attached == nullptr) {
                reject_collider(candidate, "collision geometry is unavailable");
                return;
            }

            const auto [body, unit] = collider_attachment(candidate);
            FEMWorldColliderFrame frame = FEMWorldColliderFrame::World;
            std::size_t unit_index = 0;
            Pose3 frame_world = Pose3::identity();
            if (body != nullptr && !owns_entity(body->entity())) {
                reject_collider(candidate, "body belongs to another physics world");
                return;
            }
            if (body != nullptr && body->enabled()) {
                if (body == compiled.base_body) {
                    frame = FEMWorldColliderFrame::FloatingBase;
                    frame_world = model.floating_base.pose_world;
                } else {
                    const auto binding = std::find_if(compiled.bindings.begin(), compiled.bindings.end(),
                                                      [body](const auto& value) { return value.body == body; });
                    if (binding == compiled.bindings.end()) {
                        reject_collider(candidate, "body is outside the compiled articulation");
                        return;
                    }
                    frame = FEMWorldColliderFrame::ArticulationUnit;
                    unit_index = static_cast<std::size_t>(binding - compiled.bindings.begin());
                    frame_world = articulation.unit_poses_world()[unit_index];
                }
            } else if (unit != nullptr && unit->enabled()) {
                reject_collider(candidate, "kinematic unit has no compiled body attachment");
                return;
            }

            // Use the effective TRS used by Termin's collision queries. The
            // scale is baked into the dimensions, leaving a rigid pose.
            GeneralPose3 shape_world;
            try {
                shape_world = attached->world_transform();
            } catch (const std::runtime_error& error) {
                reject_collider(candidate, error.what());
                return;
            }

            const auto* primitive = attached->collider();
            std::variant<FEMWorldSphere, FEMWorldBox> shape;
            switch (primitive->type()) {
            case colliders::ColliderType::Sphere: {
                const double radius = static_cast<const colliders::SphereCollider&>(*primitive).radius *
                                      shape_world.scale.min_component();
                if (!std::isfinite(radius) || radius <= 0.0) {
                    reject_collider(candidate, "sphere has an invalid effective radius");
                    return;
                }
                shape = FEMWorldSphere{radius};
                break;
            }
            case colliders::ColliderType::Box: {
                const Vec3 half_size = static_cast<const colliders::BoxCollider&>(*primitive)
                                           .half_size.cwise_product(shape_world.scale);
                if (!half_size.is_finite() || half_size.min_component() <= 0.0) {
                    reject_collider(candidate, "box has invalid effective half extents");
                    return;
                }
                shape = FEMWorldBox{half_size};
                break;
            }
            default:
                reject_collider(candidate, "world description currently supports spheres and boxes");
                return;
            }
            const char* name = candidate.name();
            model.colliders.push_back({candidate.runtime_id(), name ? name : "unnamed", frame, unit_index,
                                       frame_world.inverse() * Pose3{shape_world.ang, shape_world.lin}, shape});
        }
        initial_model_ = std::move(model);
    }

} // namespace termin
