#pragma once

#include "automation_wakeup.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

#include <termin/engine/engine_core.hpp>
#include <termin/platform/backend_window.hpp>
#include <termin/render/tc_display_handle.hpp>
#include <render/tc_viewport_input_manager.h>

namespace termin::player {

    // One windowed run. The frontend keeps the engine, window and module
    // loader alive until end(), including on partial startup failure.
    class PlayerSession {
    public:
        using Controller = std::optional<WorldControllerInstance>;
        using SceneFilter = std::function<bool(tc_scene_handle)>;
        struct Primary {
            tc_scene_handle scene = TC_SCENE_HANDLE_INVALID;
            tc_viewport_handle viewport = TC_VIEWPORT_HANDLE_INVALID;
            std::string identity;
        };

        explicit PlayerSession(EngineCore& owner) : engine(owner) {}
        void start(const std::function<void()>& load_modules,
                   const std::function<Controller()>& create_controller);
        void activate(const std::string& identity, tc_scene_handle entry,
                      BackendWindow& backend, TcDisplay surface, SceneFilter filter = {});
        void run(const std::function<void()>& drain, const std::function<bool()>& interrupted,
                 int frame_limit = 0);
        bool step(double interval, bool render, const std::function<void()>& drain);
        void render();
        void require_current_scene() const;
        bool end();

        Primary primary() const;
        double delta_time() const { return dt.load(); }
        void notify_automation() { automation.notify(); }

    private:
        EngineCore& engine;
        bool started = false;
        WorldContext world;
        BackendWindow* window = nullptr;
        std::optional<TcDisplay> display;
        SceneFilter accepts;
        std::vector<tc_viewport_input_manager*> viewport_input_managers;
        mutable std::mutex publication;
        Primary current;
        std::atomic<double> dt{0.0};
        AutomationWakeup automation;
        EngineHostFrameCadenceTracker cadence;

        void poll(const std::function<void()>& drain);
        bool present();
        void require_frame() const;
        void reconcile_active_scene();
        void setup_input(RenderingManager&, const std::vector<tc_viewport_handle>&);
        void clear_input();
        void disable_unrenderable_unused_render_targets(
            RenderingManager&, const std::vector<tc_viewport_handle>&);
        void sync_surface_size();
    };

} // namespace termin::player
