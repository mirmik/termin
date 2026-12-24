#include <termin/engine/world_controller.hpp>
#include <termin/engine/scene_resources.hpp>

#include "world_context_internal.hpp"
#include <termin/scene/scene_manager.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

extern "C" {
#include <core/tc_scene.h>
#include <core/tc_scene_extension.h>
#include <core/tc_scene_extension_ids.h>
#include <tcbase/tc_log.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>
}

namespace {
    constexpr std::uint64_t kNoSceneToken = UINT64_C(0xFFFFFFFF00000000);

    struct OwnedSceneLoadStatus final : tc_scene_load_status {
        const termin::SceneLoadStatus snapshot;

        explicit OwnedSceneLoadStatus(const tc_world_context* context)
            : snapshot(termin::engine_detail::scene_request(context)) {
            id = snapshot.id;
            identity = snapshot.identity.c_str();
            state = static_cast<tc_scene_load_state>(snapshot.state);
            transition = static_cast<tc_scene_transition_state>(snapshot.transition);
            error = snapshot.error.c_str();
            explicit_preload = snapshot.explicit_preload;
            pending = snapshot.pending();
        }
    };
}

struct tc_scene_resource_policy {
    termin::SceneResourcePolicy value;
};

struct tc_world_context {
    std::atomic<std::uint32_t> references{1};
    const std::uint64_t generation;
    std::atomic<bool> active{true};
    std::atomic<tc_world_controller_instance*> controller{nullptr};
    std::atomic<std::uint64_t> primary_scene{kNoSceneToken};
    mutable std::mutex scenes_mutex;
    std::unordered_map<std::string, std::uint64_t> scenes;
    termin::SceneLoadStatus request;
    const termin::SceneResourcePolicy default_resources;
    termin::SceneResourcePolicy resources;
    std::uint64_t requested_scene = kNoSceneToken;
    std::uint64_t replaced_scene = kNoSceneToken;
    bool accepting_requests = true;
    bool preload_enabled = false;
    std::function<void()> work_callback;

    tc_world_context(std::uint64_t generation_value,
                     tc_world_controller_instance* controller_value,
                     termin::SceneResourcePolicy policy) noexcept
        : generation(generation_value),
          controller(controller_value),
          default_resources(std::move(policy)) {}
};

namespace {

    struct WorldContextSceneExtension {
        tc_world_context* context = nullptr;
        std::uint64_t generation = 0;
    };

    std::atomic<std::uint64_t> g_next_world_context_generation{1};

    std::uint64_t scene_token(tc_scene_handle scene) noexcept {
        if (!tc_scene_handle_valid(scene)) {
            return kNoSceneToken;
        }
        return (static_cast<std::uint64_t>(scene.index) << 32) |
               static_cast<std::uint64_t>(scene.generation);
    }

    tc_scene_handle scene_from_token(std::uint64_t token) noexcept {
        if (token == kNoSceneToken) {
            return TC_SCENE_HANDLE_INVALID;
        }
        tc_scene_handle scene{};
        scene.index = static_cast<std::uint32_t>(token >> 32);
        scene.generation = static_cast<std::uint32_t>(token);
        return scene;
    }

    void* create_world_context_extension(tc_scene_handle, void*) {
        return new (std::nothrow) WorldContextSceneExtension();
    }

    void destroy_world_context_extension(void* instance, void*) {
        auto* extension = static_cast<WorldContextSceneExtension*>(instance);
        if (!extension) {
            return;
        }
        if (extension->context) {
            tc_world_context_release(extension->context);
        }
        delete extension;
    }

    WorldContextSceneExtension* world_context_extension(tc_scene_handle scene) noexcept {
        return static_cast<WorldContextSceneExtension*>(
            tc_scene_ext_get(scene, TC_SCENE_EXT_TYPE_WORLD_CONTEXT));
    }

    const char* consumer_name(const char* consumer) noexcept {
        return consumer && consumer[0] ? consumer : "runtime component";
    }

