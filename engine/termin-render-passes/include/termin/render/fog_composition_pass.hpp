#pragma once

#include <termin/geom/mat44.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/raster_plan.hpp>
#include <termin/render/scene_shader_usage_provider.hpp>
#include <termin/render_passes/export.h>
#include <tgfx2/handles.hpp>

namespace termin {

    // The usual second FBO carries DepthPass's linear_inverse color. A pass
    // that opts into scene depth reads the matching sample of the input FBO.
    class TERMIN_RENDER_PASSES_API FogCompositionPass : public CxxFramePass,
                                                        public SceneShaderUsageProvider,
                                                        public RasterScopeProvider {
        const char* type_name_;
        const char* shader_uuid_;

    protected:
        virtual const char* shader_uuid(uint32_t = 1) const {
            return shader_uuid_;
        }
        virtual bool uses_attachment_depth() const {
            return false;
        }
        struct View {
            Mat44f inverse_projection;
            Mat44f inverse_view;
            float near_clip, far_clip, max_distance;
        };
        static_assert(sizeof(View) == 140);

        FogCompositionPass(const char* type_name, const char* shader_uuid)
            : type_name_(type_name),
              shader_uuid_(shader_uuid) {}

        // On success the pass is open and both scene inputs are bound. Bind
        // the pass-specific uniforms and textures, then finish_composition.
        struct Inputs {
            View view;
            tgfx::TextureHandle color, depth;
            uint32_t width, height, samples;
        };
        struct Program {
            const char* uuid = nullptr;
            tc_shader_handle handle = tc_shader_handle_invalid();
        };
        Program main_program_;
        bool prepare_inputs(ExecuteContext& ctx, Inputs& inputs) const;
        bool begin_draw(ExecuteContext& ctx,
                        const Inputs& inputs,
                        const char* uuid,
                        Program& program,
                        tgfx::TextureHandle intermediate = {}) const;
        bool begin_composition(ExecuteContext& ctx, View& view);
        static void finish_composition(ExecuteContext& ctx);

    public:
        std::string input_res = "color_hdr";
        std::string linear_depth_res = "linear_depth";
        std::string output_res = "fog_hdr";
        std::string output_res_target;
        bool fog_enabled = true;
        float max_distance = 1000.0f;

        std::set<const char*> compute_reads() const override;
        std::set<const char*> compute_writes() const override;
        std::vector<std::pair<std::string, std::string>> get_inplace_aliases() const override;
        std::vector<ResourceSpec> get_resource_specs() const override;
        RasterScopePlan raster_scope_plan() const override {
            return {output_res, 1, {}, {}, false, RasterScopePlan::Scope::Standalone};
        }
        void collect_scene_shader_usages(tc_scene_handle scene,
                                         const std::function<void(TcShader)>& emit) const override;
        void collect_scene_render_usages(tc_scene_handle scene,
                                         const std::function<void(TcShader)>& emit,
                                         ScenePipelineSelection* selection) const override;
    };

} // namespace termin
