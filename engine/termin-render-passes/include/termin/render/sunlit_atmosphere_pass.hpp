#pragma once

#include <termin/render/atmosphere_pass.hpp>
#include <tgfx2/capabilities.hpp>

namespace termin {

    TERMIN_RENDER_PASSES_API bool register_sunlit_atmosphere_resource_type();

    // One directional source, isotropic single scattering and local emission.
    // The unlit graph has no shadow bindings or lighting resource requirements.
    class TERMIN_RENDER_PASSES_API SunlitAtmospherePass final : public AtmospherePass {
    public:
        std::string shadow_res;
        std::string cloud_shadow_res;
        std::string atmosphere_res;
        int light_steps = 16;
        float light_distance = 120.0f;
        float local_step_size = 0.0f; // Zero preserves the uniform lattice.
        bool show_sample_count = false;
        bool half_resolution = false;
        bool refine_edges = true;
        bool skip_empty = false;
        bool single_shadow_sample = false;

        INSPECT_FIELD(SunlitAtmospherePass, input_res, "HDR Color", "string")
        INSPECT_FIELD(SunlitAtmospherePass, linear_depth_res, "Linear Inverse Depth", "string")
        INSPECT_FIELD(SunlitAtmospherePass, output_res, "HDR Output", "string")
        INSPECT_FIELD(SunlitAtmospherePass, output_res_target, "Output Target", "string")
        INSPECT_FIELD(SunlitAtmospherePass, fog_enabled, "Fog Enabled", "bool")
        INSPECT_FIELD(SunlitAtmospherePass, max_distance, "Maximum Distance (m)", "float")
        INSPECT_FIELD(SunlitAtmospherePass, step_size, "Ray Step (m)", "float")
        INSPECT_FIELD(SunlitAtmospherePass, local_step_size, "Minimum Local Step (m)", "float")
        INSPECT_FIELD(SunlitAtmospherePass, show_sample_count, "Output Ray Sample Count (RG)", "bool")
        INSPECT_FIELD(SunlitAtmospherePass, shadow_res, "Shadow Maps", "string")
        INSPECT_FIELD(SunlitAtmospherePass, cloud_shadow_res, "Cloud Shadow", "string")
        INSPECT_FIELD(SunlitAtmospherePass, atmosphere_res, "Transparent Atmosphere", "string")
        INSPECT_FIELD(SunlitAtmospherePass, light_steps, "Steps to Light", "int")
        INSPECT_FIELD(SunlitAtmospherePass, light_distance, "Distance to Light (m)", "float")
        INSPECT_FIELD(SunlitAtmospherePass, half_resolution, "Half Resolution", "bool")
        INSPECT_FIELD(SunlitAtmospherePass, refine_edges, "Recompute Depth Edges", "bool")
        INSPECT_FIELD(SunlitAtmospherePass, skip_empty, "Skip Empty Intervals", "bool")
        INSPECT_FIELD(SunlitAtmospherePass, single_shadow_sample, "Single Shadow Sample", "bool")
        INSPECT_TYPE_METADATA(SunlitAtmospherePass,
                              graph,
                              make_pass_graph_metadata({{"input_res", "fbo"},
                                                        {"linear_depth_res", "fbo"},
                                                        {"shadow_res", "shadow"},
                                                        {"cloud_shadow_res", "cloud_shadow"},
                                                        {"output_res_target", "fbo"}},
                                                       {{"output_res", "fbo"}, {"atmosphere_res", "sunlit_atmosphere"}},
                                                       {{"output_res_target", "output_res"}},
                                                       {"cloud_shadow_res", "linear_depth_res"},
                                                       {"atmosphere_res"}))

        SunlitAtmospherePass();
        ~SunlitAtmospherePass() override;
        void destroy() override;
        void collect_scene_render_usages(tc_scene_handle scene,
                                         const std::function<void(TcShader)>& emit,
                                         ScenePipelineSelection* selection) const override;
        static void register_type();
        static bool supports_profile(const tgfx::BackendCapabilities& caps);

        std::set<const char*> compute_reads() const override;
        std::set<const char*> compute_writes() const override;
        std::vector<ResourceSpec> get_resource_specs() const override;
        void execute(ExecuteContext& ctx) override;

    protected:
        bool uses_attachment_depth() const override {
            return linear_depth_res.empty();
        }
        const char* shader_uuid(uint32_t samples = 1) const override {
            if (uses_attachment_depth())
                return samples == 4 ? "termin-engine-sunlit-atmosphere-scene-msaa4"
                                    : "termin-engine-sunlit-atmosphere-scene";
            return cloud_shadow_res.empty() ? AtmospherePass::shader_uuid() : "termin-engine-sunlit-atmosphere-clouds";
        }

    private:
        struct Transfer;
        std::unique_ptr<Transfer> transfer_;
        const char* reconstruction_uuid() const;
    };

} // namespace termin