    bool scene_is_bound_to_context(tc_world_context* context, tc_scene_handle scene) noexcept {
        auto* extension = world_context_extension(scene);
        return extension && extension->context == context &&
               extension->generation == tc_world_context_generation(context) &&
               tc_world_context_generation_is_valid(context, extension->generation);
    }

} // namespace

extern "C" {

    bool tc_world_context_scene_extension_init(void) {
        if (!tc_scene_ext_registry_initialized()) {
            tc_scene_ext_registry_init();
        }
        if (tc_scene_ext_is_registered(TC_SCENE_EXT_TYPE_WORLD_CONTEXT)) {
            const char* name = tc_scene_ext_type_debug_name(TC_SCENE_EXT_TYPE_WORLD_CONTEXT);
            if (name && std::strcmp(name, "world_context") == 0) {
                return true;
            }
            tc_log(TC_LOG_ERROR,
                   "[WorldContext] Scene extension slot is already owned by '%s'",
                   name ? name : "<unnamed>");
            return false;
        }

        tc_scene_ext_vtable vtable{};
        vtable.create = &create_world_context_extension;
        vtable.destroy = &destroy_world_context_extension;
        if (!tc_scene_ext_register(TC_SCENE_EXT_TYPE_WORLD_CONTEXT,
                                   "world_context",
                                   "",
                                   &vtable,
                                   nullptr)) {
            tc_log(TC_LOG_ERROR, "[WorldContext] Failed to register the transient scene extension");
            return false;
        }
        return true;
    }

    tc_world_context* tc_world_context_retain(tc_world_context* context) {
        if (context) {
            context->references.fetch_add(1, std::memory_order_relaxed);
        }
        return context;
    }

    void tc_world_context_release(tc_world_context* context) {
        if (!context) {
            return;
        }
        if (context->references.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            if (context->active.load(std::memory_order_acquire)) {
                tc_log(TC_LOG_ERROR, "[WorldContext] Destroying a context that was not invalidated");
            }
            delete context;
        }
    }

    bool tc_world_context_is_valid(const tc_world_context* context) {
        return context && context->active.load(std::memory_order_acquire);
    }

    uint64_t tc_world_context_generation(const tc_world_context* context) {
        return context ? context->generation : 0;
    }

    bool tc_world_context_generation_is_valid(const tc_world_context* context, uint64_t generation) {
        return generation != 0 && context && context->generation == generation &&
               context->active.load(std::memory_order_acquire);
    }

    tc_world_controller_instance* tc_world_context_controller(const tc_world_context* context) {
        if (!tc_world_context_is_valid(context)) {
            return nullptr;
        }
        return context->controller.load(std::memory_order_acquire);
    }

    tc_scene_handle tc_world_context_primary_scene(const tc_world_context* context) {
        if (!tc_world_context_is_valid(context)) {
            return TC_SCENE_HANDLE_INVALID;
        }
        const tc_scene_handle scene =
            scene_from_token(context->primary_scene.load(std::memory_order_acquire));
        return tc_scene_alive(scene) ? scene : TC_SCENE_HANDLE_INVALID;
    }

    static bool request_scene(tc_world_context* context, const char* identity, bool preload,
                              const termin::SceneResourcePolicy& requested_resources = {},
                              const char* replace = nullptr) try {
        using namespace termin;
        if (!tc_world_context_is_valid(context) || !identity || !*identity) {
            tc_log_error("[WorldContext] Scene request requires an active context and non-empty identity");
            return false;
        }
        std::unique_lock lock(context->scenes_mutex);
        if (!context->accepting_requests || (preload && !context->preload_enabled)) {
            tc_log_error("[WorldContext] Scene request unavailable for '%s'", identity);
            return false;
        }
        // Resolve before coalescing a preload and a transition or checking
        // readiness. An explicit selector still runs in a simulation.
        const auto& resources = requested_resources.automatic() ? context->default_resources : requested_resources;
        auto replaced = kNoSceneToken;
        if (replace) {
            const auto old = context->scenes.find(replace);
            if (old == context->scenes.end() ||
                (old->second != context->primary_scene.load() &&
                 tc_scene_get_mode(scene_from_token(old->second)) != TC_SCENE_MODE_INACTIVE)) {
                tc_log_error("[WorldContext] Replacement requires the primary or an inactive scene '%s'", replace);
                return false;
            }
            replaced = old->second;
        }
        auto& current = context->request;
        if (current.pending()) {
            if (current.identity != identity || context->replaced_scene != replaced) {
                tc_log_error("[WorldContext] Another scene request is already pending");
                return false;
            }
            if (context->resources != resources) {
                tc_log_error("[WorldContext] Conflicting resource policy for pending scene '%s'", identity);
                return false;
            }
            if (preload) current.explicit_preload = true;
            else current.transition = SceneTransitionState::Pending;
            return true;
        }

        const auto entry = context->scenes.find(identity);
        const auto token = entry == context->scenes.end() ? kNoSceneToken : entry->second;
        if (replace && token != kNoSceneToken && token != replaced) {
            tc_log_error("[WorldContext] Replacement target '%s' is already bound", identity);
            return false;
        }
        const auto scene = scene_from_token(token);
        const bool bound = tc_scene_handle_valid(scene);
        const bool primary = bound && context->primary_scene.load(std::memory_order_acquire) == token;
        if (bound && (!tc_scene_alive(scene) || !scene_is_bound_to_context(context, scene) ||
                      (!primary && tc_scene_get_mode(scene) != TC_SCENE_MODE_INACTIVE))) {
            tc_log_error("[WorldContext] Invalid or active scene request target '%s'", identity);
            return false;
        }
        const bool already_primary = primary && !replace;
        const bool ready = already_primary || (bound && preload && resources.skipped());
        const auto wake = context->work_callback;
        current = SceneLoadStatus{current.id + 1, identity,
                                  ready ? SceneLoadState::Ready : SceneLoadState::Queued,
                                  preload ? SceneTransitionState::None :
                                      (already_primary ? SceneTransitionState::Succeeded : SceneTransitionState::Pending),
                                  {}, preload};
        // A replacement always needs a private load. Closing the old instance
        // must not cancel the request, even if it has the same identity.
        context->requested_scene = replace ? kNoSceneToken : token;
        context->replaced_scene = replaced;
        if (!ready) context->resources = resources;
        lock.unlock();
        if (!ready && wake) {
            try { wake(); }
            catch (...) { tc_log_error("[WorldContext] Failed to wake the loop for a queued scene request"); }
        }
        return true;
    } catch (...) {
        tc_log_error("[WorldContext] Failed to queue scene request");
        return false;
    }

    bool tc_world_context_transition_to(tc_world_context* context, const char* scene_identity) {
        return request_scene(context, scene_identity, false);
    }

    bool tc_world_context_preload_scene(tc_world_context* context, const char* scene_identity) {
        return request_scene(context, scene_identity, true);
    }

    tc_scene_resource_policy* tc_scene_resource_policy_skip() {
        auto* policy = new (std::nothrow) tc_scene_resource_policy{termin::SceneResourcePolicy::skip()};
        if (!policy) tc_log_error("[WorldContext] Cannot allocate skip policy");
        return policy;
    }

    tc_scene_resource_policy* tc_scene_resource_policy_custom(
        tc_scene_resource_selector select, void* user, void (*release)(void*)) try {
        if (!select) throw std::invalid_argument("missing resource selector");
        struct Owner {
            void* data;
            void (*release)(void*) = nullptr;
            ~Owner() { if (release) release(data); }
        };
        auto owner = std::make_shared<Owner>();
        owner->data = user;
        auto policy = termin::SceneResourcePolicy::custom([select, owner](tc_scene_handle scene) {
            return termin::ResourceSet(select(scene, owner->data));
        });
        auto* result = new tc_scene_resource_policy{std::move(policy)};
        owner->release = release;
        return result;
    } catch (const std::exception& e) {
        tc_log_error("[WorldContext] Cannot create resource policy: %s", e.what());
        return nullptr;
    }

    void tc_scene_resource_policy_free(tc_scene_resource_policy* policy) {
        delete policy;
    }

    bool tc_world_context_preload_scene_with_policy(
        tc_world_context* context, const char* identity, const tc_scene_resource_policy* policy) {
        return request_scene(context, identity, true, policy ? policy->value : termin::SceneResourcePolicy{});
    }

    bool tc_world_context_transition_to_with_policy(
        tc_world_context* context, const char* identity, const tc_scene_resource_policy* policy) {
        return request_scene(context, identity, false, policy ? policy->value : termin::SceneResourcePolicy{});
    }

    bool tc_world_context_replace_scene(tc_world_context* context, const char* old_identity,
                                        const char* new_identity, const tc_scene_resource_policy* policy) {
        return request_scene(context, new_identity, false, policy ? policy->value : termin::SceneResourcePolicy{},
                             old_identity ? old_identity : "");
    }

    const tc_scene_load_status* tc_world_context_scene_load_status(const tc_world_context* context) try {
        return context ? new OwnedSceneLoadStatus(context) : nullptr;
    } catch (...) {
        tc_log_error("[WorldContext] Could not copy scene load status");
        return nullptr;
    }

    void tc_scene_load_status_release(const tc_scene_load_status* status) {
        delete static_cast<const OwnedSceneLoadStatus*>(status);
    }

    tc_world_context* tc_world_context_acquire_from_scene(tc_scene_handle scene) {
        auto* extension = world_context_extension(scene);
        if (!extension || !extension->context || extension->generation == 0) {
            return nullptr;
        }

        tc_world_context* context = tc_world_context_retain(extension->context);
        if (!tc_world_context_generation_is_valid(context, extension->generation)) {
            tc_world_context_release(context);
            return nullptr;
        }
        return context;
    }

    tc_world_context* tc_world_context_require_from_scene(tc_scene_handle scene, const char* consumer) {
        tc_world_context* context = tc_world_context_acquire_from_scene(scene);
        if (context) {
            return context;
        }

        if (!tc_scene_alive(scene)) {
            tc_log(TC_LOG_ERROR,
                   "[WorldContext] %s requires a live runtime scene; handle=(%u,%u)",
                   consumer_name(consumer),
                   scene.index,
                   scene.generation);
        } else {
            const char* scene_name = tc_scene_get_name(scene);
            tc_log(TC_LOG_ERROR,
                   "[WorldContext] %s requires scene '%s' to be bound to a live RuntimeSession",
                   consumer_name(consumer),
                   scene_name && scene_name[0] ? scene_name : "<unnamed>");
        }
        return nullptr;
    }

    tc_world_context* tc_world_context_acquire_from_component(const tc_component* component) {
        if (!component) {
            return nullptr;
        }
        return tc_world_context_acquire_from_scene(component->lifecycle_scene);
    }

    tc_world_context* tc_world_context_require_from_component(const tc_component* component,
                                                              const char* consumer) {
        if (!component) {
            tc_log(TC_LOG_ERROR,
                   "[WorldContext] %s requires a non-null scene component",
                   consumer_name(consumer));
            return nullptr;
        }
        return tc_world_context_require_from_scene(component->lifecycle_scene, consumer);
    }

} // extern "C"

