#pragma once

#include <termin/engine/engine_core.hpp>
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
    class SceneLoadWorker {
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

        SceneLoadWorker(EngineCore::SceneLoadProvider provider, std::function<void()> wake)
            : _provider(std::move(provider)), _wake(std::move(wake)),
              _thread([this](std::stop_token stop) { run(stop); }) {}

        // jthread is the last member, so cancellation and join precede
        // disposal of either mailbox and the provider's captured services.
        void submit(std::unique_ptr<Job> job) {
            {
                std::lock_guard lock(_mutex);
                if (_busy) throw std::logic_error("another scene load is in progress");
                _busy = true;
                _input = std::move(job);
            }
            _available.notify_one();
        }

        bool ready() const {
            std::lock_guard lock(_mutex);
            return bool(_output);
        }

        std::unique_ptr<Job> take() {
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
                    _provider(key, job->scene, stop);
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
        std::function<void()> _wake;
        mutable std::mutex _mutex;
        std::condition_variable_any _available;
        bool _busy = false;
        std::unique_ptr<Job> _input;
        std::unique_ptr<Job> _output;
        std::jthread _thread;
    };

} // namespace termin::engine_detail
