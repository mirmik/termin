#include "openxr_startup.hpp"

#include <cassert>
#include <cstring>
#include <string>

namespace {
    using namespace termin::openxr::detail;

    struct Trace {
        std::string calls;
        XrReferenceSpaceType requested{};
        XrResult result = XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
        bool return_null = false;
        bool exited = false;
    } trace;

    XRAPI_ATTR XrResult XRAPI_CALL create_space(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* out) {
        trace.calls += "create ";
        trace.requested = info->referenceSpaceType;
        assert(info->type == XR_TYPE_REFERENCE_SPACE_CREATE_INFO);
        assert(info->poseInReferenceSpace.orientation.w == 1.0f);
        // A failed call does not transfer ownership of its output.
        if (!trace.return_null)
            *out = reinterpret_cast<XrSpace>(1);
        return trace.result;
    }

    struct Dispatch {
        PFN_xrCreateReferenceSpace create_reference_space = create_space;
        void destroy_space(XrSpace) { trace.calls += "space "; }
        void destroy_session(XrSession) { trace.calls += "session "; }
        void destroy_instance(XrInstance) { trace.calls += "instance "; }
    };

    struct Scene {
        void destroy() { trace.calls += "scene "; }
    };

    auto launch(SmokeControl& control, XrReferenceSpaceType type) {
        return control.start([&control, type](StartupPromise& startup) {
            Dispatch xr;
            Scene scene;
            auto release_graphics = [] { trace.calls += "graphics "; };
            SessionStartup setup{xr, XR_NULL_HANDLE, XR_NULL_HANDLE, scene, release_graphics};
            if (setup.create_space(type, startup)) {
                trace.calls += "swapchain ";
                startup.set_value({true, "started", "ready"});
                while (control.running.load())
                    std::this_thread::yield();
                setup.discard();
            }
            trace.exited = true;
        });
    }
}

int main() {
    SmokeControl control;
    const auto failed = launch(control, XR_REFERENCE_SPACE_TYPE_STAGE);
    assert(!failed.started && std::strcmp(failed.stage, "xrCreateReferenceSpace") == 0);
    assert(std::strstr(failed.detail, "stage") && trace.requested == XR_REFERENCE_SPACE_TYPE_STAGE);
    assert(!control.running.load() && trace.exited);
    assert(trace.calls == "create scene session graphics instance ");

    trace = {};
    trace.result = XR_SUCCESS;
    trace.return_null = true;
    const auto invalid = launch(control, XR_REFERENCE_SPACE_TYPE_LOCAL);
    assert(!invalid.started && std::strstr(invalid.detail, "local"));
    assert(!control.running.load() && trace.exited);
    assert(trace.calls == "create scene session graphics instance ");

    for (int attempt = 0; attempt < 2; ++attempt) {
        trace = {};
        trace.result = XR_SUCCESS;
        const auto started = launch(control, XR_REFERENCE_SPACE_TYPE_STAGE);
        assert(started.started && control.running.load());
        const auto again = launch(control, XR_REFERENCE_SPACE_TYPE_STAGE);
        assert(again.started && std::strcmp(again.stage, "already-running") == 0);
        control.stop();
        assert(!control.running.load() && trace.exited);
        assert(trace.calls == "create swapchain scene space session graphics instance ");
    }
}