namespace termin {

    WorldContext::WorldContext(tc_world_context* native, AdoptRetained) noexcept
        : _native(native),
          _generation(tc_world_context_generation(native)) {}

    WorldContext::WorldContext(tc_world_context* native) noexcept
        : WorldContext(tc_world_context_retain(native), AdoptRetained{}) {}

    WorldContext::~WorldContext() {
        tc_world_context_release(_native);
    }

    WorldContext::WorldContext(const WorldContext& other) noexcept
        : _native(tc_world_context_retain(other._native)),
          _generation(other._generation) {}

    WorldContext& WorldContext::operator=(const WorldContext& other) noexcept {
        if (this != &other) {
            tc_world_context* replacement = tc_world_context_retain(other._native);
            tc_world_context_release(_native);
            _native = replacement;
            _generation = other._generation;
        }
        return *this;
    }

    WorldContext::WorldContext(WorldContext&& other) noexcept
        : _native(std::exchange(other._native, nullptr)),
          _generation(std::exchange(other._generation, 0)) {}

    WorldContext& WorldContext::operator=(WorldContext&& other) noexcept {
        if (this != &other) {
            tc_world_context_release(_native);
            _native = std::exchange(other._native, nullptr);
            _generation = std::exchange(other._generation, 0);
        }
        return *this;
    }

