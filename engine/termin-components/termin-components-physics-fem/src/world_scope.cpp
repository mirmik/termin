#include <termin/physics_fem/components.hpp>

#include <algorithm>
#include <utility>

#include <tcbase/tc_log.hpp>
#include <termin/entity/entity.hpp>

namespace termin {
    namespace {
        constexpr int scene_scope = static_cast<int>(FEMPhysicsWorldScope::Scene);
        constexpr int subtree_scope = static_cast<int>(FEMPhysicsWorldScope::Subtree);
    }

    bool FEMPhysicsWorldComponent::configure_world_scope(const std::vector<Entity>& entities) {
        std::vector<const FEMPhysicsWorldComponent*> peers;
        std::vector<Entity> roots;
        Entity scene_world;
        for (Entity candidate : entities) {
            const auto* world = candidate.get_component<FEMPhysicsWorldComponent>();
            if (world == nullptr) {
                continue;
            }
            for (std::size_t index = 0; index < candidate.component_count(); ++index) {
                auto* component = candidate.component_at(index);
                if (component != nullptr && component != world->tc_component_ptr() &&
                    component->kind == TC_CXX_COMPONENT &&
                    dynamic_cast<FEMPhysicsWorldComponent*>(CxxComponent::from_tc(component)) != nullptr) {
                    tc::Log::error("[FEMPhysicsWorldComponent] '%s' has multiple physics world components",
                                   candidate.name());
                    return false;
                }
            }
            switch (world->scope) {
            case scene_scope:
                if (scene_world.valid()) {
                    tc::Log::error("[FEMPhysicsWorldComponent] '%s' and '%s' both claim Scene scope",
                                   scene_world.name(), candidate.name());
                    return false;
                }
                scene_world = candidate;
                break;
            case subtree_scope:
                roots.push_back(candidate);
                break;
            default:
                tc::Log::error("[FEMPhysicsWorldComponent] '%s' has unknown world scope %d",
                               candidate.name(), world->scope);
                return false;
            }
            if (world != this && world->initialized_) {
                peers.push_back(world);
            }
        }

        for (const auto* peer : peers) {
            if (peer->scope != peer->active_scope_ ||
                !std::is_permutation(roots.begin(), roots.end(),
                                     peer->subtree_world_roots_.begin(), peer->subtree_world_roots_.end())) {
                tc::Log::error("[FEMPhysicsWorldComponent] world boundaries changed during simulation; "
                               "restart the physics worlds together");
                return false;
            }
        }

        active_scope_ = scope;
        has_scene_world_ = scene_world.valid();
        subtree_world_roots_ = std::move(roots);
        if (scope_has_dynamic_ancestor()) {
            tc::Log::error("[FEMPhysicsWorldComponent] '%s' is parented under a dynamic body in another world",
                           entity().name());
            return false;
        }
        return true;
    }

    bool FEMPhysicsWorldComponent::owns_entity(Entity candidate) const noexcept {
        if (!subtree_world_roots_.empty()) {
            const Entity owner = entity();
            for (Entity ancestor = candidate; ancestor.valid(); ancestor = ancestor.parent()) {
                if (std::find(subtree_world_roots_.begin(), subtree_world_roots_.end(), ancestor) !=
                    subtree_world_roots_.end()) {
                    return ancestor == owner;
                }
            }
        }
        return active_scope_ == scene_scope;
    }

    bool FEMPhysicsWorldComponent::scope_has_dynamic_ancestor() const noexcept {
        if (active_scope_ != subtree_scope) {
            return false;
        }

        bool found_body = false;
        for (Entity ancestor = entity().parent(); ancestor.valid(); ancestor = ancestor.parent()) {
            const auto* body = ancestor.get_component<FEMRigidBodyComponent>();
            found_body = found_body || (body != nullptr && body->enabled());
            if (found_body &&
                (has_scene_world_ || std::find(subtree_world_roots_.begin(), subtree_world_roots_.end(), ancestor) !=
                                         subtree_world_roots_.end())) {
                return true;
            }
        }
        return false;
    }
} // namespace termin
