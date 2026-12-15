#pragma once

#include <atomic>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

#include <openxr/openxr.h>
#include <tcbase/tc_log.h>
#include <termin/openxr/openxr_runtime.hpp>

namespace termin::openxr::detail {

    using StartupPromise = std::promise<OpenXRAndroidStartResult>;

    // NativeActivity starts us from its scheduling thread. Do not publish a
    // running session until the worker has finished its initialisation.
    class SmokeControl {
    public:
        std::atomic<bool> running{false};

        template <class Worker> OpenXRAndroidStartResult start(Worker worker) {
            std::lock_guard lock(lifecycle_);
            if (running.load())
                return {true, "already-running", "OpenXR runtime thread is already running"};
            if (thread_.joinable())
                thread_.join();

            StartupPromise startup;
            auto result = startup.get_future();
            running.store(true);
            try {
                thread_ = std::thread([this, entry = std::move(worker), report = std::move(startup)]() mutable {
                    try {
                        entry(report);
                    } catch (const std::exception& error) {
                        tc_log_error("[OpenXR] runtime thread failed: %s", error.what());
                    } catch (...) {
                        tc_log_error("[OpenXR] runtime thread failed with an unknown exception");
                    }
                    running.store(false);
                });
                // A worker exiting without reporting abandons the promise.
                // get() throws in that case, so even this path joins the worker.
                const auto status = result.get();
                if (!status.started)
                    thread_.join();
                return status;
            } catch (...) {
                running.store(false);
                if (thread_.joinable())
                    thread_.join();
                throw;
            }
        }

        void stop() {
            std::lock_guard lock(lifecycle_);
            running.store(false);
            if (thread_.joinable())
                thread_.join();
        }

    private:
        std::mutex lifecycle_;
        std::thread thread_;
    };

    // These are the resources owned before the first swapchain exists.
    template <class Dispatch, class Scene, class ReleaseGraphics> struct SessionStartup {
        Dispatch& xr;
        XrInstance instance;
        XrSession session;
        Scene& scene;
        ReleaseGraphics& release_graphics;
        XrSpace space = XR_NULL_HANDLE;

        void discard() {
            scene.destroy();
            if (space != XR_NULL_HANDLE)
                xr.destroy_space(space);
            xr.destroy_session(session);
            release_graphics();
            xr.destroy_instance(instance);
        }

        bool create_space(XrReferenceSpaceType type, StartupPromise& startup) {
            XrReferenceSpaceCreateInfo info{};
            info.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO;
            info.referenceSpaceType = type;
            info.poseInReferenceSpace.orientation.w = 1.0f;
            XrSpace candidate = XR_NULL_HANDLE;
            const auto result = xr.create_reference_space
                                    ? xr.create_reference_space(session, &info, &candidate)
                                    : XR_ERROR_FUNCTION_UNSUPPORTED;
            if (XR_FAILED(result) || candidate == XR_NULL_HANDLE) {
                const bool stage = type == XR_REFERENCE_SPACE_TYPE_STAGE;
                tc_log_error("[OpenXR] xrCreateReferenceSpace failed: type=%s XrResult=%d",
                             stage ? "stage" : "local", static_cast<int>(result));
                discard();
                startup.set_value({false, "xrCreateReferenceSpace",
                                   stage ? "failed to create stage space" : "failed to create local space"});
                return false;
            }
            space = candidate;
            return true;
        }
    };

} // namespace termin::openxr::detail