    WorldContext WorldContext::from_scene(tc_scene_handle scene) noexcept {
        return WorldContext(tc_world_context_acquire_from_scene(scene), AdoptRetained{});
    }

    WorldContext WorldContext::require_from_scene(tc_scene_handle scene, const char* consumer) {
        tc_world_context* context = tc_world_context_require_from_scene(scene, consumer);
        if (!context) {
            throw std::runtime_error(std::string(consumer_name(consumer)) +
                                     " requires a scene bound to a live RuntimeSession");
        }
        return WorldContext(context, AdoptRetained{});
    }

    WorldContext WorldContext::from_component(const tc_component* component) noexcept {
        return WorldContext(tc_world_context_acquire_from_component(component), AdoptRetained{});
    }

    WorldContext WorldContext::require_from_component(const tc_component* component, const char* consumer) {
        tc_world_context* context = tc_world_context_require_from_component(component, consumer);
        if (!context) {
            throw std::runtime_error(std::string(consumer_name(consumer)) +
                                     " requires a component in a scene bound to a live RuntimeSession");
        }
        return WorldContext(context, AdoptRetained{});
    }

    bool WorldContext::valid() const noexcept {
        return tc_world_context_generation_is_valid(_native, _generation);
    }

    std::optional<WorldControllerRef> WorldContext::controller() const noexcept {
        if (!tc_world_context_controller(_native)) {
            return std::nullopt;
        }
        return WorldControllerRef(*this);
    }

