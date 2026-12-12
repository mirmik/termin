#include <termin/physics_fem/components.hpp>

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <components/collider_component.hpp>
#include <components/kinematic_unit_component.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/collision/collision_world.hpp>
#include <termin/tc_scene.hpp>
#include <termin/robotics/articulation3d.hpp>

namespace termin {
    namespace {
        std::uint64_t nonzero_key(std::uint64_t key) noexcept {
            return key != 0 ? key : 0x9e3779b97f4a7c15ULL;
        }

        std::uint64_t combine_key(std::uint64_t seed, std::uint64_t value) noexcept {
            return nonzero_key(seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U)));
        }
    } // namespace

    struct FEMPhysicsWorldComponent::ContactRefreshState {
        enum class EndpointKind {
            Ignored,
            Static,
            RigidBody,
            ArticulationBase,
            ArticulationUnit,
        };

        struct EndpointOwner {
            EndpointKind kind = EndpointKind::Ignored;
            // Scene-local entity identity keeps contact row ordering stable
            // across allocator layouts while remaining persistent per entity.
            std::uint64_t stable_id = 0;
            physics_world::BodyId body;
            physics_world::ArticulationId articulation;
            const robotics::Articulation3D* kinematics = nullptr;
            std::size_t unit_index = 0;
        };

        struct ArticulationBinding {
            physics_world::ArticulationId articulation;
            const robotics::Articulation3D* kinematics = nullptr;
            std::size_t unit_index = 0;
            bool base = false;
        };

        using EndpointMap = std::unordered_map<colliders::Collider*, EndpointOwner>;

        explicit ContactRefreshState(bool allow_adjacent_unit_collision, double friction_coefficient)
            : allow_adjacent_unit_collision(allow_adjacent_unit_collision),
              friction_coefficient(friction_coefficient) {}

        [[nodiscard]] bool accepts_pair(const EndpointOwner& a, const EndpointOwner& b) const {
            if (a.kind == EndpointKind::Ignored || b.kind == EndpointKind::Ignored) {
                return false;
            }
            if (a.kind == EndpointKind::Static && b.kind == EndpointKind::Static) {
                return false;
            }
            return !is_same_dynamic_endpoint(a, b) && !are_adjacent_articulation_units(a, b) &&
                   !are_connected_maximal_bodies(a, b);
        }

        void collect_live_groups() {
            std::vector<const EndpointOwner*> live_endpoints;
            live_endpoints.reserve(endpoint_owners.size());
            for (const auto& [collider, endpoint] : endpoint_owners) {
                (void)collider;
                live_endpoints.push_back(&endpoint);
            }
            std::sort(live_endpoints.begin(), live_endpoints.end(), [](const EndpointOwner* a, const EndpointOwner* b) {
                return a->stable_id < b->stable_id;
            });

            for (std::size_t first = 0; first < live_endpoints.size(); ++first) {
                for (std::size_t second = first + 1; second < live_endpoints.size(); ++second) {
                    if (!accepts_pair(*live_endpoints[first], *live_endpoints[second])) {
                        continue;
                    }
                    live_groups.push_back(group_key(*live_endpoints[first], *live_endpoints[second]));
                }
            }
        }

        void append_contacts(const collision::ContactPatch& patch, const EndpointOwner& a, const EndpointOwner& b) {
            if (!accepts_pair(a, b)) {
                return;
            }

            const std::uint64_t patch_group_key = group_key(a, b);
            for (std::size_t point_index = 0; point_index < patch.points.size(); ++point_index) {
                const collision::ContactCandidate& point = patch.points[point_index];
                contacts.push_back({
                    .key = contact_key(a, b, point.features, point_index, patch_group_key),
                    .group_key = patch_group_key,
                    .point_a = make_point(a, point.point_on_a_world),
                    .point_b = make_point(b, point.point_on_b_world),
                    .normal_from_a_to_b_world = patch.normal_world,
                    .signed_gap = point.signed_gap,
                    .friction_coefficient = friction_coefficient,
                });
            }
        }

        std::unordered_map<FEMRigidBodyComponent*, ArticulationBinding> articulation_bindings;
        std::unordered_map<KinematicUnitComponent*, ArticulationBinding> shared_unit_bindings;
        EndpointMap endpoint_owners;
        std::vector<std::pair<physics_world::BodyId, physics_world::BodyId>> connected_maximal_body_pairs;
        std::vector<physics_world::Contact> contacts;
        std::vector<std::uint64_t> live_groups;

    private:
        [[nodiscard]] static bool is_same_dynamic_endpoint(const EndpointOwner& a, const EndpointOwner& b) {
            if (a.kind != b.kind) {
                return false;
            }
            if (a.kind == EndpointKind::RigidBody) {
                return a.body == b.body;
            }
            if (a.kind == EndpointKind::ArticulationBase) {
                return a.articulation == b.articulation;
            }
            if (a.kind == EndpointKind::ArticulationUnit) {
                return a.articulation == b.articulation && a.unit_index == b.unit_index;
            }
            return false;
        }

        [[nodiscard]] bool are_adjacent_articulation_units(const EndpointOwner& a, const EndpointOwner& b) const {
            const bool a_belongs_to_articulation =
                a.kind == EndpointKind::ArticulationBase || a.kind == EndpointKind::ArticulationUnit;
            const bool b_belongs_to_articulation =
                b.kind == EndpointKind::ArticulationBase || b.kind == EndpointKind::ArticulationUnit;
            if (allow_adjacent_unit_collision || !a_belongs_to_articulation || !b_belongs_to_articulation ||
                a.articulation != b.articulation || !a.articulation) {
                return false;
            }

            const auto& links = a.kinematics->units();
            if (a.kind == EndpointKind::ArticulationBase || b.kind == EndpointKind::ArticulationBase) {
                const EndpointOwner& link = a.kind == EndpointKind::ArticulationUnit ? a : b;
                return link.kind == EndpointKind::ArticulationUnit && link.unit_index < links.size() &&
                       links[link.unit_index].parent_unit == robotics::articulation_root_frame;
            }
            if (a.unit_index >= links.size() || b.unit_index >= links.size()) {
                return false;
            }
            return links[a.unit_index].parent_unit == b.unit_index || links[b.unit_index].parent_unit == a.unit_index;
        }

        [[nodiscard]] bool are_connected_maximal_bodies(const EndpointOwner& a, const EndpointOwner& b) const {
            if (allow_adjacent_unit_collision || a.kind != EndpointKind::RigidBody ||
                b.kind != EndpointKind::RigidBody) {
                return false;
            }
            return std::any_of(
                connected_maximal_body_pairs.begin(), connected_maximal_body_pairs.end(), [&a, &b](const auto& pair) {
                    return (pair.first == a.body && pair.second == b.body) ||
                           (pair.first == b.body && pair.second == a.body);
                });
        }

        [[nodiscard]] static physics_world::ContactPoint make_point(const EndpointOwner& endpoint,
                                                                    const Vec3& point_world) {
            return {
                .body = endpoint.body,
                .articulation = endpoint.articulation,
                .unit = endpoint.kind == EndpointKind::ArticulationUnit
                            ? endpoint.unit_index : robotics::articulation_root_frame,
                .position_world = point_world,
            };
        }

        [[nodiscard]] static std::uint64_t group_key(const EndpointOwner& a, const EndpointOwner& b) {
            const std::uint64_t first = std::min(a.stable_id, b.stable_id);
            const std::uint64_t second = std::max(a.stable_id, b.stable_id);
            return combine_key(nonzero_key(first), second);
        }

        [[nodiscard]] std::uint64_t contact_key(const EndpointOwner& a,
                                                const EndpointOwner& b,
                                                collision::ContactFeaturePair features,
                                                std::size_t point_index,
                                                std::uint64_t patch_group_key) {
            if (b.stable_id < a.stable_id) {
                std::swap(features.feature_a, features.feature_b);
            }

            std::uint64_t feature_key = (std::uint64_t{features.feature_a} << 32U) | std::uint64_t{features.feature_b};
            if (features.feature_a == collision::ContactFeaturePair::INVALID_FEATURE &&
                features.feature_b == collision::ContactFeaturePair::INVALID_FEATURE) {
                feature_key = point_index;
            }

            std::uint64_t key = combine_key(patch_group_key, feature_key);
            while (!contact_keys.insert(key).second) {
                ++key;
            }
            return key;
        }

        bool allow_adjacent_unit_collision = false;
        double friction_coefficient = 0.0;
        std::unordered_set<std::uint64_t> contact_keys;
    };

    void FEMPhysicsWorldComponent::warn_contact_collider_once(const void* collider,
                                                              const char* message,
                                                              const char* entity_name) {
        if (std::find(warned_contact_colliders_.begin(), warned_contact_colliders_.end(), collider) !=
            warned_contact_colliders_.end()) {
            return;
        }
        warned_contact_colliders_.push_back(collider);
        tc::Log::error("[FEMPhysicsWorldComponent] %s for collider on '%s'",
                       message,
                       entity_name != nullptr ? entity_name : "<invalid>");
    }

    bool FEMPhysicsWorldComponent::collect_contact_endpoints(const TcSceneRef& scene, ContactRefreshState& state) {
        for (FEMArticulationComponent* articulation : articulations_) {
            if (articulation == nullptr || !articulation->backend_articulation_) {
                continue;
            }
            if (articulation->base_body_ != nullptr && !state.articulation_bindings
                                                            .emplace(articulation->base_body_,
                                                                     ContactRefreshState::ArticulationBinding{
                                                                         .articulation = articulation->backend_articulation_,
                                                                         .kinematics = articulation->articulation(),
                                                                         .base = true,
                                                                     })
                                                            .second) {
                tc::Log::error("[FEMPhysicsWorldComponent] ambiguous floating-base "
                               "contact ownership");
                return false;
            }
            for (std::size_t unit_index = 0; unit_index < articulation->bodies_.size(); ++unit_index) {
                FEMRigidBodyComponent* body = articulation->bodies_[unit_index];
                if (body == nullptr) {
                    continue;
                }
                if (!state.articulation_bindings
                         .emplace(body,
                                  ContactRefreshState::ArticulationBinding{
                                      .articulation = articulation->backend_articulation_,
                                      .kinematics = articulation->articulation(),
                                      .unit_index = unit_index,
                                  })
                         .second) {
                    tc::Log::error("[FEMPhysicsWorldComponent] ambiguous articulation "
                                   "contact ownership");
                    return false;
                }
            }
            if (articulation->articulation_owner_ == nullptr) {
                continue;
            }
            if (articulation->joint_entities_.size() != articulation->articulation_->units().size()) {
                tc::Log::error("[FEMPhysicsWorldComponent] shared articulation contact "
                               "binding size mismatch");
                return false;
            }
            for (std::size_t unit_index = 0; unit_index < articulation->joint_entities_.size(); ++unit_index) {
                Entity unit_entity = articulation->joint_entities_[unit_index];
                KinematicUnitComponent* unit =
                    unit_entity.valid() ? unit_entity.get_component<KinematicUnitComponent>() : nullptr;
                if (unit == nullptr || !state.shared_unit_bindings
                                            .emplace(unit,
                                                     ContactRefreshState::ArticulationBinding{
                                                         .articulation = articulation->backend_articulation_,
                                                         .kinematics = articulation->articulation(),
                                                         .unit_index = unit_index,
                                                     })
                                            .second) {
                    tc::Log::error("[FEMPhysicsWorldComponent] ambiguous shared "
                                   "articulation unit contact ownership");
                    return false;
                }
            }
        }

        for (const FEMRevoluteJointComponent* joint : revolute_joints_) {
            if (joint != nullptr) {
                state.connected_maximal_body_pairs.emplace_back(joint->body_a_, joint->body_b_);
            }
        }

        for (Entity candidate : scene.get_all_entities()) {
            ColliderComponent* collider_component = candidate.get_component<ColliderComponent>();
            if (collider_component == nullptr || collider_component->attached_collider() == nullptr) {
                continue;
            }

            colliders::Collider* collider = collider_component->attached_collider();
            ContactRefreshState::EndpointOwner endpoint;
            const std::uint64_t stable_id = candidate.runtime_id();
            if (stable_id == 0) {
                tc::Log::error("[FEMPhysicsWorldComponent] collider on '%s' has no stable entity identity",
                               candidate.name());
                return false;
            }
            endpoint.stable_id = stable_id;
            if (!collider_in_world(candidate, *collider_component)) {
                state.endpoint_owners.emplace(collider, endpoint);
                continue;
            }

            const auto [body, unit] = collider_attachment(candidate);

            ContactRefreshState::EndpointOwner body_endpoint;
            bool has_body_endpoint = false;
            if (body != nullptr && !owns_entity(body->entity())) {
                warn_contact_collider_once(collider, "collider and its body belong to different physics worlds",
                                           candidate.name());
                state.endpoint_owners.emplace(collider, endpoint);
                continue;
            }
            if (body != nullptr && body->enabled()) {
                if (body->world_ != this) {
                    warn_contact_collider_once(
                        collider, "enabled FEM body is not registered in this world", candidate.name());
                    state.endpoint_owners.emplace(collider, endpoint);
                    continue;
                }

                const auto articulation_binding = state.articulation_bindings.find(body);
                const bool owns_maximal_body = static_cast<bool>(body->body_);
                const bool owns_articulation_unit = articulation_binding != state.articulation_bindings.end();
                if (owns_maximal_body == owns_articulation_unit) {
                    warn_contact_collider_once(collider,
                                               "dynamic collider has ambiguous or missing endpoint "
                                               "ownership",
                                               candidate.name());
                    state.endpoint_owners.emplace(collider, endpoint);
                    continue;
                }
                if (owns_maximal_body) {
                    body_endpoint.kind = ContactRefreshState::EndpointKind::RigidBody;
                    body_endpoint.body = body->body_;
                } else {
                    body_endpoint.kind = articulation_binding->second.base
                                             ? ContactRefreshState::EndpointKind::ArticulationBase
                                             : ContactRefreshState::EndpointKind::ArticulationUnit;
                    body_endpoint.articulation = articulation_binding->second.articulation;
                    body_endpoint.kinematics = articulation_binding->second.kinematics;
                    body_endpoint.unit_index = articulation_binding->second.unit_index;
                }
                has_body_endpoint = true;
            }

            ContactRefreshState::EndpointOwner unit_endpoint;
            bool has_unit_endpoint = false;
            if (unit != nullptr && unit->enabled()) {
                const auto unit_binding = state.shared_unit_bindings.find(unit);
                if (unit_binding != state.shared_unit_bindings.end()) {
                    unit_endpoint.kind = ContactRefreshState::EndpointKind::ArticulationUnit;
                    unit_endpoint.articulation = unit_binding->second.articulation;
                    unit_endpoint.kinematics = unit_binding->second.kinematics;
                    unit_endpoint.unit_index = unit_binding->second.unit_index;
                    has_unit_endpoint = true;
                } else if (!has_body_endpoint) {
                    warn_contact_collider_once(collider,
                                               "kinematic unit is not bound to an active shared "
                                               "articulation in this world",
                                               candidate.name());
                    state.endpoint_owners.emplace(collider, endpoint);
                    continue;
                }
            }

            if (has_body_endpoint && has_unit_endpoint) {
                const bool same_endpoint = body_endpoint.kind == unit_endpoint.kind &&
                                           body_endpoint.articulation == unit_endpoint.articulation &&
                                           body_endpoint.unit_index == unit_endpoint.unit_index;
                if (!same_endpoint) {
                    warn_contact_collider_once(collider,
                                               "collider has ambiguous body and articulation unit "
                                               "endpoint ownership",
                                               candidate.name());
                    state.endpoint_owners.emplace(collider, endpoint);
                    continue;
                }
                endpoint = body_endpoint;
            } else if (has_body_endpoint) {
                endpoint = body_endpoint;
            } else if (has_unit_endpoint) {
                endpoint = unit_endpoint;
            } else {
                endpoint.kind = ContactRefreshState::EndpointKind::Static;
            }
            endpoint.stable_id = stable_id;
            state.endpoint_owners.emplace(collider, endpoint);
        }
        return true;
    }

    bool FEMPhysicsWorldComponent::refresh_contacts() {
        const TcSceneRef scene = entity().scene();
        collision::CollisionWorld* collision_world = collision::CollisionWorld::from_scene(scene.handle());
        if (collision_world == nullptr) {
            return backend_->set_contacts({}, {});
        }

        ContactRefreshState state{adjacent_unit_collision_enabled, contact_friction_coefficient};
        if (!collect_contact_endpoints(scene, state)) {
            return false;
        }

        collision_world->update_all();
        const std::vector<collision::ContactPatch> patches = collision_world->detect_contacts();
        state.collect_live_groups();

        for (const collision::ContactPatch& patch : patches) {
            const auto owner_a = state.endpoint_owners.find(patch.collider_a);
            const auto owner_b = state.endpoint_owners.find(patch.collider_b);
            if (owner_a == state.endpoint_owners.end() || owner_b == state.endpoint_owners.end()) {
                const void* unmapped = owner_a == state.endpoint_owners.end() ? patch.collider_a : patch.collider_b;
                warn_contact_collider_once(
                    unmapped, "CollisionWorld returned an unmapped collider", "<no ColliderComponent>");
                continue;
            }
            state.append_contacts(patch, owner_a->second, owner_b->second);
        }

        return backend_->set_contacts(state.contacts, std::move(state.live_groups));
    }

} // namespace termin
