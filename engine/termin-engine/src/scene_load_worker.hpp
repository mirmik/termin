#pragma once

#include <termin/engine/engine_core.hpp>
#include <core/tc_scene_extension.h>
#include <termin_scene/internal/tc_scene_ownership.h>
#include "world_context_internal.hpp"

#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <tcbase/tc_log.h>

namespace termin::engine_detail {

    // One session, one outstanding request. Both mailboxes carry the same
    // allocation, including on failure. Only the consumer destroys the scene.
    class SceneLoader {
    public:
        struct Job {
            WorldContextSceneRequest request;
            std::uint64_t generation;
            tc_scene_handle scene = TC_SCENE_HANDLE_INVALID;
            std::exception_ptr failure;

            Job(const WorldContextSceneRequest& request, std::uint64_t generation)
                : request(request), generation(generation), scene(tc_scene_new_named(request.identity.c_str())) {
                if (tc_scene_handle_valid(scene) && !tc_scene_delegate(scene, this)) {
                    tc_scene_free(scene);
                    scene = TC_SCENE_HANDLE_INVALID;
                }
            }

            Job(const Job&) = delete;
            Job& operator=(const Job&) = delete;
            ~Job() {
                if (tc_scene_handle_valid(scene) && tc_scene_release_owner(scene, this))
                    tc_scene_free(scene);
            }
        };

        struct Extra {
            EngineCore::SceneResourceWork work;
            EngineCore::ScenePublication publish;
            std::exception_ptr failure;
            std::stop_source cancel;
            std::atomic<bool> done{false};
            std::shared_ptr<Extra> previous;
        };

        SceneLoader(EngineCore::SceneLoadProvider provider, EngineCore::SceneLoadExecution execution,
                    std::vector<tc_scene_ext_type_id> extensions, EngineCore::SceneWorkerJoin join,
                    std::function<void()> wake, EngineCore::SceneResourcePlanner planner)
            : _provider(std::move(provider)), _extensions(std::move(extensions)),
              _wake(std::move(wake)), _join(join), _planner(std::move(planner)),
              _background(execution == EngineCore::SceneLoadExecution::Background) {
            if (_background) start_worker();
        }

        EngineCore::SceneResourceWork plan(tc_scene_handle scene, ResourceSet& roots) const {
            return _planner ? _planner(scene, roots) : EngineCore::SceneResourceWork{};
        }

        // Reuse the now-idle scene worker. Even inline scene providers may
        // submit CPU work without making the frame wait for it.
        std::shared_ptr<Extra> submit_resources(EngineCore::SceneResourceWork work) {
            auto task = std::make_shared<Extra>();
            task->work = std::move(work);
            if (!_thread.joinable()) start_worker();
            std::shared_ptr<Extra> discarded;
            {
                std::lock_guard lock(_mutex);
                if (_extra && !_extra->cancel.stop_requested())
                    throw std::logic_error("resource preparation already queued");
                // Release captured project callbacks outside the mailbox lock.
                discarded = std::exchange(_extra, task);
            }
            _available.notify_one();
            return task;
        }

        void populate(const SceneKey& key, tc_scene_handle scene, std::stop_token stop = {}) const {
            for (auto type : _extensions) {
                if (!tc_scene_ext_attach(scene, type))
                    throw std::runtime_error("cannot attach scene extension " + std::to_string(type));
            }
            _provider(key, scene, stop);
        }

        // The provider (and its captured services) remains alive until the
        // engine has closed the session's registered scenes.
        void stop() {
            if (!_thread.joinable()) return;
            _thread.request_stop();
            if (_join) _join(_thread);
            else _thread.join();
            _input.reset();
            _output.reset();
            _extra.reset();
            _finished.reset();
        }

        ~SceneLoader() { stop(); }

        // Inline loads return the same job for immediate acceptance. Background
        // loads transfer it to the worker until take() returns it on a later tick.
        std::unique_ptr<Job> submit(const SceneKey& key, std::unique_ptr<Job> job) {
            if (!_background) {
                populate(key, job->scene);
                return job;
            }
            {
                std::lock_guard lock(_mutex);
                if (_busy) throw std::logic_error("another scene load is in progress");
                _busy = true;
                _input = std::move(job);
            }
            _available.notify_one();
            return nullptr;
        }

        bool ready() const {
            if (!_thread.joinable()) return false;
            std::lock_guard lock(_mutex);
            return bool(_output) || bool(_finished);
        }

        std::unique_ptr<Job> take() {
            if (!_thread.joinable()) return nullptr;
            std::shared_ptr<Extra> finished;
            std::lock_guard lock(_mutex);
            finished = std::move(_finished);
            if (_output) _busy = false;
            return std::move(_output);
        }

    private:
        void start_worker() {
            _thread = std::jthread([this](std::stop_token stop) { run(stop); });
        }

        void run(std::stop_token stop) {
            for (;;) {
                std::unique_ptr<Job> job;
                std::shared_ptr<Extra> task;
                {
                    std::unique_lock lock(_mutex);
                    _available.wait(lock, stop, [this] { return _input || _extra; });
                    if (stop.stop_requested()) return;
                    if (_input) job = std::move(_input);
                    else task = std::move(_extra);
                }
                if (task) {
                    try {
                        if (!task->cancel.stop_requested())
                            task->publish = task->work(task->cancel.get_token());
                    } catch (...) {
                        task->failure = std::current_exception();
                    }
                    // Return ownership even after cancellation. Callback captures
                    // may release handles in registries confined to the owner.
                    std::lock_guard lock(_mutex);
                    task->previous = std::move(_finished);
                    _finished = std::move(task);
                    _finished->done.store(true, std::memory_order_release);
                } else {
                    try {
                        const SceneKey key(job->request.identity, SceneRole::Runtime);
                        populate(key, job->scene, stop);
                    } catch (...) {
                        job->failure = std::current_exception();
                    }
                    std::lock_guard lock(_mutex);
                    _output = std::move(job);
                }
                if (stop.stop_requested()) return;
                try {
                    _wake();
                } catch (...) {
                    tc_log_error("[RuntimeSession] Failed to wake the loop for a completed load");
                }
            }
        }

        EngineCore::SceneLoadProvider _provider;
        std::vector<tc_scene_ext_type_id> _extensions;
        std::function<void()> _wake;
        EngineCore::SceneWorkerJoin _join;
        EngineCore::SceneResourcePlanner _planner;
        bool _background;
        std::shared_ptr<Extra> _extra;
        std::shared_ptr<Extra> _finished;
        mutable std::mutex _mutex;
        std::condition_variable_any _available;
        bool _busy = false;
        std::unique_ptr<Job> _input;
        std::unique_ptr<Job> _output;
        std::jthread _thread;
    };

} // namespace termin::engine_detail