    tc_scene_handle WorldContext::primary_scene() const noexcept {
        return tc_world_context_primary_scene(_native);
    }

    std::vector<std::string> WorldContext::scene_identities() const {
        return engine_detail::world_context_scene_identities(_native);
    }

    SceneResourcePolicy SceneResourcePolicy::skip() {
        SceneResourcePolicy policy;
        policy._skip = true;
        return policy;
    }

    SceneResourcePolicy SceneResourcePolicy::custom(Selector selector) {
        if (!selector) throw std::invalid_argument("Missing scene resource selector");
        SceneResourcePolicy policy;
        policy._selector = std::make_shared<const Selector>(std::move(selector));
        return policy;
    }

    ResourceSet SceneResourcePolicy::select(tc_scene_handle scene) const {
        if (_skip) return ResourceSet{};
        return _selector ? (*_selector)(scene) : collect_scene_resources(scene);
    }

    bool WorldContext::preload_scene(std::string_view identity, const SceneResourcePolicy& resources) const {
        return request_scene(_native, std::string(identity).c_str(), true, resources);
    }

    bool WorldContext::transition_to(std::string_view identity, const SceneResourcePolicy& resources) const {
        return request_scene(_native, std::string(identity).c_str(), false, resources);
    }

    bool WorldContext::replace_scene(std::string_view old_identity, std::string_view new_identity,
                                     const SceneResourcePolicy& resources) const {
        return request_scene(_native, std::string(new_identity).c_str(), false, resources,
                             std::string(old_identity).c_str());
    }

    bool WorldContext::preload_scene(std::string_view identity) const {
        return tc_world_context_preload_scene(_native, std::string(identity).c_str());
    }

