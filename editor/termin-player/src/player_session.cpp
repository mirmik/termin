#include "player_session.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <tcbase/tc_log.h>
#include <termin/input/window_input_bridge.hpp>
#include <termin/render/rendering_manager.hpp>
#include <termin/scene/scene_manager.hpp>
#include <termin/scene/tc_scene_render_ext.hpp>
#include <core/tc_scene.h>
#include <render/tc_render_target.h>
#include <render/tc_viewport.h>

namespace termin::player {

    void PlayerSession::start(const std::function<void()>& load_modules,
                              const std::function<Controller()>& create_controller) {
        if (engine.has_runtime_session()) {
            throw std::logic_error("player cannot take over an active RuntimeSession");
        }
        load_modules();
        auto controller = create_controller();
        started = controller ? engine.begin_session(std::move(*controller)) : engine.begin_session();
        if (!started) {
            throw std::runtime_error("EngineCore refused to start RuntimeSession");
        }
    }

    void PlayerSession::activate(const std::string& identity, tc_scene_handle entry,
                                 BackendWindow& backend, TcDisplay surface, SceneFilter filter) {
        if (!started || window || !surface.is_valid()) {
            throw std::logic_error("player activation requires a new session and a live display");
        }
        window = &backend;
        display = surface;
        accepts = std::move(filter);
        world = WorldContext::require_from_scene(entry, "player entry scene");
        if (!world.transition_to(identity, SceneResourcePolicy::skip())) {
            throw std::runtime_error("RuntimeSession refused entry scene '" + identity + "'");
        }
        // Commit at the normal safe point before exposing the automation facade.
        engine.tick_and_render(0.0);
        if (!tc_scene_handle_eq(world.primary_scene(), entry) ||
            tc_scene_get_mode(entry) != TC_SCENE_MODE_PLAY) {
            throw std::runtime_error("failed to activate entry scene '" + identity + "'");
        }
        reconcile_active_scene();
    }

    PlayerSession::Primary PlayerSession::primary() const {
        std::lock_guard lock(publication);
        return current;
    }

    void PlayerSession::reconcile_active_scene() {
        const auto primary = world.primary_scene();
        if (!tc_scene_handle_valid(primary)) {
            throw std::runtime_error("RuntimeSession has no published primary scene");
        }
        // This is the only writer. Concurrent facade readers see one complete
        // snapshot, and no lock is held during input or project callbacks.
        const auto& mounted = engine.render_topology.viewports(primary);
        // Rollback can restore the same scene with freshly mounted viewports.
        if (tc_scene_handle_eq(current.scene, primary) && !mounted.empty() &&
            tc_viewport_handle_eq(current.viewport, mounted.front())) {
            return;
        }
        const auto key = engine.scene_manager.key_of(primary);
        if (!key || key->role != SceneRole::Runtime || (accepts && !accepts(primary))) {
            throw std::runtime_error("RuntimeSession published an unmanaged primary scene");
        }
        if (!engine.render_topology.is_attached(primary)) {
            throw std::runtime_error("primary scene '" + key->identity + "' has no render attachment");
        }
        const auto viewports = mounted;
        if (viewports.empty() || !tc_viewport_handle_valid(viewports.front())) {
            throw std::runtime_error("primary scene '" + key->identity + "' has no runtime viewport");
        }
        clear_input();
        disable_unrenderable_unused_render_targets(engine.rendering_manager, viewports);
        setup_input(engine.rendering_manager, viewports);
        {
            std::lock_guard lock(publication);
            current = {primary, viewports.front(), key->identity};
        }
        tc_log_info("termin_player: primary scene is '%s': %zu viewport(s)",
                    key->identity.c_str(), viewports.size());
    }

