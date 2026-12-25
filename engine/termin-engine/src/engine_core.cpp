// engine_core.cpp - EngineCore implementation
#include "termin/engine/engine_core.hpp"
#include "frame_cadence.hpp"
#include "scene_load_worker.hpp"
#include "scene_shader_preparation.hpp"
#include <core/tc_scene_render_state.h>
#include <termin/engine/scene_resources.hpp>
#include <termin/render/baked_lighting.hpp>
#include <termin/render/lighting_pixels.hpp>
#include <termin/render/mesh_upload_selection.hpp>
#include "scene_upload_preparation.hpp"
#include "world_context_internal.hpp"
#include <tcbase/profiler_scope.hpp>
#include <tcbase/resource_load_scope.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

extern "C" {
#include "tc_profiler.h"
#include <tcbase/tc_log.h>
}

namespace termin {

    EngineHostFrameCadence EngineHostFrameCadenceTracker::observe(double start_time_ms,
                                                                  double target_interval_ms) noexcept {
        if (_has_previous && std::abs(target_interval_ms - _target_interval_ms) > 1e-9) {
            _scheduled_start_time_ms = _previous_start_time_ms + target_interval_ms;
        }
        const engine_detail::FrameCadenceObservation observation =
            engine_detail::observe_frame_start(start_time_ms,
                                               _previous_start_time_ms,
                                               _has_previous ? _scheduled_start_time_ms : start_time_ms,
                                               target_interval_ms,
                                               _has_previous);
        _previous_start_time_ms = start_time_ms;
        _scheduled_start_time_ms = observation.next_scheduled_start_ms;
        _target_interval_ms = target_interval_ms;
        _has_previous = true;
        return EngineHostFrameCadence{
            observation.start_time_ms,
            observation.interval_ms,
            observation.target_interval_ms,
            observation.deadline_lateness_ms,
            observation.missed_intervals,
        };
    }

    void EngineHostFrameCadenceTracker::reset() noexcept {
        _previous_start_time_ms = 0.0;
        _scheduled_start_time_ms = 0.0;
        _target_interval_ms = 0.0;
        _has_previous = false;
    }

    EngineHostFrameScope::EngineHostFrameScope(const EngineHostFrameCadence& cadence) noexcept {
        if (!tc_profiler_frame_capture_enabled()) {
            return;
        }
        if (!std::isfinite(cadence.start_time_ms) || cadence.start_time_ms < 0.0 ||
            !std::isfinite(cadence.interval_ms) || cadence.interval_ms < 0.0 ||
            !std::isfinite(cadence.target_interval_ms) || cadence.target_interval_ms < 0.0 ||
            !std::isfinite(cadence.deadline_lateness_ms) || cadence.deadline_lateness_ms < 0.0 ||
            cadence.missed_intervals < 0) {
            tc_log(TC_LOG_ERROR, "[EngineHostFrameScope] Refusing invalid frame cadence");
            return;
        }
        if (tc_profiler_current_frame() != nullptr) {
            tc_log(TC_LOG_ERROR, "[EngineHostFrameScope] Refusing nested host frame scope");
            return;
        }

        const tc_profiler_frame_info frame_info{
            cadence.start_time_ms,
            cadence.interval_ms,
            cadence.target_interval_ms,
            cadence.deadline_lateness_ms,
            cadence.missed_intervals,
        };
        tc_profiler_begin_frame_with_info(&frame_info);
        const tc_frame_profile* current = tc_profiler_current_frame();
        if (!current) {
            tc_log(TC_LOG_ERROR, "[EngineHostFrameScope] Profiler did not open the requested frame");
            return;
        }
        _frame_number = current->frame_number;
    }

    EngineHostFrameScope::~EngineHostFrameScope() {
        finish();
    }

    EngineHostFrameScope::EngineHostFrameScope(EngineHostFrameScope&& other) noexcept
        : _frame_number(std::exchange(other._frame_number, -1)) {}

    EngineHostFrameScope& EngineHostFrameScope::operator=(EngineHostFrameScope&& other) noexcept {
        if (this != &other) {
            finish();
            _frame_number = std::exchange(other._frame_number, -1);
        }
        return *this;
    }

    void EngineHostFrameScope::finish() noexcept {
        if (_frame_number < 0) {
            return;
        }
        const tc_frame_profile* current = tc_profiler_current_frame();
        if (!current) {
            tc_log(TC_LOG_ERROR,
                   "[EngineHostFrameScope] Owned profiler frame %d was ended outside its host scope",
                   _frame_number);
        } else if (current->frame_number != _frame_number) {
            tc_log(TC_LOG_ERROR,
                   "[EngineHostFrameScope] Refusing to close foreign profiler frame %d; expected %d",
                   current->frame_number,
                   _frame_number);
        } else {
            tc_profiler_end_frame();
        }
        _frame_number = -1;
    }

    namespace engine_detail {

        enum class LoopPhase { Idle, Running, Stopping };

        struct EngineLoopState {
            mutable std::mutex mutex;
            std::condition_variable frame_wait;
            std::optional<EngineLoopClient> client;
            std::uint64_t generation = 0;
            std::atomic<LoopPhase> phase{LoopPhase::Idle};
            bool polling = false;
            std::thread::id polling_thread;
            SceneUploadPoller uploads;
            std::unordered_set<tc_resource_load_ticket*> frame_loads;
            std::uint64_t load_generation = 0;
            std::atomic<bool> resources_ready{false};

            bool active() const {
                return phase.load() != LoopPhase::Idle;
            }

            bool continue_after_poll(const EngineLoopClient& host) const {
                // Both poll_events and should_continue can stop or detach.
                if (phase.load() != LoopPhase::Running || !host.should_continue())
                    return false;
                return phase.load() == LoopPhase::Running;
            }

            // A stop cancels the software FPS wait, but the client still
            // owns run() until all its callbacks have unwound.
            void request_stop_locked() {
                if (phase.load() == LoopPhase::Running) {
                    phase.store(LoopPhase::Stopping);
                    frame_wait.notify_one();
                }
            }

            void forget_frame_loads_locked() {
                ++load_generation;
                frame_loads.clear();
                resources_ready.store(false);
            }
        };

        struct FrameLoad {
            std::weak_ptr<EngineLoopState> loop;
            tc_resource_load_ticket* ticket;
            std::uint64_t generation;

            static void complete(tc_resource_load_result result, void* user) noexcept {
                std::unique_ptr<FrameLoad> load(static_cast<FrameLoad*>(user));
                const auto state = load->loop.lock();
                if (!state) return;
                try {
                    std::function<void()> wake;
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->load_generation != load->generation) return;
                        state->frame_loads.erase(load->ticket);
                        if (result != TC_LOAD_LOADED || state->resources_ready.exchange(true)) return;
                        if (state->client) wake = state->client->wake;
                    }
                    if (wake) wake();
                } catch (...) {
                    tc_log_error("[EngineCore] Failed to wake loop after resource publication");
                }
            }

