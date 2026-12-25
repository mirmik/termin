// engine_core.hpp - Core engine runtime
//
// EngineCore owns SceneManager and RenderingManager.
// Editor connects to EngineCore rather than owning managers directly.
#pragma once

#include "termin/engine/termin_engine_api.hpp"
#include "termin/engine/world_controller.hpp"
#include "termin/render/rendering_manager.hpp"
#include "termin/scene/scene_manager.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>

namespace termin {

    namespace engine_detail {
        struct EngineLoopState;
        struct EngineFrameCompletionState;
        class RuntimeSession;
        class SceneLoader;
    } // namespace engine_detail

    // All deadlines use the host monotonic clock in seconds. A service deadline
    // wakes polling, but does not request a simulation update or a frame.
    struct TERMIN_ENGINE_API EngineLoopPlan {
        bool immediate_work = false;
        bool frame_requested = false;
        bool continuous_update = false;
        std::optional<double> next_deadline;
    };

    struct EngineFrameFeedback {
        double refresh_interval = 0.0; // seconds, zero if unknown
        double ready_interval = 0.0;
        bool resumed = false;
    };

    // Complete external integration required by EngineCore::run(). Keeping these
    // callbacks in one value prevents frontends from exposing a partially attached
    // loop client.
    struct TERMIN_ENGINE_API EngineLoopClient {
        std::function<void()> poll_events;
        std::function<bool()> should_continue;
        std::function<void()> on_shutdown;
        // Either all three planning callbacks are provided, or the host uses
        // the explicit frame-driven contract (player and legacy external hosts).
        std::function<EngineLoopPlan(double)> plan_work;
        std::function<void(std::optional<double>)> wait_until;
        // May be invoked from a producer. Signal a persistent event even
        // before wait_until starts. Do not call back into the engine here.
        std::function<void()> wake;
        // Both loop variants report their frame interval after polling, before the tick.
        std::function<void(double)> before_frame;
        std::function<void()> after_frame;
        // Injectable monotonic clock for deterministic scheduling tests. When
        // empty the native steady clock is used, matching platform wait_until.
        std::function<double()> monotonic_time;
        // Frame-driven hosts may dispatch events while awaiting the previous
        // presentation. Runs outside the completed frame, before the FPS cap.
        std::function<EngineFrameFeedback()> wait_for_presentation;
    };

    // Cadence observed by a frontend that owns the application frame loop.
    // start_time_ms must use a monotonic clock. A zero interval means that the
    // host intentionally reset cadence (for example after a surface/lifecycle
    // gap), so the first resumed frame is not classified as a hitch.
    struct TERMIN_ENGINE_API EngineHostFrameCadence {
        double start_time_ms = 0.0;
        double interval_ms = 0.0;
        double target_interval_ms = 0.0;
        double deadline_lateness_ms = 0.0;
        int missed_intervals = 0;
    };

    // Stateful cadence observer for externally-driven hosts such as Android
    // Choreographer and OpenXR. reset() makes the next frame neutral after a
    // lifecycle/session gap instead of reporting the pause as a hitch.
    class TERMIN_ENGINE_API EngineHostFrameCadenceTracker {
    public:
        EngineHostFrameCadence observe(double start_time_ms, double target_interval_ms = 0.0) noexcept;
        void reset() noexcept;

    private:
        double _previous_start_time_ms = 0.0;
        double _scheduled_start_time_ms = 0.0;
        double _target_interval_ms = 0.0;
        bool _has_previous = false;
    };

    // Move-only owner of one native profiler frame. Externally-driven frontends
    // use this around all host work that belongs to a frame, including input and
    // presentation. EngineCore::run() uses the same primitive internally.
    //
    // The scope is inert when no capture subscriber is active. Nested scopes are
    // rejected and logged; a scope never closes a frame opened by another owner.
    class TERMIN_ENGINE_API EngineHostFrameScope {
    public:
        explicit EngineHostFrameScope(const EngineHostFrameCadence& cadence) noexcept;
        ~EngineHostFrameScope();

        EngineHostFrameScope(const EngineHostFrameScope&) = delete;
        EngineHostFrameScope& operator=(const EngineHostFrameScope&) = delete;
        EngineHostFrameScope(EngineHostFrameScope&& other) noexcept;
        EngineHostFrameScope& operator=(EngineHostFrameScope&& other) noexcept;

