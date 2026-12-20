#include <termin/render/atmosphere_pass.hpp>

#include "atmosphere_field.hpp"

#include <cmath>
#include <core/tc_scene_render_state.h>
#include <tcbase/tc_log.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/scene_render_services.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>

namespace termin {
    AtmospherePass::AtmospherePass()
        : AtmospherePass("AtmospherePass", "Atmosphere", "termin-engine-atmosphere") {}

    AtmospherePass::AtmospherePass(const char* type, const char* name, const char* shader)
        : FogCompositionPass(type, shader),
          noise_(std::make_unique<atmosphere_detail::NoiseTile>()) {
        set_pass_name(name);
        link_to_type_registry(type);
    }

    AtmospherePass::~AtmospherePass() = default;

    void AtmospherePass::destroy() {
        noise_->destroy();
    }

    bool AtmospherePass::prepare_atmosphere(ExecuteContext& ctx,
                                            Inputs& inputs,
                                            const atmosphere_detail::NoiseTile* shared_tile) {
        if (!ctx.ctx2 || !std::isfinite(step_size) || step_size <= 0 || double(max_distance) > 4096.0 * step_size) {
            tc::Log::error("[AtmospherePass] expected a context and positive step_size, at most 4096 base steps");
            return false;
        }
        if (!shared_tile && !noise_->prepare(ctx.ctx2->device()))
            return false;

        return prepare_inputs(ctx, inputs);
    }

    void AtmospherePass::bind_atmosphere(ExecuteContext& ctx,
                                         const Inputs& inputs,
                                         const tc_atmosphere* a,
                                         const atmosphere_detail::NoiseTile* shared_tile) const {
        struct Params {
            View view;
            float step;
            atmosphere_detail::Field field;
        };
        static_assert(sizeof(Params) == 144 + sizeof(atmosphere_detail::Field));
        const Params params{inputs.view, step_size, atmosphere_detail::pack_field(a)};
        ctx.ctx2->bind_uniform_data("fog", &params, sizeof(params));
        const auto& tile = shared_tile ? *shared_tile : *noise_;
        ctx.ctx2->bind_texture("coverage_tile", tile.texture, tile.sampler);
    }

    void AtmospherePass::execute(ExecuteContext& ctx) {
        const auto* services = require_scene_render_services(ctx, "AtmospherePass");
        Inputs inputs;
        if (!services || !prepare_atmosphere(ctx, inputs) || !begin_draw(ctx, inputs, shader_uuid(), main_program_))
            return;
        bind_atmosphere(ctx, inputs, tc_scene_get_atmosphere(services->scene.handle()));
        finish_composition(ctx);
    }

    void AtmospherePass::register_type() {
        auto descriptor =
            FramePassTypeDescriptorBuilder::native<AtmospherePass>("AtmospherePass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_input_res(inspect);
        _register_inspect_linear_depth_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_output_res_target(inspect);
        _register_inspect_fog_enabled(inspect);
        _register_inspect_max_distance(inspect);
        _register_inspect_step_size(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }
} // namespace termin