            static void observe(tc_resource_load_ticket* ticket, void* user) noexcept {
                const auto& state = *static_cast<const std::shared_ptr<EngineLoopState>*>(user);
                try {
                    FrameLoad* load;
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->frame_loads.contains(ticket)) return;
                        auto item = std::make_unique<FrameLoad>(state, ticket, state->load_generation);
                        state->frame_loads.insert(ticket);
                        load = item.release();
                    }
                    // Already published tickets can complete synchronously.
                    if (!tc_resource_load_on_complete(ticket, complete, load))
                        complete(TC_LOAD_FAILED, load);
                } catch (...) {
                    tc_log_error("[EngineCore] Failed to observe pending frame resource");
                }
            }
        };

        static void wake_loop(const std::shared_ptr<EngineLoopState>& state) {
            std::function<void()> wake;
            {
                std::lock_guard lock(state->mutex);
                if (state->client) wake = state->client->wake;
            }
            if (wake) wake();
        }

        class EngineLoopPollScope {
        public:
            explicit EngineLoopPollScope(EngineLoopState& state) noexcept
                : _state(state) {
                std::lock_guard lock(_state.mutex);
                _state.polling = true;
                _state.polling_thread = std::this_thread::get_id();
            }

            ~EngineLoopPollScope() {
                std::lock_guard lock(_state.mutex);
                _state.polling = false;
                _state.polling_thread = {};
            }

            EngineLoopPollScope(const EngineLoopPollScope&) = delete;
            EngineLoopPollScope& operator=(const EngineLoopPollScope&) = delete;

        private:
            EngineLoopState& _state;
        };

        struct EngineFrameCompletionState {
            mutable std::mutex mutex;
            std::shared_ptr<std::function<void()>> callback;
            std::uint64_t generation = 0;
        };

        class RuntimeSession {
        public:
            RuntimeSession(EngineCore& engine, WorldControllerInstance controller, EngineCore::SessionMode mode)
                : _engine(engine),
                  _controller(std::move(controller)),
                  _render_primary(mode == EngineCore::SessionMode::Rendered),
                  _context(create_world_context(_controller.native_handle(),
                      _render_primary ? SceneResourcePolicy{} : SceneResourcePolicy::skip())) {}

            tc_world_context* context() const noexcept { return _context; }

            ~RuntimeSession() {
                if (_active && !end()) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Failed to end during destruction");
                }
                invalidate_world_context(_context);
                tc_world_context_release(_context);
            }

            RuntimeSession(const RuntimeSession&) = delete;
            RuntimeSession& operator=(const RuntimeSession&) = delete;

            bool start() {
                if (_active) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Refusing repeated start");
                    return false;
                }
                if (!_context) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Cannot start without a WorldContext");
                    _controller.reset();
                    return false;
                }
                if (_controller) {
                    char message[1024] = {};
                    tc_world_controller_error_v1 error{
                        sizeof(tc_world_controller_error_v1), message, sizeof(message)};
                    if (!tc_world_controller_instance_start(
                            _controller.native_handle(), _context, &error)) {
                        tc_log(TC_LOG_ERROR,
                               "[RuntimeSession] WorldController start failed: %s",
                               message[0] ? message : "unknown lifecycle failure");
                        _controller.reset();
                        invalidate_world_context(_context);
                        return false;
                    }
                }
                _active = true;
                return true;
            }

            bool end() {
                if (!_active) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Refusing end without an active session");
                    return false;
                }
                stop_scene_requests(_context);
                if (_preparing && _preparing->extra) _preparing->extra->cancel.request_stop();
                if (_engine._scene_loader) _engine._scene_loader->stop();
                _preparing.reset();
                bool clean = true;
                release_primary_scene();
                // Detach and controller callbacks may close or replace another scene.
                // Keep exact handles until after the controller's stop and destruction.
                auto scenes = std::move(_bound_scenes);
                for (auto it = scenes.rbegin(); it != scenes.rend(); ++it) {
                    if (!unbind_world_context_scene(_context, *it)) clean = false;
                }
                if (_controller) {
                    char message[1024] = {};
                    tc_world_controller_error_v1 error{
                        sizeof(tc_world_controller_error_v1), message, sizeof(message)};
                    if (!tc_world_controller_instance_stop(_controller.native_handle(), &error)) {
                        tc_log(TC_LOG_ERROR,
                               "[RuntimeSession] WorldController stop failed: %s",
                               message[0] ? message : "unknown lifecycle failure");
                        clean = false;
                    }
                }
                invalidate_world_context(_context);
                if (_controller) {
                    if (!_controller.reset()) {
                        clean = false;
                    }
                }
                for (auto it = scenes.rbegin(); it != scenes.rend(); ++it) {
                    const auto scene = *it;
                    // Closing one instance may close another or reuse its key.
                    // Never infer ownership from a name or from the runtime role.
                    if (owns(scene)) {
                        try {
                            if (!_engine.scene_manager.close_scene(scene)) clean = false;
                        } catch (...) {
                            tc_log_error("[RuntimeSession] Failed to close owned scene (%u,%u)",
                                         scene.index, scene.generation);
                            clean = false;
                        }
                    }
                }
                _engine._scene_loader.reset();
                _active = false;
                return clean;
            }

            bool bind_scene(const SceneKey& key, tc_scene_handle scene,
                            const SceneRegistration* registration = nullptr) {
                if (!_active) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Cannot bind a scene before session start");
                    return false;
                }
                const auto existing = std::find_if(
                    _bound_scenes.begin(), _bound_scenes.end(), [scene](tc_scene_handle bound) {
                        return tc_scene_handle_eq(bound, scene);
                    });
                if (existing != _bound_scenes.end()) {
                    return true;
                }
                try {
                    _bound_scenes.reserve(_bound_scenes.size() + 1);
                    if (!bind_world_context_scene(_context, key.identity, scene, registration)) return false;
                    _bound_scenes.push_back(scene);
                    return true;
                } catch (...) {
                    tc_log_error("[RuntimeSession] Could not bind scene '%s'", key.identity.c_str());
                    return false;
                }
            }

            bool unbind_scene(tc_scene_handle scene) {
                const auto existing = std::find_if(
                    _bound_scenes.begin(), _bound_scenes.end(), [scene](tc_scene_handle bound) {
                        return tc_scene_handle_eq(bound, scene);
                    });
                if (existing == _bound_scenes.end()) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Scene is not bound to this session");
                    return false;
                }
                if (owns(scene)) {
                    tc_log_error("[RuntimeSession] Close a session-owned scene through its manager");
                    return false;
                }
                if (tc_scene_handle_eq(tc_world_context_primary_scene(_context), scene)) {
                    tc_log(TC_LOG_ERROR,
                           "[RuntimeSession] Cannot unbind the primary scene; switch it or end the session first");
                    return false;
                }
                forget_scene(scene);
                _bound_scenes.erase(existing);
                return unbind_world_context_scene(_context, scene);
            }

            void on_scene_destroying(tc_scene_handle scene) noexcept {
                const auto existing = std::find_if(
                    _bound_scenes.begin(), _bound_scenes.end(), [scene](tc_scene_handle bound) {
                        return tc_scene_handle_eq(bound, scene);
                    });
                if (existing == _bound_scenes.end()) {
                    return;
                }
                forget_scene(scene);
                _bound_scenes.erase(existing);
                if (!unbind_world_context_scene(_context, scene)) {
                    tc_log(TC_LOG_ERROR, "[RuntimeSession] Failed to unbind a scene before destruction");
                }
            }

            bool owns(tc_scene_handle scene) const noexcept {
                return _engine.scene_manager.belongs_to_session(scene, tc_world_context_generation(_context));
            }

            std::vector<tc_scene_handle> owned_scenes() const {
                std::vector<tc_scene_handle> scenes;
                for (auto scene : _bound_scenes)
                    if (owns(scene)) scenes.push_back(scene);
                return scenes;
            }

            // The same handoff commits startup, inline and worker loads. Failure
            // leaves the job solely responsible for destroying its pool allocation.
            tc_scene_handle accept(const SceneKey& key, SceneLoader::Job& job) {
                const auto scene = job.scene;
                if (job.failure) std::rethrow_exception(job.failure);
                if (!tc_scene_alive(scene) || tc_scene_can_attach(scene) ||
                    tc_scene_get_mode(scene) != TC_SCENE_MODE_INACTIVE || _engine.scene_manager.has_scene(key))
                    throw std::runtime_error("invalid loaded scene or occupied runtime key");
                const SceneRegistration registration{_engine.scene_manager, key, &job};
                if (!bind_scene(key, scene, &registration))
                    throw std::runtime_error("registration or world binding failed");
                job.scene = TC_SCENE_HANDLE_INVALID;
                return scene;
            }

            bool can_load_initial() const {
                return _bound_scenes.empty() && scene_request(_context).state != SceneLoadState::Loading;
            }

            bool has_pending_work() const {
                return world_context_has_pending_request(_context) ||
                       (_preparing && _preparing->ready()) ||
                       (_engine._scene_loader && _engine._scene_loader->ready());
            }

            bool has_gpu_work() const {
                return _preparing && (_preparing->next == Preparation::Stage::Shaders ||
                                      _preparing->uploads.pending() || _preparing->pipelines.pending());
            }

            void process_primary_scene_request() {
                auto* loader = _engine._scene_loader.get();
                auto job = loader ? loader->take() : nullptr;
                if (_preparing && !_preparing->ready() && !has_gpu_work()) return;
                // Keep the roots and, for new scenes, the private allocation
                // alive through registration and the entire switch transaction.
                auto prepared = std::move(_preparing);
                if (prepared) job = std::move(prepared->job);
                auto request = prepared ? std::move(prepared->request) :
                               job ? std::move(job->request) : take_world_context_primary_request(_context);
                if (!request.id) return;
                tc_scene_handle candidate = request.scene;
                bool registered_here = false;
                auto fail = [&](const char* reason) {
                    tc_log_error("[RuntimeSession] Scene '%s' request %llu failed: %s", request.identity.c_str(),
                                 (unsigned long long)request.id, reason);
                    const auto status = scene_request(_context);
                    const bool discard = registered_here && !status.explicit_preload &&
                                         !tc_scene_handle_eq(tc_world_context_primary_scene(_context), candidate);
                    finish_scene_request(_context, request.id, reason, discard || tc_scene_handle_valid(request.replaced));
                    if (discard && owns(candidate) && scene_is_registered_runtime(request.identity, candidate))
                        _engine.scene_manager.close_scene(candidate);
                };
                try {
                    const SceneKey key{request.identity, SceneRole::Runtime};
                    auto& manager = _engine.scene_manager;
                    if (!prepared && !job && !tc_scene_handle_valid(candidate)) {
                        candidate = manager.get_scene(key);
                        if (tc_scene_handle_valid(request.replaced)) {
                            if (!can_replace(request.replaced) ||
                                (tc_scene_handle_valid(candidate) && !tc_scene_handle_eq(candidate, request.replaced)))
                                throw std::runtime_error("invalid session scene replacement");
                            candidate = TC_SCENE_HANDLE_INVALID;
                        }
                        if (tc_scene_handle_valid(candidate)) {
                            if (!bind_scene(key, candidate))
                                throw std::runtime_error("world binding failed");
                            request.scene = candidate;
                        } else {
                            if (!loader) throw std::runtime_error("no scene load provider for this session");
                            job = std::make_unique<SceneLoader::Job>(request, tc_world_context_generation(_context));
                            if (!tc_scene_alive(job->scene))
                                throw std::runtime_error("could not allocate scene for loading");
                            job = loader->submit(key, std::move(job));
                            if (!job) return;
                        }
                    }
                    if (job) {
                        if (job->failure) std::rethrow_exception(job->failure);
                        candidate = job->scene;
                    }
                    if (!valid_target(request, candidate, job.get()))
                        throw std::runtime_error("target changed or is no longer inactive");

                    if (!prepared) {
                        prepared = prepare_resources(request, candidate, job.get());
                        if (prepared && !prepared->ready()) {
                            if (prepared->resources.status() == TC_LOAD_PENDING) {
                                prepared->resources.on_complete([weak = std::weak_ptr(_engine._loop_state)](auto) {
                                    if (auto state = weak.lock()) wake_loop(state);
                                });
                            }
                            // Completion can race the decision to subscribe.
                            if (!prepared->ready()) {
                                prepared->job = std::move(job);
                                _preparing = std::move(prepared);
                                return;
                            }
                        }
                    }
                    if (prepared) {
                        auto completed = prepared->extra && prepared->extra->done.load(std::memory_order_acquire)
                            ? std::move(prepared->extra) : nullptr;
                        if (completed && completed->failure) std::rethrow_exception(completed->failure);
                        auto result = prepared->resources.status();
                        if (result == TC_LOAD_CANCELLED) {
                            cancel_scene_request(_context, request.id);
                            return;
                        }
                        if (result != TC_LOAD_LOADED) {
                            fail(prepared->resources.error());
                            return;
                        }
                        if (completed && completed->publish) {
                            const tc::ProfilerScope scope("Scene resource publication", tc_profiler_enabled());
                            completed->publish();
                            if (!valid_target(request, candidate, job.get()))
                                throw std::runtime_error("target changed during resource publication");
                        }
                    }
                    // A simulation can explicitly preload CPU data. It never
                    // needs to prepare graphics programs, pipelines or uploads.
                    if (prepared && _render_primary) {
                        auto& rendering = _engine.rendering_manager;
                        auto* engine = rendering.render_engine_if_created() ? rendering.render_engine() : nullptr;
                        auto* device = engine ? engine->tgfx2_device() : nullptr;
                        const auto roots = prepared->resources.roots().entries();
                        EngineCore::SceneResourceWork work;
                        if (prepared->next == Preparation::Stage::Lightmaps) {
                            // Material slots and direct textures are already resident.
                            // Shader and mesh selection need the derived UV geometry.
                            prepared->uploads.select_textures(device, roots);
                            work = plan_lightmaps(candidate, prepared->resources);
                            prepared->next = work ? Preparation::Stage::WaitingForLightmaps
                                                  : Preparation::Stage::Shaders;
                        } else if (prepared->next == Preparation::Stage::WaitingForLightmaps && !prepared->extra) {
                            prepared->next = Preparation::Stage::Shaders;
                        }
                        if (prepared->next == Preparation::Stage::Shaders) {
                            if (_shaders.plan(rendering, candidate, prepared->pipelines, prepared->selection, work))
                                prepared->next = Preparation::Stage::Done;
                            if (!valid_target(request, candidate, job.get()))
                                throw std::runtime_error("target changed during shader selection");
                            if (prepared->next == Preparation::Stage::Done)
                                work = plan_mesh_bounds(candidate, *prepared, std::move(work));
                        }
                        // Keep the first staging allocation off the CPU publication
                        // tick. A yielded shader traversal has also spent its budget.
                        const bool defer_upload = prepared->next == Preparation::Stage::Shaders ||
                            (work && prepared->next == Preparation::Stage::WaitingForLightmaps);
                        if (work) prepared->extra = loader->submit_resources(std::move(work));
                        const bool programs_ready = prepared->next == Preparation::Stage::Done && !prepared->extra &&
                            prepared->pipelines.advance(engine ? engine->tgfx2_ctx() : nullptr,
                                                        engine ? engine->tgfx2_pipeline_cache() : nullptr);
                        using MeshPolicy = SceneUploadPreparation::MeshPolicy;
                        const auto mesh_policy = scene_request(_context).explicit_preload ? MeshPolicy::Preload :
                            prepared->pipelines.pending() ? MeshPolicy::PipelinesPending : MeshPolicy::FinishOnly;
                        if (defer_upload ||
                            !prepared->uploads.advance(device, _engine._loop_state->uploads, candidate, roots,
                                                       programs_ready, mesh_policy)) {
                            prepared->request = std::move(request);
                            prepared->job = std::move(job);
                            _preparing = std::move(prepared);
                            return;
                        }
                        if (!valid_target(request, candidate, job.get()))
                            throw std::runtime_error("target changed during resource upload");
                    }
                    std::optional<SameKeyReplacement> replacement;
                    if (job) {
                        if (tc_scene_handle_valid(request.replaced) &&
                            tc_scene_handle_eq(manager.get_scene(key), request.replaced)) {
                            replacement.emplace(*this, key, request.replaced, *job);
                        } else {
                            candidate = accept(key, *job);
                            registered_here = true;
                        }
                    }
                    const bool transition = scene_request_ready(_context, request.id);
                    if (registered_here) manager.notify_work_changed();
                    if (!transition) return;
                    if (!switch_primary(request, candidate, replacement ? &*replacement : nullptr)) {
                        fail("primary scene transaction failed");
                        return;
                    }
                    replacement.reset();
                    finish_scene_request(_context, request.id);
                } catch (const std::exception& e) {
                    fail(e.what());
                } catch (...) {
                    fail("unknown scene load or activation exception");
                }
            }

        private:
            struct Preparation {
                WorldContextSceneRequest request;
                std::unique_ptr<SceneLoader::Job> job;
                ResourcePreload resources;
                SceneUploadPreparation uploads;
                SceneShaderPreparation::Selection selection;
                ScenePipelinePreparation pipelines;
                std::shared_ptr<SceneLoader::Extra> extra;
                enum class Stage { Lightmaps, WaitingForLightmaps, Shaders, Done };
                Stage next = Stage::Done;

                bool ready() const {
                    const auto status = resources.status();
                    if (status != TC_LOAD_LOADED && status != TC_LOAD_PENDING) return true;
                    if (extra) {
                        if (!extra->done.load(std::memory_order_acquire)) return false;
                        if (extra->failure) return true;
                    }
                    return status == TC_LOAD_LOADED && (extra || (!uploads.pending() && !pipelines.pending()));
                }

                ~Preparation() {
                    if (extra && !extra->done.load()) extra->cancel.request_stop();
                }

                Preparation(const WorldContextSceneRequest& request, const ResourceSet& roots)
                    : request(request), resources(roots) {}
            };

            // Snapshot only after the selected meshes are resident. Neither
            // the owner nor the scene worker waits for a resource ticket.
            static EngineCore::SceneResourceWork plan_lightmaps(tc_scene_handle scene, ResourcePreload& preload) {
                const tc::ProfilerScope scope("Scene lightmap selection", tc_profiler_enabled());
                auto selected = [](tc_mesh_handle source, void* user) {
                    const auto& roots = static_cast<ResourcePreload*>(user)->roots();
                    return tc_resource_set_contains(roots.get(), {TC_GRAPHICS_MESH, source});
                };
                auto* raw = tc_scene_plan_lightmaps(scene, selected, &preload);
                if (!raw) return {};
                std::shared_ptr<tc_lightmap_plan> plan(raw, tc_lightmap_plan_free);
                return [plan](std::stop_token stop) -> EngineCore::ScenePublication {
                    auto cancelled = [](void* token) { return static_cast<std::stop_token*>(token)->stop_requested(); };
                    if (!tc_lightmap_plan_build(plan.get(), cancelled, &stop)) return {};
                    return [plan] { tc_lightmap_plan_publish(plan.get()); };
                };
            }

            // Snapshot after UV publication. Share the shader job so geometry
            // scans run alongside uploads without an extra owner tick.
            static EngineCore::SceneResourceWork plan_mesh_bounds(tc_scene_handle scene, Preparation& preparation,
                                                                   EngineCore::SceneResourceWork compile) {
                const tc::ProfilerScope scope("Scene mesh bounds selection", tc_profiler_enabled());
                auto meshes = collect_scene_meshes(scene, preparation.resources.roots().entries());
                preparation.uploads.select_meshes(meshes);
                std::erase_if(meshes, [](const auto& mesh) { return tc_mesh_bounds_prepared(mesh.get()); });
                if (meshes.empty()) return compile;
                return [meshes = std::move(meshes), compile = std::move(compile)](std::stop_token stop)
                           -> EngineCore::ScenePublication {
                    auto cancelled = [](void* token) { return static_cast<std::stop_token*>(token)->stop_requested(); };
                    for (const auto& mesh : meshes) {
                        if (!tc_mesh_prepare_bounds(mesh.get(), cancelled, &stop)) {
                            if (stop.stop_requested()) return {};
                            throw std::runtime_error("cannot prepare mesh bounds");
                        }
                    }
                    return compile && !stop.stop_requested() ? compile(stop) : EngineCore::ScenePublication{};
                };
            }

            // Pack alongside the mesh and texture reads. Only the immutable
            // bake and the device limit cross the thread boundary.
            EngineCore::SceneResourceWork plan_lighting(tc_scene_handle scene,
                                                       EngineCore::SceneResourceWork project) const {
                auto bake = BakedLightingRead::adopt(tc_scene_baked_lighting_read(scene));
                if (!bake) return project;
                auto& rendering = _engine.rendering_manager;
                auto* engine = rendering.render_engine_if_created() ? rendering.render_engine() : nullptr;
                auto* device = engine ? engine->tgfx2_device() : nullptr;
                const auto limit = device ? std::min(device->capabilities().max_texture_dimension_2d, 4096u) : 4096u;
                if (prepared_lighting_pixels(bake.get(), limit)) return project;
                return [project = std::move(project), bake = std::move(bake), limit](std::stop_token stop) {
                    auto publish = project ? project(stop) : EngineCore::ScenePublication{};
                    if (!prepare_lighting_pixels(bake.get(), limit, stop) && !stop.stop_requested())
                        throw std::runtime_error("cannot prepare baked lighting atlases");
                    return publish;
                };
            }

            std::unique_ptr<Preparation> prepare_resources(const WorldContextSceneRequest& request,
                                                           tc_scene_handle candidate,
                                                           const SceneLoader::Job* job) const {
                const auto policy = scene_resource_policy(_context);
                if (policy.skipped()) return {};
                const tc::ProfilerScope scope("Scene resource selection and enqueue", tc_profiler_enabled());
                auto roots = policy.select(candidate);
                auto* loader = _engine._scene_loader.get();
                EngineCore::SceneResourceWork work;
                if (loader && policy.automatic()) work = loader->plan(candidate, roots);
                // A project selector may have closed a bound scene.
                if (!valid_target(request, candidate, job))
                    throw std::runtime_error("target changed during resource selection");

                auto result = std::make_unique<Preparation>(request, roots);
                if (loader && policy.automatic()) {
                    work = plan_lighting(candidate, std::move(work));
                    result->next = Preparation::Stage::Lightmaps;
                }
                auto status = result->resources.status();
                if (work && (status == TC_LOAD_PENDING || status == TC_LOAD_LOADED))
                    result->extra = loader->submit_resources(std::move(work));
                return result;
            }

            bool can_replace(tc_scene_handle scene) const noexcept {
                if (!owns(scene) || !scene_is_bound(scene) || !scene_is_registered_runtime(scene)) return false;
                const auto mode = tc_scene_get_mode(scene);
                if (tc_scene_handle_eq(scene, tc_world_context_primary_scene(_context)))
                    return (mode == TC_SCENE_MODE_PLAY || mode == TC_SCENE_MODE_STOP) && presentation_matches(scene);
                return mode == TC_SCENE_MODE_INACTIVE && !_engine.render_topology.is_attached(scene);
            }

            bool valid_target(const WorldContextSceneRequest& request, tc_scene_handle candidate,
                              const SceneLoader::Job* job) const {
                const auto status = scene_request(_context);
                if (status.id != request.id || status.state != SceneLoadState::Loading) return false;
                if (!job) return scene_is_candidate_identity(request.identity, candidate);
                if (tc_scene_handle_valid(request.replaced) && !can_replace(request.replaced)) return false;
                const auto occupied = _engine.scene_manager.get_scene(SceneKey{request.identity, SceneRole::Runtime});
                return tc_world_context_generation_is_valid(_context, job->generation) &&
                       tc_scene_alive(candidate) && !tc_scene_can_attach(candidate) &&
                       tc_scene_get_mode(candidate) == TC_SCENE_MODE_INACTIVE &&
                       (!tc_scene_handle_valid(occupied) || tc_scene_handle_eq(occupied, request.replaced));
            }

            void forget_scene(tc_scene_handle scene) {
                clear_world_context_scene_references(_context, scene);
                if (_preparing && tc_scene_handle_eq(_preparing->request.scene, scene)) {
                    cancel_scene_request(_context, _preparing->request.id);
                    _preparing.reset();
                }
            }

            // Keep exactly one public entry per identity. The private record
            // holds the candidate during render preparation, then the previous
            // instance until activation succeeds. Neither needs a synthetic key.
            class SameKeyReplacement {
            public:
                SameKeyReplacement(RuntimeSession& session, const SceneKey& key, tc_scene_handle expected,
                                   SceneLoader::Job& job)
                    : _manager(session._engine.scene_manager), _context(session._context), _key(key),
                      _visible(_manager._scenes.at(key)) {
                    const char* path = tc_scene_get_source_path(job.scene);
                    _other = {job.scene, path ? path : "", job.generation, true};
                    session._bound_scenes.reserve(session._bound_scenes.size() + 1);
                    if (_visible.busy || !tc_scene_handle_eq(_visible.handle, expected) ||
                        !attach_private_world_context(_context, job.scene) ||
                        !_manager.take_scene_ownership(job.scene, &job))
                        throw std::runtime_error("cannot stage replacement under the occupied scene key");
                    _visible.busy = true;
                    session._bound_scenes.push_back(std::exchange(job.scene, TC_SCENE_HANDLE_INVALID));
                }

                SameKeyReplacement(const SameKeyReplacement&) = delete;
                SameKeyReplacement& operator=(const SameKeyReplacement&) = delete;

                bool exchange() noexcept {
                    if (!exchange_world_context_scene(_context, _key.identity, _visible.handle, _other.handle))
                        return false;
                    std::swap(_visible, _other);
                    return true;
                }

                void notify_close() {
                    // A close observer receives a key and must be able to look
                    // up the exact retiring handle, even if it throws.
                    std::swap(_visible, _other);
                    try {
                        _manager.invoke_before_scene_close(_key);
                    } catch (...) {
                        std::swap(_visible, _other);
                        throw;
                    }
                    std::swap(_visible, _other);
                }

                ~SameKeyReplacement() {
                    const auto retired = _other.handle;
                    if (_manager._before_scene_destroy_guard) _manager._before_scene_destroy_guard(retired);
                    if (tc_scene_release_owner(retired, &_manager)) tc_scene_free(retired);
                    _visible.busy = false;
                    _manager.notify_work_changed();
                }

            private:
                SceneManager& _manager;
                tc_world_context* _context;
                const SceneKey& _key;
                SceneManager::SceneRecord& _visible;
                SceneManager::SceneRecord _other;
            };

            bool switch_primary(const WorldContextSceneRequest& request, tc_scene_handle candidate,
                                SameKeyReplacement* replacement) {
                const auto candidate_valid = [&] {
                    if (!replacement) return scene_is_candidate_identity(request.identity, candidate);
                    return scene_is_bound(candidate) && tc_scene_get_mode(candidate) == TC_SCENE_MODE_INACTIVE &&
                           scene_is_registered_runtime(request.identity, request.replaced);
                };
                if (!candidate_valid() || _engine.render_topology.is_attached(candidate)) {
                    tc_log_error("[RuntimeSession] Transition target is no longer inactive and detached");
                    return false;
                }

                const tc_scene_handle previous = tc_world_context_primary_scene(_context);
                if (tc_scene_handle_eq(previous, candidate)) {
                    return true;
                }

                tc_scene_mode active_mode = TC_SCENE_MODE_PLAY;
                if (tc_scene_handle_valid(previous)) {
                    if (!scene_is_bound(previous) || !scene_is_registered_runtime(previous) ||
                        !presentation_matches(previous)) {
                        tc_log(TC_LOG_ERROR,
                               "[RuntimeSession] Dropped primary scene request: current primary invariant is broken");
                        return false;
                    }
                    active_mode = tc_scene_get_mode(previous);
                    if (active_mode != TC_SCENE_MODE_PLAY && active_mode != TC_SCENE_MODE_STOP) {
                        tc_log(TC_LOG_ERROR,
                               "[RuntimeSession] Dropped primary scene request: current primary is not active");
                        return false;
                    }
                }

                if (_render_primary) {
                    try {
                        (void)_engine.rendering_manager.attach_scene_full(candidate);
                    } catch (...) {
                        if (tc_scene_alive(candidate)) {
                            _engine.rendering_manager.detach_scene_full(candidate);
                        }
                        throw;
                    }
                    if (!_engine.render_topology.is_attached(candidate)) {
                        tc_log(TC_LOG_ERROR,
                               "[RuntimeSession] Primary scene render preparation failed; keeping the current primary");
                        return false;
                    }
                }
                if (!candidate_valid() || !presentation_matches(candidate) ||
                    (tc_scene_handle_valid(request.replaced) && !can_replace(request.replaced))) {
                    tc_log_error("[RuntimeSession] Scene changed during render preparation");
                    cleanup_candidate(candidate);
                    return false;
                }

                // Keep the retiring primary's actual viewports and input routers
                // through activation. A failed restart can resume them in place.
                const bool retiring_primary = tc_scene_handle_valid(previous) &&
                                              tc_scene_handle_eq(previous, request.replaced);
                bool exchanged = false;
                auto rollback = [&] {
                    cleanup_candidate(candidate);
                    if (exchanged && !replacement->exchange())
                        tc_log_error("[RuntimeSession] Failed to restore the previous scene binding");
                    restore_previous_primary(previous, active_mode);
                };
                try {
                    if (tc_scene_handle_valid(previous)) {
                        tc_scene_set_mode(previous, TC_SCENE_MODE_INACTIVE);
                        if (!retiring_primary && tc_scene_alive(previous) && _engine.render_topology.is_attached(previous))
                            _engine.rendering_manager.detach_scene_full(previous);
                    }
                    if (!candidate_valid() || !presentation_matches(candidate))
                        throw std::runtime_error("target changed while deactivating the previous primary");
                    if (replacement) {
                        if (!replacement->exchange()) throw std::runtime_error("failed to publish the replacement");
                        exchanged = true;
                    }
                    if (!publish_world_context_primary_scene(_context, candidate)) {
                        tc_log_error("[RuntimeSession] Failed to publish the prepared primary scene");
                        rollback();
                        return false;
                    }

                    tc_scene_set_mode(candidate, active_mode);
                    if (!scene_is_registered_runtime(request.identity, candidate) ||
                        !tc_scene_handle_eq(tc_world_context_primary_scene(_context), candidate) ||
                        !presentation_matches(candidate) || tc_scene_get_mode(candidate) != active_mode) {
                        tc_log_error("[RuntimeSession] Primary scene activation violated transaction invariants");
                        rollback();
                        return false;
                    }
                    if (replacement) replacement->notify_close();
                    if (retiring_primary && _engine.render_topology.is_attached(previous))
                        _engine.rendering_manager.detach_scene_full(previous);
                    if (!replacement && tc_scene_handle_valid(request.replaced)) {
                        if (!can_replace(request.replaced) || !_engine.scene_manager.close_scene(request.replaced))
                            throw std::runtime_error("failed to retire the replaced scene");
                    }
                } catch (...) {
                    rollback();
                    throw;
                }

                if (_render_primary) _engine.scene_manager.request_render();
                return true;
            }

            bool scene_is_bound(tc_scene_handle scene) const noexcept {
                const auto existing = std::find_if(
                    _bound_scenes.begin(), _bound_scenes.end(), [scene](tc_scene_handle bound) {
                        return tc_scene_handle_eq(bound, scene);
                    });
                if (existing == _bound_scenes.end()) {
                    return false;
                }
                tc_world_context* context = tc_world_context_acquire_from_scene(scene);
                const bool matches = context == _context;
                tc_world_context_release(context);
                return matches;
            }

            bool presentation_matches(tc_scene_handle scene) const noexcept {
                return _engine.render_topology.is_attached(scene) == _render_primary;
            }

            bool scene_is_candidate_identity(const std::string& identity,
                                             tc_scene_handle scene) const noexcept {
                return tc_scene_alive(scene) && scene_is_bound(scene) &&
                       scene_is_registered_runtime(identity, scene) &&
                       tc_scene_get_mode(scene) == TC_SCENE_MODE_INACTIVE;
            }

            bool scene_is_registered_runtime(tc_scene_handle scene) const noexcept {
                const auto* key = _engine.scene_manager.registered_key(scene);
                return key && key->role == SceneRole::Runtime;
            }

            bool scene_is_registered_runtime(const std::string& identity,
                                             tc_scene_handle scene) const noexcept {
                const auto* key = _engine.scene_manager.registered_key(scene);
                return key && key->role == SceneRole::Runtime &&
                       key->identity == identity;
            }

            void cleanup_candidate(tc_scene_handle scene) {
                if (!tc_scene_alive(scene)) {
                    return;
                }
                if (tc_scene_get_mode(scene) != TC_SCENE_MODE_INACTIVE) {
                    tc_scene_set_mode(scene, TC_SCENE_MODE_INACTIVE);
                }
                if (_engine.render_topology.is_attached(scene)) {
                    _engine.rendering_manager.detach_scene_full(scene);
                }
                forget_scene(scene);
            }

            bool restore_previous_primary(tc_scene_handle previous, tc_scene_mode mode) noexcept {
                if (!tc_scene_handle_valid(previous)) {
                    (void)publish_world_context_primary_scene(_context, TC_SCENE_HANDLE_INVALID);
                    return true;
                }
                if (!tc_scene_alive(previous) || !scene_is_bound(previous) ||
                    !scene_is_registered_runtime(previous)) {
                    tc_log(TC_LOG_ERROR,
                           "[RuntimeSession] Cannot roll back: the previous primary scene is no longer available");
                    (void)publish_world_context_primary_scene(_context, TC_SCENE_HANDLE_INVALID);
                    return false;
                }
                if (_render_primary && !_engine.render_topology.is_attached(previous)) {
                    try {
                        (void)_engine.rendering_manager.attach_scene_full(previous);
                    } catch (...) {
                        tc_log(TC_LOG_ERROR,
                               "[RuntimeSession] Exception while restoring the previous primary rendering");
                        (void)publish_world_context_primary_scene(_context, TC_SCENE_HANDLE_INVALID);
                        return false;
                    }
                }
                if (!presentation_matches(previous) || !publish_world_context_primary_scene(_context, previous)) {
                    tc_log(TC_LOG_ERROR,
                           "[RuntimeSession] Failed to restore the previous primary render attachment");
                    (void)publish_world_context_primary_scene(_context, TC_SCENE_HANDLE_INVALID);
                    return false;
                }
                tc_scene_set_mode(previous, mode);
                if (_render_primary) _engine.scene_manager.request_render();
                return tc_scene_get_mode(previous) == mode;
            }

            void release_primary_scene() {
                const tc_scene_handle primary = tc_world_context_primary_scene(_context);
                if (!tc_scene_handle_valid(primary)) {
                    return;
                }
                if (tc_scene_alive(primary)) {
                    tc_scene_set_mode(primary, TC_SCENE_MODE_INACTIVE);
                    if (_engine.render_topology.is_attached(primary)) {
                        _engine.rendering_manager.detach_scene_full(primary);
                    }
                }
                (void)publish_world_context_primary_scene(_context, TC_SCENE_HANDLE_INVALID);
            }

            EngineCore& _engine;
            WorldControllerInstance _controller;
            const bool _render_primary;
            tc_world_context* _context = nullptr;
            std::vector<tc_scene_handle> _bound_scenes;
            std::unique_ptr<Preparation> _preparing;
            SceneShaderPreparation _shaders;
            bool _active = false;
        };

    } // namespace engine_detail

    EngineLoopClientConnection::EngineLoopClientConnection(std::weak_ptr<engine_detail::EngineLoopState> state,
                                                           std::uint64_t generation)
        : _state(std::move(state)),
          _generation(generation) {}

    EngineLoopClientConnection::~EngineLoopClientConnection() {
        detach();
    }

    EngineLoopClientConnection::EngineLoopClientConnection(EngineLoopClientConnection&& other) noexcept
        : _state(std::move(other._state)),
          _generation(std::exchange(other._generation, 0)) {}

    EngineLoopClientConnection& EngineLoopClientConnection::operator=(EngineLoopClientConnection&& other) noexcept {
        if (this != &other) {
            detach();
            _state = std::move(other._state);
            _generation = std::exchange(other._generation, 0);
        }
        return *this;
    }

    void EngineLoopClientConnection::detach() noexcept {
        if (_generation == 0) {
            return;
        }
        if (const auto state = _state.lock()) {
            std::function<void()> wake;
            {
                std::lock_guard lock(state->mutex);
                if (state->client && state->generation == _generation) {
                    state->request_stop_locked();
                    state->forget_frame_loads_locked();
                    wake = state->client->wake;
                    state->client.reset();
                }
            }
            if (wake) {
                try { wake(); }
                catch (...) { tc_log(TC_LOG_ERROR, "[EngineCore] Failed to wake detached loop"); }
            }
        }
        _state.reset();
        _generation = 0;
    }

    bool EngineLoopClientConnection::connected() const noexcept {
        if (_generation == 0) {
            return false;
        }
        const auto state = _state.lock();
        if (!state) {
            return false;
        }
        std::lock_guard lock(state->mutex);
        return state->client.has_value() && state->generation == _generation;
    }

    EngineFrameCompletionConnection::EngineFrameCompletionConnection(
        std::weak_ptr<engine_detail::EngineFrameCompletionState> state, std::uint64_t generation)
        : _state(std::move(state)),
          _generation(generation) {}

    EngineFrameCompletionConnection::~EngineFrameCompletionConnection() {
        detach();
    }

    EngineFrameCompletionConnection::EngineFrameCompletionConnection(EngineFrameCompletionConnection&& other) noexcept
        : _state(std::move(other._state)),
          _generation(std::exchange(other._generation, 0)) {}

    EngineFrameCompletionConnection&
    EngineFrameCompletionConnection::operator=(EngineFrameCompletionConnection&& other) noexcept {
        if (this != &other) {
            detach();
            _state = std::move(other._state);
            _generation = std::exchange(other._generation, 0);
        }
        return *this;
    }

    void EngineFrameCompletionConnection::detach() noexcept {
        if (_generation == 0) {
            return;
        }
        if (const auto state = _state.lock()) {
            std::lock_guard lock(state->mutex);
            if (state->callback && state->generation == _generation) {
                state->callback.reset();
            }
        }
        _state.reset();
        _generation = 0;
    }

    bool EngineFrameCompletionConnection::connected() const noexcept {
        if (_generation == 0) {
            return false;
        }
        const auto state = _state.lock();
        if (!state) {
            return false;
        }
        std::lock_guard lock(state->mutex);
        return state->callback && state->generation == _generation;
    }

    EngineCore::EngineCore()
        : rendering_manager(render_topology),
          _loop_state(std::make_shared<engine_detail::EngineLoopState>()),
          _frame_completion_state(std::make_shared<engine_detail::EngineFrameCompletionState>()) {
        scene_manager.set_work_callback([weak = std::weak_ptr(_loop_state)]() {
            if (auto state = weak.lock()) engine_detail::wake_loop(state);
        });
        if (!tc_world_controller_registry_init()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Failed to initialize the WorldController registry root");
        }
        if (!tc_world_context_scene_extension_init()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Failed to register the WorldContext scene extension");
        }
        scene_manager.set_before_scene_destroy_guard([this](tc_scene_handle scene) {
            if (_runtime_session) {
                _runtime_session->on_scene_destroying(scene);
            }
            if (!render_topology.is_attached(scene) && render_topology.render_targets(scene).empty() &&
                render_topology.viewports(scene).empty()) {
                return;
            }
            tc_log(TC_LOG_ERROR,
                   "[EngineCore] Scene destruction requested with live render attachments; forcing detach");
            rendering_manager.detach_scene_full(scene, true);
            if (render_topology.is_attached(scene) || !render_topology.render_targets(scene).empty() ||
                !render_topology.viewports(scene).empty()) {
                tc_log(TC_LOG_ERROR, "[EngineCore] Mandatory render detach left live scene topology");
            }
        });
        tc_log(TC_LOG_INFO, "[EngineCore] Created");
    }

    EngineCore::~EngineCore() {
        stop();
        if (!shutdown()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Failed to shut down during destruction");
        }
    }

    bool EngineCore::shutdown() {
        if (_shutdown) {
            return true;
        }
        if (_loop_state->active()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing shutdown while the main loop is running");
            return false;
        }
        if (_session_operation != SessionOperation::Idle) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing shutdown during RuntimeSession lifecycle callback");
            return false;
        }

        bool clean = true;
        if (_runtime_session) {
            clean = end_session();
            if (_runtime_session) {
                tc_log(TC_LOG_ERROR,
                       "[EngineCore] Refusing resource shutdown while RuntimeSession teardown is reentrant");
                return false;
            }
        }

        {
            std::lock_guard lock(_loop_state->mutex);
            _loop_state->forget_frame_loads_locked();
        }
        // Scene-owned render objects must be detached while scene handles and the
        // scene runtime are still alive. The frontend has already released its
        // integrations, but this central pass is the final ownership backstop.
        const std::vector<tc_scene_handle> attached_scenes(render_topology.attached_scenes().begin(),
                                                           render_topology.attached_scenes().end());
        for (tc_scene_handle scene : attached_scenes) {
            rendering_manager.detach_scene_full(scene, true);
        }
        scene_manager.shutdown();
        rendering_manager.shutdown();
        _shutdown = true;
        tc_log(TC_LOG_INFO, "[EngineCore] Shutdown complete");
        return clean;
    }

    bool EngineCore::begin_session() {
        return begin_session(SessionMode::Rendered);
    }

    bool EngineCore::begin_session(WorldControllerInstance&& controller) {
        return begin_session(std::move(controller), SessionMode::Rendered);
    }

    bool EngineCore::begin_session(SessionMode mode) {
        return begin_session_owned(WorldControllerInstance{}, mode);
    }

    bool EngineCore::begin_session(WorldControllerInstance&& controller, SessionMode mode) {
        if (!controller) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing an invalid or already-consumed WorldController owner");
            return false;
        }
        return begin_session_owned(std::move(controller), mode);
    }

    bool EngineCore::begin_session_owned(WorldControllerInstance&& controller, SessionMode mode) {
        if (_shutdown) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot begin RuntimeSession after shutdown");
            return false;
        }
        if (!session_mutation_is_safe()) {
            tc_log(TC_LOG_ERROR,
                   "[EngineCore] Cannot begin RuntimeSession outside the owning loop's poll callback");
            return false;
        }
        if (_session_operation != SessionOperation::Idle) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing reentrant RuntimeSession begin");
            return false;
        }
        if (_runtime_session) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing a second active RuntimeSession");
            return false;
        }
        if (controller && controller.state() != TC_WORLD_CONTROLLER_STATE_CREATED) {
            tc_log(TC_LOG_ERROR, "[EngineCore] WorldController owner is not in CREATED state");
            return false;
        }

        _session_operation = SessionOperation::Beginning;
        try {
            auto candidate =
                std::make_unique<engine_detail::RuntimeSession>(*this, std::move(controller), mode);
            engine_detail::set_world_context_work_callback(candidate->context(), [weak = std::weak_ptr(_loop_state)]() {
                if (auto state = weak.lock()) engine_detail::wake_loop(state);
            });
            if (!candidate->start()) {
                _session_operation = SessionOperation::Idle;
                return false;
            }
            _runtime_session = std::move(candidate);
            _session_operation = SessionOperation::Idle;
            tc_log(TC_LOG_INFO, "[EngineCore] RuntimeSession started");
            return true;
        } catch (const std::exception& exception) {
            _session_operation = SessionOperation::Idle;
            tc_log(TC_LOG_ERROR,
                   "[EngineCore] Failed to allocate RuntimeSession: %s",
                   exception.what());
        } catch (...) {
            _session_operation = SessionOperation::Idle;
            tc_log(TC_LOG_ERROR, "[EngineCore] Failed to allocate RuntimeSession with unknown exception");
        }
        return false;
    }

    bool EngineCore::end_session() {
        if (_session_operation != SessionOperation::Idle) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing reentrant RuntimeSession end");
            return false;
        }
        if (!_runtime_session) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing RuntimeSession end without an active session");
            return false;
        }
        if (!session_mutation_is_safe()) {
            tc_log(TC_LOG_ERROR,
                   "[EngineCore] Cannot end RuntimeSession outside the owning loop's poll callback");
            return false;
        }

        _session_operation = SessionOperation::Ending;
        {
            std::lock_guard lock(_loop_state->mutex);
            _loop_state->forget_frame_loads_locked();
        }
        const bool clean = _runtime_session->end();
        _runtime_session.reset();
        _session_operation = SessionOperation::Idle;
        if (clean) {
            tc_log(TC_LOG_INFO, "[EngineCore] RuntimeSession ended");
        } else {
            tc_log(TC_LOG_ERROR, "[EngineCore] RuntimeSession ended with lifecycle failures");
        }
        return clean;
    }

    bool EngineCore::session_mutation_is_safe() const noexcept {
        if (!_loop_state->active()) {
            return true;
        }
        std::lock_guard lock(_loop_state->mutex);
        return _loop_state->polling &&
               _loop_state->polling_thread == std::this_thread::get_id();
    }

    bool EngineCore::set_scene_load_provider(SceneLoadProvider provider, SceneLoadExecution execution,
                                             std::vector<tc_scene_ext_type_id> extensions, SceneWorkerJoin join,
                                             SceneResourcePlanner planner) {
        if (!_runtime_session || _session_operation != SessionOperation::Idle || !session_mutation_is_safe()) {
            tc_log_error("[EngineCore] Installing a scene load provider requires an active, idle session");
            return false;
        }
        if (!provider || _scene_loader) {
            tc_log_error("[EngineCore] Missing or duplicate scene load provider");
            return false;
        }
        try {
            _scene_loader = std::make_unique<engine_detail::SceneLoader>(
                std::move(provider), execution, std::move(extensions), join,
                [weak = std::weak_ptr(_loop_state)] {
                    if (auto state = weak.lock()) engine_detail::wake_loop(state);
                }, std::move(planner));
            engine_detail::enable_scene_preload(_runtime_session->context());
            return true;
        } catch (...) {
            _scene_loader.reset();
            tc_log_error("[EngineCore] Cannot install the scene load provider");
            return false;
        }
    }

    tc_scene_handle EngineCore::load_initial_scene(const std::string& identity, SceneLoadProvider populate) {
        if (!_runtime_session || _session_operation != SessionOperation::Idle || !session_mutation_is_safe()) {
            tc_log_error("[EngineCore] Loading the initial scene requires an active, idle session");
            return TC_SCENE_HANDLE_INVALID;
        }
        _session_operation = SessionOperation::LoadingInitial;
        tc_scene_handle scene = TC_SCENE_HANDLE_INVALID;
        try {
            const SceneKey key{identity, SceneRole::Runtime};
            if ((!populate && !_scene_loader) || identity.empty() ||
                !_runtime_session->can_load_initial() || scene_manager.has_scene(key))
                throw std::runtime_error("initial scene requires a provider, a free key and an empty session");
            auto* context = _runtime_session->context();
            engine_detail::SceneLoader::Job job({0, identity}, tc_world_context_generation(context));
            if (!engine_detail::attach_private_world_context(context, job.scene))
                throw std::runtime_error("cannot provide the initial WorldContext");
            if (populate) populate(key, job.scene, {});
            else _scene_loader->populate(key, job.scene);
            scene = _runtime_session->accept(key, job);
            scene_manager.notify_work_changed();
            if (!_runtime_session->owns(scene)) scene = TC_SCENE_HANDLE_INVALID;
        } catch (const std::exception& e) {
            tc_log_error("[EngineCore] Failed to load initial scene '%s': %s", identity.c_str(), e.what());
        } catch (...) {
            tc_log_error("[EngineCore] Unknown failure loading initial scene '%s'", identity.c_str());
        }
        _session_operation = SessionOperation::Idle;
        return scene;
    }

    std::vector<tc_scene_handle> EngineCore::runtime_scenes() const {
        return _runtime_session ? _runtime_session->owned_scenes() : std::vector<tc_scene_handle>{};
    }

    bool EngineCore::bind_runtime_scene(tc_scene_handle scene) {
        if (_session_operation != SessionOperation::Idle) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing scene bind during RuntimeSession lifecycle callback");
            return false;
        }
        if (!_runtime_session) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot bind a runtime scene without an active RuntimeSession");
            return false;
        }
        const std::optional<SceneKey> key = scene_manager.key_of(scene);
        if (!key.has_value()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Runtime scene must be live and registered with this SceneManager");
            return false;
        }
        if (key->role != SceneRole::Runtime) {
            tc_log(TC_LOG_ERROR,
                   "[EngineCore] Cannot bind AUTHORING scene '%s' to RuntimeSession; RUNTIME role is required",
                   key->identity.c_str());
            return false;
        }
        return _runtime_session->bind_scene(*key, scene);
    }

    bool EngineCore::unbind_runtime_scene(tc_scene_handle scene) {
        if (_session_operation != SessionOperation::Idle) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing scene unbind during RuntimeSession lifecycle callback");
            return false;
        }
        if (!_runtime_session) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot unbind a runtime scene without an active RuntimeSession");
            return false;
        }
        return _runtime_session->unbind_scene(scene);
    }

    EngineLoopClientConnection EngineCore::attach_loop_client(EngineLoopClient client) {
        if (_shutdown) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot attach a loop client after shutdown");
            throw std::logic_error("cannot attach a loop client after EngineCore shutdown");
        }
        if (!client.poll_events || !client.should_continue || !client.on_shutdown) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing incomplete loop client; all callbacks are required");
            throw std::invalid_argument("EngineLoopClient requires all callbacks");
        }
        const bool planned = bool(client.plan_work) || bool(client.wait_until) || bool(client.wake) ||
                             bool(client.monotonic_time);
        if (planned && (!client.plan_work || !client.wait_until || !client.wake)) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Incomplete planned loop contract");
            throw std::invalid_argument("planned loop requires plan_work, wait_until and wake");
        }

        std::lock_guard lock(_loop_state->mutex);
        if (_loop_state->active()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot attach loop client while run() is active");
            throw std::logic_error("cannot attach loop client while EngineCore is running");
        }
        if (_loop_state->client) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing second active loop client");
            throw std::logic_error("EngineCore already has an active loop client");
        }

        ++_loop_state->generation;
        _loop_state->client.emplace(std::move(client));
        return EngineLoopClientConnection(_loop_state, _loop_state->generation);
    }

    EngineFrameCompletionConnection EngineCore::attach_frame_completion_callback(std::function<void()> callback) {
        if (_shutdown) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot attach a frame completion callback after shutdown");
            throw std::logic_error("cannot attach a frame completion callback after EngineCore shutdown");
        }
        if (!callback) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing empty frame completion callback");
            throw std::invalid_argument("frame completion callback must not be empty");
        }
        if (_loop_state->active()) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot attach a frame completion callback while run() is active");
            throw std::logic_error("cannot attach a frame completion callback while EngineCore is running");
        }

        std::lock_guard lock(_frame_completion_state->mutex);
        if (_frame_completion_state->callback) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Refusing second frame completion callback");
            throw std::logic_error("EngineCore already has a frame completion callback");
        }
        ++_frame_completion_state->generation;
        _frame_completion_state->callback = std::make_shared<std::function<void()>>(std::move(callback));
        return EngineFrameCompletionConnection(_frame_completion_state, _frame_completion_state->generation);
    }

    void EngineCore::stop() {
        std::function<void()> wake;
        {
            std::lock_guard lock(_loop_state->mutex);
            _loop_state->request_stop_locked();
            if (_loop_state->client) wake = _loop_state->client->wake;
        }
        if (wake) wake();
    }

    bool EngineCore::is_running() const {
        return _loop_state->phase.load() == engine_detail::LoopPhase::Running;
    }

    void EngineCore::set_target_fps(double fps) {
        if (!std::isfinite(fps) || fps < 0.0) {
            tc_log(TC_LOG_ERROR,
                   "[EngineCore] Invalid target FPS %.3f; expected zero (unlimited) or a positive value",
                   fps);
            throw std::invalid_argument("target FPS must be zero (unlimited) or a positive finite value");
        }
        _target_fps.store(fps);
        engine_detail::wake_loop(_loop_state);
    }

    bool EngineCore::tick(double dt) {
        if (_shutdown) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot tick after shutdown");
            return false;
        }
        _loop_state->uploads.poll();
        if (_runtime_session) {
            if (_session_operation != SessionOperation::Idle) {
                tc_log(TC_LOG_ERROR,
                       "[EngineCore] Cannot process a primary scene request during RuntimeSession lifecycle work");
                return false;
            } else {
                _session_operation = SessionOperation::SwitchingPrimary;
                try {
                    _runtime_session->process_primary_scene_request();
                } catch (const std::exception& exception) {
                    tc_log(TC_LOG_ERROR,
                           "[EngineCore] Primary scene transaction raised an exception: %s",
                           exception.what());
                } catch (...) {
                    tc_log(TC_LOG_ERROR,
                           "[EngineCore] Primary scene transaction raised an unknown exception");
                }
                _session_operation = SessionOperation::Idle;
            }
        }

        const tc::ProfilerScope scope("SceneManager Tick");
        // A shared dependency can affect both a cached producer and a display.
        // Consume on the owner, without issuing a second host wake.
        if (_loop_state->resources_ready.exchange(false))
            scene_manager._render_requested = true;
        return scene_manager.tick(dt);
    }

    bool EngineCore::tick_and_render(double dt) {
        // Frame scope is owned by run() — tick_and_render only opens sections
        // inside the already-open frame. When called standalone (outside run),
        // sections are no-ops because current_frame is NULL.
        const bool should_render = tick(dt);
        if (_shutdown) {
            return false;
        }
        const bool profile = tc_profiler_enabled();

        if (should_render) {
            tc::ResourceLoadScope loads(engine_detail::FrameLoad::observe, &_loop_state);
            if (profile)
                tc_profiler_begin_section("SceneManager Render");
            rendering_manager.render_pending(scene_manager.render_all_requested_this_tick());
            if (profile)
                tc_profiler_end_section();

            if (profile)
                tc_profiler_begin_section("SceneManager After Render");
            scene_manager.invoke_after_render();
            if (profile)
                tc_profiler_end_section();
        }

        return should_render;
    }

    void EngineCore::run_planned(const EngineLoopClient& client,
                                 const std::shared_ptr<std::function<void()>>& frame_completion) {
        const auto now_seconds = [&client]() {
            return client.monotonic_time ? client.monotonic_time() :
                std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        };
        EngineHostFrameCadenceTracker cadence;
        double last_frame = now_seconds();
        double last_scene_update = last_frame;
        double next_frame = last_frame;
        double next_upload = last_frame;
        const auto upload_pending = [&] {
            return _loop_state->uploads.pending() || (_runtime_session && _runtime_session->has_gpu_work());
        };
        double target_fps = _target_fps.load();
        bool frame_clock_active = false;
        bool scene_clock_active = false;
        tc_log(TC_LOG_INFO, "[EngineCore] Starting event-driven main loop (FPS limit %.1f)", target_fps);

        while (is_running()) {
            {
                engine_detail::EngineLoopPollScope poll_scope(*_loop_state);
                client.poll_events();
            }
            if (!_loop_state->continue_after_poll(client)) break;

            const double now = now_seconds();
            const auto plan = client.plan_work(now);
            if (!is_running()) break;
            if (plan.next_deadline && !std::isfinite(*plan.next_deadline)) {
                tc_log(TC_LOG_ERROR, "[EngineCore] Non-finite host work deadline");
                throw std::invalid_argument("host work deadline must be finite or absent");
            }
            auto scene_work = scene_manager.work_state();
            const bool upload_due = upload_pending() && now >= next_upload;
            const bool runtime_pending = upload_due || (_runtime_session && _runtime_session->has_pending_work());
            const bool scene_demand = scene_work.continuous_update || scene_work.pending_update ||
                                      scene_work.render_requested || runtime_pending || _loop_state->resources_ready.load();
            const bool frame_demand = plan.frame_requested || plan.continuous_update || scene_demand;
            if (!scene_work.continuous_update) scene_clock_active = false;
            const double configured_fps = _target_fps.load();
            if (configured_fps != target_fps) {
                target_fps = configured_fps;
                next_frame = frame_clock_active && target_fps > 0.0 ? last_frame + 1.0 / target_fps : now;
            }

            if (frame_demand && (target_fps == 0.0 || now >= next_frame)) {
                const double dt = frame_clock_active ? std::max(0.0, now - last_frame) : 0.0;
                if (!frame_clock_active) cadence.reset();
                {
                    EngineHostFrameScope frame(cadence.observe(now * 1000.0, target_fps > 0.0 ? 1000.0 / target_fps : 0.0));
                    // Both frontend callbacks contribute to the same UI row.
                    // Keep the frame's choice stable across scene work.
                    const bool include_ui = _profile_ui;
                    if (client.before_frame) {
                        const tc::ProfilerScope ui("UI", include_ui);
                        client.before_frame(dt);
                    }
                    // Frontend camera/input can invalidate the scene during
                    // before_frame. UI-only composition must not tick scenes.
                    scene_work = scene_manager.work_state();
                    _last_frame_rendered = false;
                    if (scene_work.continuous_update || scene_work.pending_update || scene_work.render_requested ||
                        upload_due || _loop_state->resources_ready.load() ||
                        (_runtime_session && _runtime_session->has_pending_work())) {
                        const double scene_dt = scene_clock_active ? std::max(0.0, now - last_scene_update) : 0.0;
                        _last_frame_rendered = tick_and_render(scene_dt);
                        // Capped loops already pace ticks. In uncapped on-demand
                        // loops a pending fence alone must not trigger a busy loop.
                        next_upload = target_fps > 0.0 ? now : now + 1.0 / 60.0;
                        last_scene_update = now;
                        scene_clock_active = scene_work.continuous_update;
                    }
                    if (client.after_frame) {
                        const tc::ProfilerScope ui("UI", include_ui);
                        client.after_frame();
                    }
                }
                if (frame_completion) (*frame_completion)();
                frame_clock_active = true;
                last_frame = now;
                next_frame = target_fps > 0.0 ? now + 1.0 / target_fps : now;
                continue;
            }

            if (!frame_demand) {
                frame_clock_active = false;
                cadence.reset();
            }
            if (plan.immediate_work) continue;
            auto deadline = plan.next_deadline;
            if (frame_demand && (!deadline || next_frame < *deadline)) deadline = next_frame;
            if (!upload_due && upload_pending() && (!deadline || next_upload < *deadline)) deadline = next_upload;
            if (is_running()) client.wait_until(deadline);
        }
        tc_log(TC_LOG_INFO, "[EngineCore] Event-driven main loop stopped");
    }

    void EngineCore::run() {
        if (_shutdown) {
            tc_log(TC_LOG_ERROR, "[EngineCore] Cannot run after shutdown");
            throw std::logic_error("cannot run EngineCore after shutdown");
        }
        EngineLoopClient loop_client;
        std::shared_ptr<std::function<void()>> frame_completion_callback;
        {
            std::lock_guard lock(_loop_state->mutex);
            if (_loop_state->active()) {
                tc_log(TC_LOG_ERROR, "[EngineCore] Refusing nested run() call");
                throw std::logic_error("EngineCore::run() is already active");
            }
            if (!_loop_state->client) {
                tc_log(TC_LOG_ERROR, "[EngineCore] Refusing run() without an attached loop client");
                throw std::logic_error("EngineCore::run() requires an attached loop client");
            }
            loop_client = *_loop_state->client;
            _loop_state->phase.store(engine_detail::LoopPhase::Running);
        }
        struct RunScope {
            engine_detail::EngineLoopState& state;
            ~RunScope() {
                std::lock_guard lock(state.mutex);
                state.phase.store(engine_detail::LoopPhase::Idle);
            }
        } scope{*_loop_state};
        {
            std::lock_guard lock(_frame_completion_state->mutex);
            frame_completion_callback = _frame_completion_state->callback;
        }

        try {
            if (loop_client.plan_work) {
                run_planned(loop_client, frame_completion_callback);
            } else {
                run_frame_driven(loop_client, frame_completion_callback);
            }
        } catch (...) {
            _loop_state->phase.store(engine_detail::LoopPhase::Stopping);
            tc_log(TC_LOG_ERROR, "[EngineCore] Main loop failed");
            loop_client.on_shutdown();
            throw;
        }
        _loop_state->phase.store(engine_detail::LoopPhase::Stopping);
        loop_client.on_shutdown();
    }

    void EngineCore::run_frame_driven(
        const EngineLoopClient& loop_client,
        const std::shared_ptr<std::function<void()>>& frame_completion_callback) {
        using clock = std::chrono::steady_clock;
        using duration = clock::duration;

        auto scheduled_frame_time = clock::now();
        engine_detail::PresentationCadence presentation;
        auto last_time = scheduled_frame_time;
        bool has_previous_frame = false;
        double active_target_fps = _target_fps.load();

        if (active_target_fps > 0.0) {
            tc_log(TC_LOG_INFO, "[EngineCore] Starting main loop with %.1f FPS limit", active_target_fps);
        } else {
            tc_log(TC_LOG_INFO, "[EngineCore] Starting main loop without FPS limit");
        }

        while (is_running()) {
            auto frame_start = clock::now();
            const double configured_target_fps = _target_fps.load();
            if (configured_target_fps != active_target_fps) {
                active_target_fps = configured_target_fps;
                presentation = {};
                scheduled_frame_time = frame_start;
                if (active_target_fps > 0.0) {
                    tc_log(TC_LOG_INFO, "[EngineCore] FPS limit changed to %.1f", active_target_fps);
                } else {
                    tc_log(TC_LOG_INFO, "[EngineCore] FPS limit disabled");
                }
            }
            const double target_interval_ms = active_target_fps > 0.0 ? 1000.0 / active_target_fps : 0.0;
            const double dt = has_previous_frame ? std::chrono::duration<double>(frame_start - last_time).count() : 0.0;
            const double start_time_ms =
                std::chrono::duration<double, std::milli>(frame_start.time_since_epoch()).count();
            const double previous_start_time_ms =
                std::chrono::duration<double, std::milli>(last_time.time_since_epoch()).count();
            const double scheduled_start_time_ms =
                std::chrono::duration<double, std::milli>(scheduled_frame_time.time_since_epoch()).count();
            const engine_detail::FrameCadenceObservation cadence = engine_detail::observe_frame_start(
                start_time_ms, previous_start_time_ms, scheduled_start_time_ms, target_interval_ms, has_previous_frame);
            last_time = frame_start;
            has_previous_frame = true;

            {
                EngineHostFrameScope frame_scope(EngineHostFrameCadence{
                    cadence.start_time_ms,
                    cadence.interval_ms,
                    cadence.target_interval_ms,
                    cadence.deadline_lateness_ms,
                    cadence.missed_intervals,
                });
                if (loop_client.poll_events) {
                    const tc::ProfilerScope ui("UI", _profile_ui);
                    engine_detail::EngineLoopPollScope poll_scope(*_loop_state);
                    loop_client.poll_events();
                }

                if (!_loop_state->continue_after_poll(loop_client))
                    break;

                if (loop_client.before_frame) {
                    loop_client.before_frame(dt);
                }
                // Tick and render — opens its own sections inside the frame
                // scope owned by this block.
                _last_frame_rendered = tick_and_render(dt);
                if (loop_client.after_frame) {
                    loop_client.after_frame();
                }
            }

            if (frame_completion_callback) {
                (*frame_completion_callback)();
            }

            EngineFrameFeedback feedback;
            if (loop_client.wait_for_presentation && is_running()) {
                engine_detail::EngineLoopPollScope poll_scope(*_loop_state);
                feedback = loop_client.wait_for_presentation();
                if (feedback.resumed) {
                    presentation = {};
                    last_time = scheduled_frame_time = clock::now();
                    has_previous_frame = false;
                    continue;
                }
            }
            if (active_target_fps > 0.0) {
                scheduled_frame_time = clock::time_point(std::chrono::duration_cast<duration>(
                    std::chrono::duration<double, std::milli>(cadence.next_scheduled_start_ms)));
                // A workload overrun and the subsequent catch-up are not
                // evidence of an unstable submission phase.
                if (clock::now() >= scheduled_frame_time || cadence.deadline_lateness_ms > target_interval_ms * 0.1) {
                    presentation = {};
                } else {
                    const double adjustment = presentation.adjust(
                        1.0 / active_target_fps, feedback.refresh_interval, feedback.ready_interval);
                    scheduled_frame_time += std::chrono::duration_cast<duration>(std::chrono::duration<double>(adjustment));
                }
                std::unique_lock lock(_loop_state->mutex);
                _loop_state->frame_wait.wait_until(lock, scheduled_frame_time, [this] { return !is_running(); });
            } else {
                // With no software limit, presentation (if synchronized) or the
                // actual workload determines cadence. Keep profiler deadlines
                // neutral instead of accumulating artificial lateness.
                scheduled_frame_time = clock::now();
            }
        }

        tc_log(TC_LOG_INFO, "[EngineCore] Main loop stopped");
    }

} // namespace termin
