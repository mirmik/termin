#pragma once

#include <memory>
#include <termin/render/fog_composition_pass.hpp>

struct tc_atmosphere;
namespace termin::atmosphere_detail {
    class NoiseTile;
}

namespace termin {

    class TERMIN_RENDER_PASSES_API AtmospherePass : public FogCompositionPass {
    public:
        float step_size = 1.0f;

        INSPECT_FIELD(AtmospherePass, input_res, "HDR Color", "string")
        INSPECT_FIELD(AtmospherePass, linear_depth_res, "Linear Inverse Depth", "string")
        INSPECT_FIELD(AtmospherePass, output_res, "HDR Output", "string")
        INSPECT_FIELD(AtmospherePass, output_res_target, "Output Target", "string")
        INSPECT_FIELD(AtmospherePass, fog_enabled, "Fog Enabled", "bool")
        INSPECT_FIELD(AtmospherePass, max_distance, "Maximum Distance (m)", "float")
        INSPECT_FIELD(AtmospherePass, step_size, "Ray Step (m)", "float")
        INSPECT_TYPE_METADATA(
            AtmospherePass,
            graph,
            make_pass_graph_metadata({{"input_res", "fbo"}, {"linear_depth_res", "fbo"}, {"output_res_target", "fbo"}},
                                     {{"output_res", "fbo"}},
                                     {{"output_res_target", "output_res"}}))

        AtmospherePass();
        ~AtmospherePass() override;
        void destroy() override;
        static void register_type();
        void execute(ExecuteContext& ctx) override;

    protected:
        AtmospherePass(const char* type, const char* name, const char* shader);
        bool prepare_atmosphere(ExecuteContext& ctx,
                                Inputs& inputs,
                                const atmosphere_detail::NoiseTile* shared_tile = nullptr);
        void bind_atmosphere(ExecuteContext& ctx,
                             const Inputs& inputs,
                             const tc_atmosphere* atmosphere,
                             const atmosphere_detail::NoiseTile* shared_tile = nullptr) const;

    private:
        std::unique_ptr<atmosphere_detail::NoiseTile> noise_;
    };

} // namespace termin