    SceneLoadStatus WorldContext::scene_load_status() const {
        return engine_detail::scene_request(_native);
    }

    bool WorldContext::transition_to(std::string_view scene_identity) const {
        const std::string owned_identity(scene_identity);
        return tc_world_context_transition_to(_native, owned_identity.c_str());
    }

    bool WorldControllerRef::valid() const noexcept {
        return tc_world_context_controller(_context.native_handle()) != nullptr;
    }

    const char* WorldControllerRef::type_name() const noexcept {
        tc_world_controller_instance* controller = native_handle();
        return controller ? tc_world_controller_instance_type_name(controller) : nullptr;
    }

    void* WorldControllerRef::object() const noexcept {
        return tc_world_controller_instance_object(native_handle());
    }

    tc_world_controller_instance* WorldControllerRef::native_handle() const noexcept {
        return tc_world_context_controller(_context.native_handle());
    }

    namespace engine_detail {

        tc_world_context* create_world_context(tc_world_controller_instance* controller,
                                               SceneResourcePolicy default_resources) noexcept {
            std::uint64_t generation = g_next_world_context_generation.fetch_add(1, std::memory_order_relaxed);
            if (generation == 0) {
                generation = g_next_world_context_generation.fetch_add(1, std::memory_order_relaxed);
            }
            auto* context = new (std::nothrow) tc_world_context(generation, controller, std::move(default_resources));
            if (!context) {
                tc_log(TC_LOG_ERROR, "[WorldContext] Failed to allocate the RuntimeSession context");
            }
            return context;
        }

        void invalidate_world_context(tc_world_context* context) noexcept {
            if (!context) {
                return;
            }
            stop_scene_requests(context);
            context->active.store(false, std::memory_order_release);
            {
                std::lock_guard lock(context->scenes_mutex);
                context->accepting_requests = false;
                context->scenes.clear();
                context->work_callback = {};
            }
            context->primary_scene.store(kNoSceneToken, std::memory_order_release);
            context->controller.store(nullptr, std::memory_order_release);
        }

        bool SceneRegistration::commit(tc_scene_handle scene, std::uint64_t generation) const {
            return manager.register_scene_impl(key, scene, previous_owner, generation);
        }

        // Initial loads and same-key replacements need a binding before catalog publication.
        // The new scene is still private and has no catalog entry until registration.
        bool attach_private_world_context(tc_world_context* context, tc_scene_handle scene) {
            if (!tc_world_context_is_valid(context) || !tc_scene_alive(scene) || tc_scene_can_attach(scene) ||
                !tc_scene_ext_attach(scene, TC_SCENE_EXT_TYPE_WORLD_CONTEXT)) return false;
            auto* extension = world_context_extension(scene);
            if (!extension || extension->context) return false;
            extension->context = tc_world_context_retain(context);
            extension->generation = context->generation;
            return true;
        }

