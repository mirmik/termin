#pragma once

#include <string>
#include <functional>
#include <vector>

#include <termin/engine/world_controller.hpp>

namespace termin {
    class SceneManager;
    struct SceneKey;
    namespace engine_detail {

        // The only operation allowed between catalog insertion and commit.
        struct SceneRegistration {
            SceneManager& manager;
            const SceneKey& key;
            void* previous_owner;
            bool commit(tc_scene_handle scene, std::uint64_t generation) const;
        };

        tc_world_context* create_world_context(tc_world_controller_instance* controller,
                                               SceneResourcePolicy default_resources) noexcept;
        void invalidate_world_context(tc_world_context* context) noexcept;
        struct WorldContextSceneRequest {
            std::uint64_t id = 0;
            std::string identity;
            tc_scene_handle scene = TC_SCENE_HANDLE_INVALID;
            tc_scene_handle replaced = TC_SCENE_HANDLE_INVALID;
        };

        bool attach_private_world_context(tc_world_context* context, tc_scene_handle scene);
        bool bind_world_context_scene(tc_world_context* context,
                                      const std::string& identity,
                                      tc_scene_handle scene,
                                      const SceneRegistration* registration = nullptr);
        void enable_scene_preload(tc_world_context* context);
        void stop_scene_requests(tc_world_context* context);
        SceneLoadStatus scene_request(const tc_world_context* context);
        SceneResourcePolicy scene_resource_policy(const tc_world_context* context);
        void cancel_scene_request(tc_world_context* context, std::uint64_t id);
        bool scene_request_ready(tc_world_context* context, std::uint64_t id);
        void finish_scene_request(tc_world_context* context, std::uint64_t id, const char* error = nullptr,
                                  bool discarded = false);
        bool exchange_world_context_scene(tc_world_context* context, const std::string& identity,
                                          tc_scene_handle from, tc_scene_handle to) noexcept;
        bool unbind_world_context_scene(tc_world_context* context, tc_scene_handle scene) noexcept;
        std::vector<std::string> world_context_scene_identities(const tc_world_context* context);
        WorldContextSceneRequest take_world_context_primary_request(tc_world_context* context);
        bool world_context_has_pending_request(const tc_world_context* context) noexcept;
        void set_world_context_work_callback(tc_world_context* context, std::function<void()> callback);
        bool publish_world_context_primary_scene(tc_world_context* context,
                                                 tc_scene_handle scene) noexcept;
        void clear_world_context_scene_references(tc_world_context* context,
                                                  tc_scene_handle scene) noexcept;

    } // namespace engine_detail
} // namespace termin