    void PlayerSession::setup_input(
        RenderingManager& manager,
        const std::vector<tc_viewport_handle>& active_scene_viewports) {
        if (!display || !display->is_valid()) {
            tc_log_error("termin_player: cannot set up input without display");
            return;
        }

        tc_input_manager* router = manager.display_input_endpoint(display->handle());
        if (router == nullptr) {
            tc_log_error("termin_player: failed to create display input router");
            return;
        }

        if (window) {
            attach_window_input_display(*window, display->handle());
        }

        int active_viewports = 0;
        for (tc_viewport_handle viewport : active_scene_viewports) {
            if (!tc_viewport_handle_valid(viewport)) {
                continue;
            }

            const char* raw_mode = tc_viewport_get_input_mode(viewport);
            std::string mode = raw_mode && raw_mode[0] != '\0' ? raw_mode : "simple";
            if (mode == "none" || mode == "editor") {
                continue;
            }
            const char* viewport_name = tc_viewport_get_name(viewport);
            if (mode != "simple" && mode != "basic") {
                tc_log_warn("termin_player: unknown viewport input mode '%s' for viewport '%s'",
                            mode.c_str(),
                            viewport_name ? viewport_name : "");
                continue;
            }

            if (tc_viewport_get_input_manager(viewport) != nullptr) {
                ++active_viewports;
                continue;
            }

            tc_viewport_input_manager* input = tc_viewport_input_manager_new(viewport);
            if (input == nullptr) {
                tc_log_error("termin_player: failed to create input manager for viewport '%s'",
                             viewport_name ? viewport_name : "");
                continue;
            }
            viewport_input_managers.push_back(input);
            ++active_viewports;
        }

        tc_log_info("termin_player: input configured for %d viewport(s)", active_viewports);
    }

    void PlayerSession::clear_input() {
        if (window) {
            if (display && display->is_valid()) {
                tc_display_dispatch_focus_lost(display->handle());
                tc_display_set_input_platform_services(display->handle(), nullptr);
            }
            attach_window_input_display(*window, TC_DISPLAY_HANDLE_INVALID);
        }
        for (tc_viewport_input_manager* input : viewport_input_managers) {
            tc_viewport_input_manager_free(input);
        }
        viewport_input_managers.clear();
    }

    void PlayerSession::disable_unrenderable_unused_render_targets(
        RenderingManager& manager,
        const std::vector<tc_viewport_handle>& active_scene_viewports) {
        std::vector<tc_render_target_handle> viewport_targets;
        viewport_targets.reserve(active_scene_viewports.size());
        for (tc_viewport_handle viewport : active_scene_viewports) {
            tc_render_target_handle rt = tc_viewport_get_render_target(viewport);
            if (tc_render_target_handle_valid(rt)) {
                viewport_targets.push_back(rt);
            }
        }

        for (tc_render_target_handle rt : manager.managed_render_targets()) {
            if (!tc_render_target_handle_valid(rt)) {
                continue;
            }
            bool used_by_viewport = std::any_of(
                viewport_targets.begin(), viewport_targets.end(), [rt](tc_render_target_handle candidate) {
                    return tc_render_target_handle_eq(candidate, rt);
                });
            if (used_by_viewport) {
                continue;
            }
            if (tc_render_target_get_camera(rt) != nullptr &&
                tc_pipeline_handle_valid(tc_render_target_get_pipeline(rt))) {
                continue;
            }
            tc_render_target_set_enabled(rt, false);
            const char* name = tc_render_target_get_name(rt);
            tc_log_warn("termin_player: disabled unused render target '%s' because it has no camera or pipeline",
                        name ? name : "");
        }
    }

    void PlayerSession::sync_surface_size() {
        if (!window || !display) {
            return;
        }
        auto [width, height] = window->framebuffer_size();
        if (width <= 0 || height <= 0) {
            return;
        }
        auto [current_width, current_height] = display->get_size();
        if (width == current_width && height == current_height) {
            return;
        }
        if (!display->resize(width, height)) {
            tc_log_error("termin_player: display surface resize failed");
        }
    }

    void PlayerSession::poll(const std::function<void()>& drain) {
        reconcile_active_scene();
        if (window->poll_events_until_shortcut(window_key_code(WindowKey::F12),
                                               WindowModifierShift | WindowModifierControl)) {
            window->set_should_close(true);
            return;
        }
        sync_surface_size();
        if (automation.take_if_ready([this] { return world.scene_load_status().state; })) {
            drain();
        }
    }

    bool PlayerSession::present() {
        if (!window->presentable())
            return false;
        window->present(tgfx::TextureHandle{display->color_texture_id()});
        return true;
    }

    void PlayerSession::require_current_scene() const {
        if (!window || !display || !display->is_valid() || !display->enabled())
            throw std::runtime_error("Player has no active display");
        if (!tc_scene_alive(current.scene) || !tc_scene_handle_eq(current.scene, world.primary_scene()) ||
            world.scene_load_status().transition == SceneTransitionState::Pending)
            throw std::runtime_error("Player primary scene changed or is switching");
    }