        bool bind_world_context_scene(tc_world_context* context,
                                      const std::string& identity,
                                      tc_scene_handle scene,
                                      const SceneRegistration* registration) {
            if (!tc_world_context_is_valid(context)) {
                tc_log(TC_LOG_ERROR, "[WorldContext] Cannot bind a scene to an inactive context");
                return false;
            }
            if (!tc_scene_alive(scene) || (registration ? registration->key.identity != identity
                                                          : !tc_scene_can_attach(scene))) {
                tc_log_error("[WorldContext] Scene unavailable for binding");
                return false;
            }
            if (identity.empty()) {
                tc_log(TC_LOG_ERROR, "[WorldContext] Cannot bind a scene with an empty identity");
                return false;
            }
            // Extension construction may notify an ordinary scene's observers.
            // A delegated scene has no work callback. Never hold the catalog lock here.
            if (!tc_world_context_scene_extension_init() ||
                !tc_scene_ext_attach(scene, TC_SCENE_EXT_TYPE_WORLD_CONTEXT)) {
                tc_log_error("[WorldContext] Failed to attach the transient scene extension");
                return false;
            }
            auto* extension = world_context_extension(scene);
            if (!extension || !tc_world_context_is_valid(context)) return false;
            if (extension->context && !scene_is_bound_to_context(context, scene) &&
                tc_world_context_generation_is_valid(extension->context, extension->generation)) {
                tc_log_error("[WorldContext] Scene is already bound to another live RuntimeSession");
                return false;
            }

            const auto token = scene_token(scene);
            std::lock_guard lock(context->scenes_mutex);
            for (const auto& [key, value] : context->scenes) {
                if (key == identity || value == token) {
                    if (key == identity && value == token && !registration) return true;
                    tc_log_error("[WorldContext] Runtime scene binding conflict for '%s'", identity.c_str());
                    return false;
                }
            }

            // Reserve the catalog entry first. Registration is internal,
            // never invokes observers and can still fail allocating the manager entry.
            const auto entry = context->scenes.emplace(identity, token).first;
            try {
                if (registration && !registration->commit(scene, context->generation)) {
                    context->scenes.erase(entry);
                    return false;
                }
            } catch (...) {
                context->scenes.erase(entry);
                throw;
            }
            if (extension->context) tc_world_context_release(extension->context);
            extension->context = tc_world_context_retain(context);
            extension->generation = context->generation;
            return true;
        }

        bool exchange_world_context_scene(tc_world_context* context, const std::string& identity,
                                          tc_scene_handle from, tc_scene_handle to) noexcept {
            std::lock_guard lock(context->scenes_mutex);
            const auto entry = context->scenes.find(identity);
            if (entry == context->scenes.end() || entry->second != scene_token(from) ||
                !scene_is_bound_to_context(context, to)) return false;
            entry->second = scene_token(to);
            return true;
        }

        bool unbind_world_context_scene(tc_world_context* context, tc_scene_handle scene) noexcept {
            if (!tc_scene_alive(scene)) {
                return true;
            }
            auto* extension = world_context_extension(scene);
            if (!extension) {
                return true;
            }
            if (extension->context != context || extension->generation != tc_world_context_generation(context)) {
                tc_log(TC_LOG_ERROR, "[WorldContext] Refusing to unbind a scene owned by another RuntimeSession");
                return false;
            }
            const std::uint64_t token = scene_token(scene);
            {
                std::lock_guard lock(context->scenes_mutex);
                const auto entry = std::find_if(
                    context->scenes.begin(), context->scenes.end(), [token](const auto& candidate) {
                        return candidate.second == token;
                    });
                if (entry != context->scenes.end()) {
                    context->scenes.erase(entry);
                }
            }
            tc_scene_ext_detach(scene, TC_SCENE_EXT_TYPE_WORLD_CONTEXT);
            return true;
        }

        std::vector<std::string> world_context_scene_identities(const tc_world_context* context) {
            if (!tc_world_context_is_valid(context)) {
                return {};
            }
            std::lock_guard lock(context->scenes_mutex);
            std::vector<std::string> identities;
            identities.reserve(context->scenes.size());
            for (const auto& [identity, scene] : context->scenes) {
                (void)scene;
                identities.push_back(identity);
            }
            std::sort(identities.begin(), identities.end());
            return identities;
        }

        void enable_scene_preload(tc_world_context* context) {
            std::lock_guard lock(context->scenes_mutex);
            context->preload_enabled = true;
        }

        static void cancel_request(tc_world_context* context) {
            auto& request = context->request;
            if (!request.pending()) return;
            request.state = SceneLoadState::Cancelled;
            if (request.transition == SceneTransitionState::Pending)
                request.transition = SceneTransitionState::Cancelled;
        }

        // The last policy reference may run project code (or acquire the
        // Python GIL). Always destroy it after releasing scenes_mutex.
        void stop_scene_requests(tc_world_context* context) {
            SceneResourcePolicy released;
            std::lock_guard lock(context->scenes_mutex);
            context->accepting_requests = false;
            cancel_request(context);
            released = std::move(context->resources);
        }