        bool active() const noexcept {
            return _frame_number >= 0;
        }
        explicit operator bool() const noexcept {
            return active();
        }

    private:
        void finish() noexcept;

        int _frame_number = -1;
    };

    // Move-only lifetime handle for an attached EngineLoopClient. Destruction or
    // detach() removes the whole client. The weak state reference makes a handle
    // harmless when it outlives its EngineCore.
    class TERMIN_ENGINE_API EngineLoopClientConnection {
    public:
        EngineLoopClientConnection() = default;
        ~EngineLoopClientConnection();

        EngineLoopClientConnection(const EngineLoopClientConnection&) = delete;
        EngineLoopClientConnection& operator=(const EngineLoopClientConnection&) = delete;
        EngineLoopClientConnection(EngineLoopClientConnection&& other) noexcept;
        EngineLoopClientConnection& operator=(EngineLoopClientConnection&& other) noexcept;

        void detach() noexcept;
        bool connected() const noexcept;
        explicit operator bool() const noexcept {
            return connected();
        }

    private:
        friend class EngineCore;
        EngineLoopClientConnection(std::weak_ptr<engine_detail::EngineLoopState> state, std::uint64_t generation);

        std::weak_ptr<engine_detail::EngineLoopState> _state;
        std::uint64_t _generation = 0;
    };

    // Move-only lifetime handle for one host-frame completion callback. The
    // callback runs on the EngineCore frame thread immediately after the owned
    // EngineHostFrameScope has closed. A callback already copied by run() remains
    // alive until that run finishes, so its captures must be safe for the complete
    // run lifetime.
    class TERMIN_ENGINE_API EngineFrameCompletionConnection {
    public:
        EngineFrameCompletionConnection() = default;
        ~EngineFrameCompletionConnection();

        EngineFrameCompletionConnection(const EngineFrameCompletionConnection&) = delete;
        EngineFrameCompletionConnection& operator=(const EngineFrameCompletionConnection&) = delete;
        EngineFrameCompletionConnection(EngineFrameCompletionConnection&& other) noexcept;
        EngineFrameCompletionConnection& operator=(EngineFrameCompletionConnection&& other) noexcept;

        void detach() noexcept;
        bool connected() const noexcept;
        explicit operator bool() const noexcept {
            return connected();
        }

    private:
        friend class EngineCore;
        EngineFrameCompletionConnection(std::weak_ptr<engine_detail::EngineFrameCompletionState> state,
                                        std::uint64_t generation);

        std::weak_ptr<engine_detail::EngineFrameCompletionState> _state;
        std::uint64_t _generation = 0;
    };

    // EngineCore - owns SceneManager and RenderingManager
    class TERMIN_ENGINE_API EngineCore {
    public:
        enum class SessionMode { Rendered, SimulationOnly };

        SceneManager scene_manager;
        RenderTopology render_topology;
        RenderingManager rendering_manager;

    private:
        std::shared_ptr<engine_detail::EngineLoopState> _loop_state;
        std::shared_ptr<engine_detail::EngineFrameCompletionState> _frame_completion_state;
        friend class engine_detail::RuntimeSession;
        std::unique_ptr<engine_detail::SceneLoader> _scene_loader;
        std::unique_ptr<engine_detail::RuntimeSession> _runtime_session;
        std::atomic<double> _target_fps{0.0};
        bool _profile_ui = false;
        bool _shutdown = false;
        bool _last_frame_rendered = false;
        enum class SessionOperation {
            Idle,
            Beginning,
            Ending,
            LoadingInitial,
            SwitchingPrimary,
        };
        SessionOperation _session_operation = SessionOperation::Idle;

        bool begin_session_owned(WorldControllerInstance&& controller, SessionMode mode);
        bool session_mutation_is_safe() const noexcept;
        void run_frame_driven(const EngineLoopClient& client,
                              const std::shared_ptr<std::function<void()>>& frame_completion);
        void run_planned(const EngineLoopClient& client,
                         const std::shared_ptr<std::function<void()>>& frame_completion);

    public:
        EngineCore();
        ~EngineCore();

        // Disable copy
        EngineCore(const EngineCore&) = delete;
        EngineCore& operator=(const EngineCore&) = delete;

