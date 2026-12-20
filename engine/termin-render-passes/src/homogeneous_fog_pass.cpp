#include <termin/render/homogeneous_fog_pass.hpp>

#include <cmath>

#include <tcbase/tc_log.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/frame_graph_resource_registry.hpp>
#include <tgfx2/render_context.hpp>

namespace termin {
    bool register_homogeneous_fog_resource_type() {
        const FrameGraphResourceTypeDescriptor descriptor{
            .resource_type = "homogeneous_fog",
            .create = [](const ResourceSpec&) -> FrameGraphResource* { return new HomogeneousFogResource(); }};
        return frame_graph_resource_type_matches(descriptor) || register_frame_graph_resource_type(descriptor);
    }

    HomogeneousFogPass::HomogeneousFogPass()
        : FogCompositionPass("HomogeneousFogPass", "termin-engine-homogeneous-fog") {
        // With no auxiliary depth socket, use the very same depth attachment
        // that won the depth test for each opaque HDR sample.
        linear_depth_res.clear();
        set_pass_name("Homogeneous Fog");
        link_to_type_registry("HomogeneousFogPass");
    }

    const char* HomogeneousFogPass::shader_uuid(uint32_t samples) const {
        if (!uses_attachment_depth())
            return FogCompositionPass::shader_uuid();
        return samples == 4 ? "termin-engine-homogeneous-fog-scene-msaa4" : "termin-engine-homogeneous-fog-scene";
    }

    std::set<const char*> HomogeneousFogPass::compute_writes() const {
        auto writes = FogCompositionPass::compute_writes();
        if (!fog_res.empty())
            writes.insert(fog_res.c_str());
        return writes;
    }

    std::vector<ResourceSpec> HomogeneousFogPass::get_resource_specs() const {
        auto specs = FogCompositionPass::get_resource_specs();
        if (!fog_res.empty())
            specs.push_back(ResourceSpec{fog_res, "homogeneous_fog", std::nullopt, std::nullopt, std::nullopt});
        return specs;
    }

    void HomogeneousFogPass::execute(ExecuteContext& ctx) {
        HomogeneousFogResource* output = nullptr;
        if (!fog_res.empty()) {
            output = ctx.get_frame_graph_resource_as<HomogeneousFogResource>(fog_res);
            if (!output) {
                tc::Log::error("[HomogeneousFogPass] missing fog parameter output '%s'", fog_res.c_str());
                return;
            }
            output->valid = false;
        }
        if (!std::isfinite(extinction) || extinction < 0 || !scattering_color.is_finite() || scattering_color.x < 0 ||
            scattering_color.y < 0 || scattering_color.z < 0) {
            tc::Log::error("[HomogeneousFogPass] extinction and linear RGB must be finite and nonnegative");
            return;
        }
        struct FogParams {
            View view;
            float extinction;
            float scattering_color[3];
            float padding;
        };
        static_assert(sizeof(FogParams) == 160);
        FogParams params{
            {}, extinction, {float(scattering_color.x), float(scattering_color.y), float(scattering_color.z)}, 0};
        if (!begin_composition(ctx, params.view))
            return;
        ctx.ctx2->bind_uniform_data("fog", &params, sizeof(params));
        finish_composition(ctx);
        if (output) {
            const auto& camera = *ctx.view.primary_view();
            auto& data = output->params;
            data.extinction = params.extinction;
            data.max_distance = params.view.max_distance;
            for (int i = 0; i < 3; ++i) {
                data.scattering_color[i] = params.scattering_color[i];
                // In orthographic views rays start on the camera's Y=0
                // plane. In perspective the ray starts at the eye.
                data.orthographic_axis[i] = camera.projection(3, 3) == 0 ? 0.0f : float(camera.view(1, i));
            }
            output->valid = true;
        }
    }

    void HomogeneousFogPass::register_type() {
        auto descriptor =
            FramePassTypeDescriptorBuilder::native<HomogeneousFogPass>("HomogeneousFogPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_input_res(inspect);
        _register_inspect_linear_depth_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_fog_res(inspect);
        _register_inspect_output_res_target(inspect);
        _register_inspect_fog_enabled(inspect);
        _register_inspect_max_distance(inspect);
        _register_inspect_extinction(inspect);
        _register_inspect_scattering_color(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }
} // namespace termin
