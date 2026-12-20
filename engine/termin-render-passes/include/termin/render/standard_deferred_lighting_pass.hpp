#pragma once

#include <set>
#include <string>
#include <vector>

#include <termin/lighting/sky_visibility.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/resource_spec.hpp>
#include <termin/render_passes/export.h>
#include <tgfx2/handles.hpp>

namespace tgfx {
    class IRenderDevice;
}

namespace termin {

    class TERMIN_RENDER_PASSES_API StandardDeferredLightingPass final : public CxxFramePass {
    public:
        std::string base_ao_res = "gbuffer_base_ao";
        std::string normal_rough_res = "gbuffer_normal_rough";
        std::string metal_emit_res = "gbuffer_metal_emit";
        std::string depth_res = "scene_depth";
        std::string background_res = "background_color";
        std::string shadow_res = "shadow_maps";
        std::string environment_res;
        std::string cloud_shadow_res;
        std::string output_res = "color_hdr";
        std::string camera_name;

        INSPECT_FIELD(StandardDeferredLightingPass, base_ao_res, "Base + AO", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, normal_rough_res, "Normal + Roughness", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, metal_emit_res, "Metallic + Emission", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, depth_res, "Scene Depth", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, background_res, "Background", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, shadow_res, "Shadow Maps", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, environment_res, "Environment Lighting", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, cloud_shadow_res, "Cloud Shadow", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, output_res, "HDR Color", "string")
        INSPECT_FIELD(StandardDeferredLightingPass, camera_name, "Camera", "string")
        INSPECT_TYPE_METADATA(StandardDeferredLightingPass,
                              graph,
                              make_pass_graph_metadata({{"base_ao_res", "color_texture"},
                                                        {"normal_rough_res", "color_texture"},
                                                        {"metal_emit_res", "color_texture"},
                                                        {"depth_res", "depth_texture"},
                                                        {"background_res", "color_texture"},
                                                        {"shadow_res", "shadow"},
                                                        {"environment_res", "environment_lighting"},
                                                        {"cloud_shadow_res", "cloud_shadow"}},
                                                       {{"output_res", "color_texture"}}, {},
                                                       {"environment_res", "cloud_shadow_res"}))

        StandardDeferredLightingPass();
        static void register_type();

        std::set<const char*> compute_reads() const override;
        std::set<const char*> compute_writes() const override;
        std::vector<ResourceSpec> get_resource_specs() const override;
        void execute(ExecuteContext& ctx) override;
        void destroy() override;

    private:
        tgfx::IRenderDevice* device_ = nullptr;
        tgfx::SamplerHandle nearest_sampler_;
        tgfx::SamplerHandle shadow_sampler_;
        SkyVisibilityAtlas sky_visibility_;
    };

} // namespace termin
