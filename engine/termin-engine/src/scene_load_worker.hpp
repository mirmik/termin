#pragma once

#include <termin/engine/engine_core.hpp>
#include <core/tc_scene_extension.h>
#include <termin_scene/internal/tc_scene_ownership.h>
#include "world_context_internal.hpp"

#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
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

        SceneLoader(EngineCore::SceneLoadProvider provider, EngineCore::SceneLoadExecution execution,
                    std::vector<tc_scene_ext_type_id> extensions, EngineCore::SceneWorkerJoin join,
                    std::function<void()> wake)
            : _provider(std::move(provider)), _extensions(std::move(extensions)),
              _wake(std::move(wake)), _join(join) {
            if (execution == EngineCore::SceneLoadExecution::Background)
                _thread = std::jthread([this](std::stop_token stop) { run(stop); });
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
        }

        ~SceneLoader() { stop(); }

        // Inline loads return the same job for immediate acceptance. Background
        // loads transfer it to the worker until take() returns it on a later tick.
        std::unique_ptr<Job> submit(const SceneKey& key, std::unique_ptr<Job> job) {
            if (!_thread.joinable()) {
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
            return bool(_output);
        }

        std::unique_ptr<Job> take() {
            if (!_thread.joinable()) return nullptr;
            std::lock_guard lock(_mutex);
            if (_output) _busy = false;
            return std::move(_output);
        }

    private:
        void run(std::stop_token stop) {
            for (;;) {
                std::unique_ptr<Job> job;
                {
                    std::unique_lock lock(_mutex);
                    _available.wait(lock, stop, [this] { return bool(_input); });
                    if (stop.stop_requested()) return;
                    job = std::move(_input);
                }
                try {
                    const SceneKey key(job->request.identity, SceneRole::Runtime);
                    populate(key, job->scene, stop);
                } catch (...) {
                    job->failure = std::current_exception();
                }
                {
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
        mutable std::mutex _mutex;
        std::condition_variable_any _available;
        bool _busy = false;
        std::unique_ptr<Job> _input;
        std::unique_ptr<Job> _output;
        std::jthread _thread;
    };

} // namespace termin::engine_detail