    void PlayerSession::require_frame() const {
        if (!display->is_valid() || !engine.rendering_manager.has_cached_presentation(display->handle()) ||
            display->get_size() != window->framebuffer_size())
            throw std::runtime_error("Player display was not composited for this frame");
        for (auto view = display->first_viewport(); tc_viewport_handle_valid(view);
             view = tc_viewport_get_display_next(view)) {
            if (tc_scene_handle_eq(tc_viewport_get_scene(view), current.scene) && tc_viewport_get_enabled(view) &&
                tc_render_target_get_enabled(tc_viewport_get_render_target(view)))
                return;
        }
        throw std::runtime_error("Player display has no enabled viewport for the primary scene");
    }

    bool PlayerSession::step(double interval, bool render, const std::function<void()>& drain) {
        if (!window || engine.is_running())
            throw std::logic_error("manual step requires an idle, activated Player");
        if (!std::isfinite(interval) || interval < 0)
            throw std::invalid_argument("dt must be finite and non-negative");
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        EngineHostFrameScope frame(cadence.observe(std::chrono::duration<double, std::milli>(now).count()));
        poll(drain);
        if (window->should_close())
            return false;
        dt.store(interval);
        if (render) {
            engine.scene_manager.request_render();
            if (!engine.tick_and_render(interval))
                throw std::runtime_error("Player skipped a requested frame");
        } else {
            // tick() returns whether a draw was requested, not whether the update succeeded.
            engine.tick(interval);
        }
        // Unlike run(), the caller can send input before the next poll.
        reconcile_active_scene();
        if (render) {
            require_frame();
            present();
        }
        return true;
    }

    void PlayerSession::render() {
        require_current_scene();
        if (engine.is_running())
            throw std::logic_error("manual render requires an idle Player");
        sync_surface_size();
        engine.rendering_manager.render_pending(true);
        require_current_scene();
        require_frame();
        present();
    }

    void PlayerSession::run(const std::function<void()>& drain,
                            const std::function<bool()>& interrupted, int frame_limit) {
        if (!window || !tc_scene_handle_valid(current.scene)) {
            throw std::logic_error("player must be activated before run");
        }
        int presented = 0;
        bool stop = false;
        const auto poll_events = [&] {
            if (interrupted() || (frame_limit > 0 && presented >= frame_limit)) {
                stop = true;
                return;
            }
            poll(drain);
        };
        const auto should_continue = [&] { return !stop && !window->should_close() && !interrupted(); };
        auto connection = engine.attach_loop_client(EngineLoopClient{
            .poll_events = poll_events,
            .should_continue = should_continue,
            .on_shutdown = [] {},
            .before_frame = [this](double interval) { dt.store(interval); },
            .after_frame = [&] {
                if (engine.last_frame_rendered() && present() && frame_limit > 0)
                    ++presented;
            },
            .wait_for_presentation = [&] {
                EngineFrameFeedback feedback;
                if (frame_limit > 0 && presented >= frame_limit)
                    return feedback;
                using clock = std::chrono::steady_clock;
                const auto start = clock::now();
                // A covered surface can withhold readiness indefinitely.
                // Keep handling input, automation and shutdown on the owner thread.
                while (!window->presentable() && engine.is_running() && should_continue()) {
                    window->wait_for_events(0.05);
                    poll_events();
                }
                feedback.resumed = clock::now() - start > std::chrono::milliseconds(100);
                if (const auto timing = window->take_presentation_timing()) {
                    feedback.refresh_interval = timing->refresh_interval;
                    feedback.ready_interval = timing->ready_interval;
                }
                return feedback;
            },
        });
        // The connection owns all callbacks, including presentation. Its
        // destructor detaches them before the captures leave scope.
        engine.scene_manager.request_render();
        engine.run();
    }

    bool PlayerSession::end() {
        if (!started) {
            return true;
        }
        clear_input();
        window = nullptr;
        display.reset();
        accepts = {};
        started = false;
        const bool clean = engine.end_session();
        world = {};
        std::lock_guard lock(publication);
        current = {};
        return clean;
    }

} // namespace termin::player
