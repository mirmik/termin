#pragma once

#include "tgfx2/handles.hpp"
#include "tgfx2/i_render_device.hpp"
#include <termin/render/geometry_pass_base.hpp>
extern "C" {
#include <tgfx/resources/tc_shader_registry.h>
}

namespace termin {

    class ENTITY_API NormalPass : public GeometryPassBase, public RasterScopeProvider {
    private:
        // Lazy tgfx2 resources used by execute_with_data_tgfx2. Shader lives
        // on the tc_shader registry (hash-based dedup) so Play/Stop doesn't
        // re-run shaderc — see ShadowPass for the pattern + rationale.
        tgfx::IRenderDevice* device2_ = nullptr;
        mutable tc_shader_handle normal_shader_handle_ = tc_shader_handle_invalid();

    public:
        // Drawable/material representation requested by NormalPass. Normal output
        // resources and vertex requirements are declared by shader_pass_contract().
        std::string pass_phase_mark = "normal";

    private:
        void ensure_tgfx2_resources(tgfx::IRenderDevice& device);
        void release_tgfx2_resources();

    public:
        INSPECT_FIELD_NAMED(NormalPass, pass_phase_mark, "phase_mark", "Phase Mark", "string")

        NormalPass(const std::string& input_res = "empty_normal",
                   const std::string& output_res = "normal",
                   const std::string& pass_name = "Normal")
            : GeometryPassBase(pass_name, input_res, output_res) {}
        static void register_type();

        ~NormalPass() override {
            release_tgfx2_resources();
        }

        void destroy() override {
            GeometryPassBase::destroy();
            release_tgfx2_resources();
        }

        // tgfx2-native NormalPass entry — requires ctx.ctx2 to be non-null.
        void execute_with_data_tgfx2(ExecuteContext& ctx,
                                     const Rect2i& rect,
                                     tc_scene_handle scene,
                                     const Mat44f& view,
                                     const Mat44f& projection,
                                     uint64_t layer_mask = 0xFFFFFFFFFFFFFFFFULL,
                                     uint64_t render_category_mask = 0xFFFFFFFFFFFFFFFFULL);

        RasterScopePlan raster_scope_plan() const override {
            return {output_res, 1, {}, {}, false, RasterScopePlan::Scope::Standalone};
        }
        void collect_scene_render_usages(tc_scene_handle scene, const std::function<void(TcShader)>& emit,
                                         ScenePipelineSelection* selection) const override {
            collect_geometry_usages(scene, emit, selection, ScenePipelineUsage::Input::PositionNormal);
        }

        void execute(ExecuteContext& ctx) override;

        std::vector<ResourceSpec> get_resource_specs() const override {
            return make_resource_specs();
        }

    protected:
        LinearColor clear_color() const override {
            return {0.5f, 0.5f, 0.5f, 1.0f};
        }
        const char* phase_mark() const override {
            return pass_phase_mark.c_str();
        }
        bool uses_material_phase_shader_override() const override {
            return true;
        }
        MaterialPipelinePassContract shader_pass_contract() const override;
        tc_shader_handle shader_usage_base_shader() const override;
    };

} // namespace termin