        void cancel_scene_request(tc_world_context* context, std::uint64_t id) {
            SceneResourcePolicy released;
            std::lock_guard lock(context->scenes_mutex);
            if (context->request.id != id) return;
            cancel_request(context);
            released = std::move(context->resources);
        }

        SceneResourcePolicy scene_resource_policy(const tc_world_context* context) {
            std::lock_guard lock(context->scenes_mutex);
            return context->resources;
        }

        SceneLoadStatus scene_request(const tc_world_context* context) {
            if (!context) return {};
            std::lock_guard lock(context->scenes_mutex);
            return context->request;
        }

        bool world_context_has_pending_request(const tc_world_context* context) noexcept {
            if (!context) return false;
            std::lock_guard lock(context->scenes_mutex);
            return context->request.state == SceneLoadState::Queued;
        }

        void set_world_context_work_callback(tc_world_context* context, std::function<void()> callback) {
            if (!context) return;
            std::lock_guard lock(context->scenes_mutex);
            context->work_callback = std::move(callback);
        }

        WorldContextSceneRequest take_world_context_primary_request(tc_world_context* context) {
            std::lock_guard lock(context->scenes_mutex);
            auto& request = context->request;
            if (request.state != SceneLoadState::Queued) return {};
            WorldContextSceneRequest result{request.id, request.identity, scene_from_token(context->requested_scene),
                                            scene_from_token(context->replaced_scene)};
            request.state = SceneLoadState::Loading;
            return result;
        }

        bool scene_request_ready(tc_world_context* context, std::uint64_t id) {
            SceneResourcePolicy released;
            std::lock_guard lock(context->scenes_mutex);
            auto& request = context->request;
            if (request.id != id || request.state != SceneLoadState::Loading) return false;
            request.state = SceneLoadState::Ready;
            if (request.transition == SceneTransitionState::Pending) return true;
            released = std::move(context->resources);
            return false;
        }

        void finish_scene_request(tc_world_context* context, std::uint64_t id, const char* error, bool discarded) {
            SceneResourcePolicy released;
            std::lock_guard lock(context->scenes_mutex);
            auto& request = context->request;
            if (request.id != id || !request.pending()) return;
            if (discarded || request.state != SceneLoadState::Ready) request.state = SceneLoadState::Failed;
            if (request.transition == SceneTransitionState::Pending)
                request.transition = error ? SceneTransitionState::Failed : SceneTransitionState::Succeeded;
            released = std::move(context->resources);
            if (error) request.error = error;
        }

        bool publish_world_context_primary_scene(tc_world_context* context,
                                                 tc_scene_handle scene) noexcept {
            if (!tc_world_context_is_valid(context)) {
                return false;
            }
            if (tc_scene_handle_valid(scene) && !scene_is_bound_to_context(context, scene)) {
                tc_log(TC_LOG_ERROR,
                       "[WorldContext] Refusing to publish a primary scene owned by another RuntimeSession");
                return false;
            }
            context->primary_scene.store(scene_token(scene), std::memory_order_release);
            return true;
        }

        void clear_world_context_scene_references(tc_world_context* context,
                                                  tc_scene_handle scene) noexcept {
            if (!context) {
                return;
            }
            const std::uint64_t token = scene_token(scene);
            if (token == kNoSceneToken) {
                return;
            }
            SceneResourcePolicy released;
            std::lock_guard lock(context->scenes_mutex);
            if ((context->request.state == SceneLoadState::Queued ||
                 context->request.state == SceneLoadState::Loading) && context->requested_scene == token) {
                cancel_request(context);
                released = std::move(context->resources);
            }
            std::uint64_t expected = token;
            context->primary_scene.compare_exchange_strong(
                expected, kNoSceneToken, std::memory_order_acq_rel, std::memory_order_acquire);
        }

    } // namespace engine_detail
} // namespace termin