        // --- Configuration ---
        // Zero disables the software frame limiter. Positive values cap the
        // main-loop cadence independently from the presentation mode (VSync).
        void set_target_fps(double fps);
        double target_fps() const {
            return _target_fps.load();
        }

        // Include frontend work in the UI subtree without changing frame timing.
        // Frame-driven clients poll inside the frame. Planned clients poll outside
        // it and contribute before_frame and after_frame to UI instead.
        void set_profile_ui(bool v) {
            _profile_ui = v;
        }
        bool profile_ui() const {
            return _profile_ui;
        }

        // Attach the complete external loop integration as one atomic operation.
        // Throws std::invalid_argument for an incomplete client and
        // std::logic_error while another client is attached or the loop is active.
        [[nodiscard]] EngineLoopClientConnection attach_loop_client(EngineLoopClient client);

        // Attach one frame-thread callback used by optional host services that
        // consume completed profiler frames. The callback is outside the profiler
        // frame scope and therefore cannot observe a half-written frame.
        [[nodiscard]] EngineFrameCompletionConnection attach_frame_completion_callback(std::function<void()> callback);

        // --- Main loop ---
        // Advance world state and RuntimeSession requests without invoking rendering.
        // Returns whether the scene manager requested a render for this frame.
        bool tick(double dt);

        // Run one frame: scene tick, RenderingManager render, after_render callback.
        // Returns true if rendering happened.
        bool tick_and_render(double dt);
        bool last_frame_rendered() const noexcept { return _last_frame_rendered; }

        // Run blocking main loop. Calls poll_events and tick_and_render, applying
        // target_fps as a software limit when it is greater than zero.
        // Requires an attached loop client. Returns when should_continue returns
        // false or stop() is called.
        void run();

        // Request exit and interrupt the frame limiter. A frame already
        // started finishes normally. Wait for run() to return before reuse.
        void stop();

        // False once stop was requested, including while callbacks unwind.
        bool is_running() const;

        // Begin one EngineCore-owned world run. The no-argument overload is a
        // real session without a project controller. The owning overload
        // consumes a valid instance only after all preconditions pass.
        bool begin_session();
        bool begin_session(WorldControllerInstance&& controller);
        // SimulationOnly runs the same scenes and controllers without attaching
        // a primary scene to rendering or requesting its frame resources.
        bool begin_session(SessionMode mode);
        bool begin_session(WorldControllerInstance&& controller, SessionMode mode);
        bool end_session();

        // Opt in once per active session. Fill only the borrowed private scene,
        // throw on failure, and cooperate with cancellation during end_session.
        using SceneLoadProvider = std::function<void(const SceneKey&, tc_scene_handle, std::stop_token)>;
        enum class SceneLoadExecution { Inline, Background };
        // A language host can drop its interpreter lock strictly around join().
        // Cancellation is requested before this call, cleanup follows on return.
        using SceneWorkerJoin = void (*)(std::jthread&);
        // The source host can extend automatic collection at the safe point.
        // Optional CPU work receives no scene and returns a publication for
        // the next safe point. Only the owner may access mutable registries.
        using ScenePublication = std::function<void()>;
        using SceneResourceWork = std::function<ScenePublication(std::stop_token)>;
        using SceneResourcePlanner = std::function<SceneResourceWork(tc_scene_handle, ResourceSet&)>;
        bool set_scene_load_provider(SceneLoadProvider provider, SceneLoadExecution execution,
                                     std::vector<tc_scene_ext_type_id> extensions = {},
                                     SceneWorkerJoin join = nullptr,
                                     SceneResourcePlanner planner = {});
        // The initial scene is filled synchronously with a WorldContext. A one-shot
        // provider can supply an unsaved document without replacing the file loader.
        tc_scene_handle load_initial_scene(const std::string& identity, SceneLoadProvider populate = {});
        // Only instances created by this session. Manually bound scenes stay external.
        std::vector<tc_scene_handle> runtime_scenes() const;
        bool bind_runtime_scene(tc_scene_handle scene);
        bool unbind_runtime_scene(tc_scene_handle scene);
        bool has_runtime_session() const noexcept {
            return _runtime_session != nullptr;
        }

        // Finalize engine-owned scenes and rendering resources. Hosts must call
        // this after their scene/display integrations are detached and before
        // destroying a graphics device borrowed by RenderEngine. Idempotent;
        // returns false when called while the main loop is still running.
        bool shutdown();
    };

} // namespace termin
