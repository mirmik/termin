#pragma once

#include <termin/geom/vec3.hpp>
#include <termin/render/fog_composition_pass.hpp>
#include <tgfx/frame_graph_resource.hpp>

namespace termin {

    // Per-view parameters for the transparent phase following the opaque fog draw.
    struct SurfaceFog {
        float scattering_color[3], extinction;
        float orthographic_axis[3], max_distance;
    };
    static_assert(sizeof(SurfaceFog) == 32);

    class TERMIN_RENDER_PASSES_API HomogeneousFogResource final : public FrameGraphResource {
    public:
        SurfaceFog params{};
        bool valid = false;
        const char* resource_type() const override {
            return "homogeneous_fog";
        }
    };

    TERMIN_RENDER_PASSES_API bool register_homogeneous_fog_resource_type();

    class TERMIN_RENDER_PASSES_API HomogeneousFogPass final : public FogCompositionPass {
    public:
        std::string fog_res;
        float extinction = 0.02f;
        Vec3 scattering_color{0.55, 0.65, 0.75};

        INSPECT_FIELD(HomogeneousFogPass, input_res, "HDR Color", "string")
        INSPECT_FIELD(HomogeneousFogPass, linear_depth_res, "Linear Inverse Depth", "string")
        INSPECT_FIELD(HomogeneousFogPass, output_res, "HDR Output", "string")
        INSPECT_FIELD(HomogeneousFogPass, fog_res, "Fog Parameters", "string")
        INSPECT_FIELD(HomogeneousFogPass, output_res_target, "Output Target", "string")
        INSPECT_FIELD(HomogeneousFogPass, fog_enabled, "Fog Enabled", "bool")
        INSPECT_FIELD(HomogeneousFogPass, max_distance, "Maximum Distance (m)", "float")
        INSPECT_FIELD(HomogeneousFogPass, extinction, "Extinction (1/m)", "float")
        INSPECT_FIELD(HomogeneousFogPass, scattering_color, "Scattering (linear RGB)", "vec3")
        INSPECT_TYPE_METADATA(
            HomogeneousFogPass,
            graph,
            make_pass_graph_metadata({{"input_res", "fbo"}, {"linear_depth_res", "fbo"}, {"output_res_target", "fbo"}},
                                     {{"output_res", "fbo"}, {"fog_res", "homogeneous_fog"}},
                                     {{"output_res_target", "output_res"}},
                                     {"linear_depth_res"},
                                     {"fog_res"}))

        HomogeneousFogPass();
        static void register_type();
        std::set<const char*> compute_writes() const override;
        std::vector<ResourceSpec> get_resource_specs() const override;
        void execute(ExecuteContext& ctx) override;

    protected:
        bool uses_attachment_depth() const override {
            return linear_depth_res.empty();
        }
        const char* shader_uuid(uint32_t samples = 1) const override;
    };

} // namespace termin
