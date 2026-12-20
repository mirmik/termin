#include <termin/render/color_grading_component.hpp>
#include <termin/render/color_grading_pass.hpp>

#include "color_grading_inspect.hpp"
#include <render/tc_pipeline.h>
#include <render/tc_render_target.h>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component_registry.hpp>

namespace termin {

    // Only the component retains this binding. The weak reference on the pass
    // expires on detach or deletion, even when the pipeline outlives the scene.
    struct CameraGradeBinding {
        const ColorGradingComponent& source;
        tc_render_target_handle target;
        tc_pipeline_handle pipeline;
    };

    ColorGradingComponent::ColorGradingComponent()
        : CxxComponent("ColorGradingComponent") {
        install_render_lifecycle(&_c);
    }

    void ColorGradingComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<ColorGradingComponent>(
            "ColorGradingComponent", "termin-render-passes", "CxxComponent");
        descriptor.category("Rendering");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(inspect, &ColorGradingComponent::target_name,
                                "ColorGradingComponent", "target_name", "Target Name", "string");
        tc::stage_inspect_field(inspect, &ColorGradingComponent::pass_name,
                                "ColorGradingComponent", "pass_name", "Pass Name", "string");
        register_grading_fields<ColorGradingComponent>(inspect, "ColorGradingComponent");
        (void)descriptor.commit();
    }

    void ColorGradingComponent::request_render() const {
        if (tc_scene_handle_valid(_c.lifecycle_scene))
            tc_scene_request_render(_c.lifecycle_scene);
    }

    void ColorGradingComponent::unbind(const char* reason) {
        binding_.reset();
        if (reason && warning_ != reason) {
            tc_log(TC_LOG_WARN, "[ColorGradingComponent] %s (camera '%s', target '%s', pass '%s')",
                   reason, entity().name(), target_name.c_str(), pass_name.c_str());
        }
        warning_ = reason;
    }

    void ColorGradingComponent::on_render_detach(const RenderAttachmentContext&) {
        unbind(nullptr);
    }

    void ColorGradingComponent::prepare_render(const RenderPrepareContext& context) {
        // Only active components reach prepare_render. Re-resolve on each prepare
        // because a pipeline can be replaced without detaching the scene.
        ColorGradingPass* match = nullptr;
        tc_render_target_handle target = TC_RENDER_TARGET_HANDLE_INVALID;
        bool found_camera = false;
        for (auto candidate : context.render_targets()) {
            if (!tc_entity_handle_eq(tc_render_target_get_camera_entity(candidate), _c.owner))
                continue;
            const char* name = tc_render_target_get_name(candidate);
            if (!target_name.empty() && (!name || target_name != name))
                continue;
            found_camera = true;
            auto* raw = tc_pipeline_get_pass(tc_render_target_get_pipeline(candidate), pass_name.c_str());
            auto* grade = dynamic_cast<ColorGradingPass*>(CxxFramePass::from_tc(raw));
            if (!grade)
                continue;
            if (match) {
                unbind("Multiple matching camera targets, specify Target Name");
                return;
            }
            match = grade;
            target = candidate;
        }
        if (!match) {
            unbind(found_camera ? "No matching ColorGradingPass" : "No matching camera target");
            return;
        }
        const auto pipeline = tc_render_target_get_pipeline(target);
        // An explicitly shared runtime pipeline has one pass object for all
        // its targets. Never let a camera override spill into another view.
        for (auto other : context.render_targets()) {
            if (!tc_render_target_handle_eq(other, target) &&
                tc_pipeline_handle_eq(tc_render_target_get_pipeline(other), pipeline)) {
                unbind("Camera grading requires a separate pipeline instance per target");
                return;
            }
        }
        if (!binding_ || !tc_render_target_handle_eq(target, binding_->target) ||
            !tc_pipeline_handle_eq(pipeline, binding_->pipeline)) {
            binding_ = std::make_shared<CameraGradeBinding>(CameraGradeBinding{*this, target, pipeline});
        }
        warning_ = nullptr;
        match->camera_grade_ = binding_;
    }

    ColorGradingSettings ColorGradingPass::effective_settings() const {
        // Disabled components are skipped by the render lifecycle. Check their
        // current state here as well, so disabling always exposes graph defaults.
        if (const auto binding = camera_grade_.lock()) {
            const auto& source = binding->source;
            const auto camera = source.entity();
            if (source.enabled() && camera.valid() && camera.enabled() &&
                tc_entity_handle_eq(tc_render_target_get_camera_entity(binding->target), camera.handle()) &&
                tc_pipeline_handle_eq(tc_render_target_get_pipeline(binding->target), binding->pipeline) &&
                _c.pass_name && source.pass_name == _c.pass_name)
                return source;
        }
        return *this;
    }

} // namespace termin
