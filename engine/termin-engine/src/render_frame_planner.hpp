#pragma once

#include "termin/render/render_topology.hpp"
#include "termin/render/frame_graph_schedule.hpp"
#include "termin/render/scene_render_execution.hpp"
#include "core/tc_drawable_protocol.h"

#include <cstddef>
#include <cstdint>

extern "C" {
#include "render/tc_display.h"
#include "render/tc_render_target.h"
#include "render/tc_viewport.h"
}

namespace termin::rendering_manager_detail {

    enum class OffscreenRenderJobKind {
        RenderTarget,
        ScenePipeline,
    };

    struct OffscreenRenderJob {
        OffscreenRenderJobKind kind = OffscreenRenderJobKind::RenderTarget;
        tc_scene_handle scene = TC_SCENE_HANDLE_INVALID;
        tc_render_target_handle render_target = TC_RENDER_TARGET_HANDLE_INVALID;
        tc_viewport_handle viewport = TC_VIEWPORT_HANDLE_INVALID;
        tc_pipeline_handle pipeline = TC_PIPELINE_HANDLE_INVALID;
    };

    // An explicit consumer keeps this target in the frame even when its display
    // is inactive. The normal dependency walk still schedules every producer
    // required by the demanded target.
    struct OffscreenRenderDemand {
        tc_viewport_handle viewport = TC_VIEWPORT_HANDLE_INVALID;
        tc_render_target_handle render_target = TC_RENDER_TARGET_HANDLE_INVALID;
    };

    enum class OffscreenRenderDiagnosticKind {
        AllocationFailure,
        DuplicateProducer,
        DisabledDependency,
        DependencyCycle,
        MaterialEnumerationFailure,
        MissingMaterialTarget,
    };

    struct OffscreenRenderDiagnostic {
        OffscreenRenderDiagnosticKind kind = OffscreenRenderDiagnosticKind::AllocationFailure;
        tc_render_target_handle render_target = TC_RENDER_TARGET_HANDLE_INVALID;
        uint32_t consumer_job = UINT32_MAX;
        uint32_t producer_job = UINT32_MAX;
    };

    struct OffscreenRenderExecution {
        FrameGraphSchedule schedule;
        std::vector<FrameGraphCaptureRequest*> captures;
        SceneMaterialPlan materials;
    };

    using OffscreenRenderJobCallback = bool (*)(void* user_data, const OffscreenRenderJob* job,
                                                const OffscreenRenderExecution& execution);
    using OffscreenRenderDiagnosticCallback = void (*)(void* user_data, const OffscreenRenderDiagnostic* diagnostic);
    // Supplies execution-equivalent producer contexts, preparing material state
    // once before enumeration. The callback only emits material handles.
    using OffscreenMaterialDependencyCallback = bool (*)(void* user_data,
                                                         const OffscreenRenderJob* job,
                                                         tc_render_target_handle output,
                                                         tc_material_sink* sink);

    struct OffscreenRenderCacheOptions {
        bool force = false;
        bool (*has_output)(tc_render_target_handle) = nullptr;
    };

    struct OffscreenRenderCaptureCallbacks {
        void (*prepare)(void*, const OffscreenRenderJob*, std::vector<FrameGraphCaptureRequest*>&) = nullptr;
        void (*finish)(void*, const OffscreenRenderJob*, const std::vector<FrameGraphCaptureRequest*>&) = nullptr;
    };

    class OffscreenRenderPlanner {
    public:
        OffscreenRenderPlanner();
        ~OffscreenRenderPlanner();

        OffscreenRenderPlanner(const OffscreenRenderPlanner&) = delete;
        OffscreenRenderPlanner& operator=(const OffscreenRenderPlanner&) = delete;

        bool execute(const RenderTopology& topology,
                     tc_display_handle only_display,
                     OffscreenRenderJobCallback job_callback,
                     void* job_user_data,
                     OffscreenRenderDiagnosticCallback diagnostic_callback = nullptr,
                     void* diagnostic_user_data = nullptr,
                     const OffscreenRenderDemand* demands = nullptr,
                     size_t demand_count = 0,
                     OffscreenMaterialDependencyCallback material_callback = nullptr,
                     void* material_user_data = nullptr,
                     const OffscreenRenderCacheOptions* cache_options = nullptr,
                     OffscreenRenderCaptureCallbacks capture_callbacks = {});

        void invalidate_outputs();
        uint64_t output_revision(tc_render_target_handle target) const;

    private:
        struct Impl;
        Impl* impl_ = nullptr;
    };

    void update_viewport_rects(const RenderTopology& topology,
                               tc_display_handle only_display = TC_DISPLAY_HANDLE_INVALID,
                               const OffscreenRenderDemand* demands = nullptr,
                               size_t demand_count = 0);

    void sync_viewport_render_target_resolutions(const RenderTopology& topology,
                                                 tc_display_handle only_display = TC_DISPLAY_HANDLE_INVALID,
                                                 const OffscreenRenderDemand* demands = nullptr,
                                                 size_t demand_count = 0);

} // namespace termin::rendering_manager_detail
