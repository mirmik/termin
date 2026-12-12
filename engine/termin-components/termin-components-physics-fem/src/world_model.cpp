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
            return "world description requires floating articulation bases";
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

    void FEMPhysicsWorldComponent::capture_initial_model() {
        FEMWorldModel model{
            .gravity = gravity,
            .contact_friction_coefficient = contact_friction_coefficient,
            .adjacent_unit_collision_enabled = adjacent_unit_collision_enabled,
        };
        for (const auto* component : articulations_) {
            const auto& articulation = *component->articulation_;
            if (component->base_body_ == nullptr || !articulation.has_floating_base()) {
                return;
            }

            physics_world::ArticulationModel robot{
                .base_entity_id = component->base_body_->entity().runtime_id(),
                .floating_base = *articulation.floating_base(),
                .units = articulation.units(),
                .initial_state = articulation.state(),
            };
            robot.joints.reserve(component->joint_entities_.size());
            for (std::size_t index = 0; index < component->joint_entities_.size(); ++index) {
                const auto* body = component->bodies_[index];
                robot.joints.push_back({component->joint_entities_[index].runtime_id(),
                                        body ? body->entity().runtime_id() : 0,
                                        component->joint_coordinate_scales_[index]});
            }
            robot.actuators.reserve(component->motors_.size());
            for (const auto* motor : component->motors_) {
                robot.actuators.push_back({motor->joint_index_, motor->maximum_effort,
                                           component->joint_entities_[motor->joint_index_].name()});
            }
            model.articulations.push_back(std::move(robot));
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
            std::size_t articulation_index = 0;
            std::size_t frame_index = 0;
            Pose3 frame_world = Pose3::identity();
            if (body != nullptr && !owns_entity(body->entity())) {
                reject_collider(candidate, "body belongs to another physics world");
                return;
            }
            if (body != nullptr && body->enabled()) {
                if (body->articulation_ != nullptr) {
                    const auto owner = std::find_if(articulations_.begin(), articulations_.end(),
                        [body](const auto* robot) { return robot->articulation() == body->articulation_; });
                    if (owner == articulations_.end()) {
                        reject_collider(candidate, "articulation is not registered in this world");
                        return;
                    }
                    articulation_index = static_cast<std::size_t>(owner - articulations_.begin());
                    if (body == (*owner)->base_body_) {
                        frame = FEMWorldColliderFrame::FloatingBase;
                        frame_world = model.articulations[articulation_index].floating_base.pose_world;
                    } else {
                        frame = FEMWorldColliderFrame::ArticulationUnit;
                        frame_index = body->articulation_unit_index_;
                        frame_world = body->articulation_->unit_poses_world()[frame_index];
                    }
                } else {
                    const auto binding = std::find(bodies_.begin(), bodies_.end(), body);
                    const auto pose = body->entity().transform().try_rigid_pose();
                    if (binding == bodies_.end() || !pose) {
                        reject_collider(candidate, "independent body has no registered rigid pose");
                        return;
                    }
                    frame = FEMWorldColliderFrame::IndependentBody;
                    frame_index = static_cast<std::size_t>(binding - bodies_.begin());
                    frame_world = *pose;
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
            model.colliders.push_back({candidate.runtime_id(), name ? name : "unnamed", frame, frame_index, articulation_index,
                                       frame_world.inverse() * Pose3{shape_world.ang, shape_world.lin}, shape});
        }
        initial_model_ = std::move(model);
    }

} // namespace termin
