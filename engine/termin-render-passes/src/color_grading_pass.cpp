#include <termin/render/color_grading_pass.hpp>
#include <termin/render/execute_context.hpp>

#include "color_grading_lut.hpp"
#include "color_grading_inspect.hpp"
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>
#include <tcbase/tc_log.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace termin {
    namespace {
        constexpr const char* mono_shader = "termin-engine-color-grading";
        constexpr const char* multiview_shader = "termin-engine-multiview-color-grading";

        struct alignas(16) ColorGradingParams {
            float exposure_balance[4];
            float contrast, saturation;
            int32_t method;
            float lut_weight;
            float lift[4], inverse_gamma[4], gain[4];
            int32_t cube[4];
        };
        static_assert(sizeof(ColorGradingParams) == 96);
    }

    ColorGradingPass::ColorGradingPass(const std::string& input, const std::string& output, float ev, int curve)
        : input_res(input), output_res(output) {
        exposure_ev = ev;
        method = curve;
        pass_name_set("ColorGrading");
        link_to_type_registry("ColorGradingPass");
    }

    ColorGradingPass::~ColorGradingPass() {
        destroy();
    }

    std::set<const char*> ColorGradingPass::compute_reads() const {
        std::set<const char*> reads;
        if (!input_res.empty()) {
            reads.insert(input_res.c_str());
        }
        if (!output_res_target.empty()) {
            reads.insert(output_res_target.c_str());
        }
        return reads;
    }

    std::set<const char*> ColorGradingPass::compute_writes() const {
        return {output_res.c_str()};
    }

    std::vector<std::pair<std::string, std::string>> ColorGradingPass::get_inplace_aliases() const {
        if (output_res_target.empty()) {
            return {};
        }
        return {{output_res_target, output_res}};
    }

    int ColorGradingPass::validate_lut(const std::string& data) {
        return color_grading_detail::CubeAtlas::parse(data).edge;
    }

    void ColorGradingPass::set_lut(std::string data) {
        if (lut_ != data) {
            lut_ = std::move(data);
            lut_dirty_ = true;
        }
    }

    bool ColorGradingPass::prepare_lut(tgfx::RenderContext2& render) {
        if (!lut_dirty_)
            return true;
        color_grading_detail::CubeAtlas atlas;
        try {
            atlas = color_grading_detail::CubeAtlas::parse(lut_);
        } catch (const std::invalid_argument& error) {
            tc::Log::error("[ColorGradingPass] Invalid .cube, LUT disabled: %s", error.what());
        }

        // Even a disabled LUT needs a valid 2D binding for multiview (its
        // scene input is an array texture). The empty atlas is a single texel.
        auto& device = render.device();
        tgfx::TextureDesc desc{};
        desc.width = atlas.width;
        desc.height = atlas.height;
        desc.format = tgfx::PixelFormat::RGBA16F;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        auto replacement = device.create_texture(desc);
        if (!replacement) {
            tc::Log::error("[ColorGradingPass] Cannot create LUT texture");
            return false;
        }
        try {
            const std::span<const uint16_t> pixels(atlas.pixels);
            device.upload_texture(replacement, {reinterpret_cast<const uint8_t*>(pixels.data()), pixels.size_bytes()});
        } catch (...) {
            device.destroy(replacement);
            tc::Log::error("[ColorGradingPass] LUT upload failed");
            throw;
        }
        if (lut_texture_)
            render.defer_destroy(lut_texture_);
        lut_texture_ = replacement;
        lut_size_ = atlas.edge;
        tiles_ = atlas.columns;
        lut_dirty_ = false;
        return true;
    }

    void ColorGradingPass::execute(ExecuteContext& ctx) {
        if (!ctx.ctx2) {
            tc::Log::error("[ColorGradingPass] Missing render context");
            return;
        }
        auto& render = *ctx.ctx2;
        auto& device = render.device();
        const auto input = ctx.tex2_reads.find(input_res);
        const auto output = ctx.tex2_writes.find(output_res);
        if (input == ctx.tex2_reads.end() || !input->second || output == ctx.tex2_writes.end() || !output->second) {
            tc::Log::error("[ColorGradingPass] Missing input '%s' or output '%s'", input_res.c_str(), output_res.c_str());
            return;
        }
        if (device_ != &device || lifetime_.expired()) {
            destroy();
            device_ = &device;
            lifetime_ = device.lifetime_token();
        }
        const auto desc = device.texture_desc(output->second);
        if (!desc.width || !desc.height || !prepare_lut(render))
            return;

        Tgfx2ShaderView shader;
        const char* uuid = multiview_mode_ ? multiview_shader : mono_shader;
        const auto vertex = render.fsq_vertex_shader();
        if (!vertex || !builtin_shader_resolve_tgfx2(uuid, &shader_handle_, &device, &shader) || !shader.fragment_shader) {
            tc::Log::error("[ColorGradingPass] Cannot resolve fullscreen shader %s", uuid);
            return;
        }

        const auto settings = effective_settings();
        ColorGradingParams params{};
        params.exposure_balance[0] = std::exp2(settings.exposure_ev + settings.temperature + 0.5f * settings.tint);
        params.exposure_balance[1] = std::exp2(settings.exposure_ev - 0.5f * settings.tint);
        params.exposure_balance[2] = std::exp2(settings.exposure_ev - settings.temperature + 0.5f * settings.tint);
        params.contrast = settings.contrast;
        params.saturation = settings.saturation;
        params.method = settings.method;
        params.lut_weight = lut_size_ ? std::clamp(settings.lut_weight, 0.0f, 1.0f) : 0.0f;
        for (int i = 0; i < 3; ++i) {
            params.lift[i] = static_cast<float>(settings.lift[i]);
            params.inverse_gamma[i] = 1.0f / std::max(0.001f, static_cast<float>(settings.gamma[i]));
            params.gain[i] = static_cast<float>(settings.gain[i]);
        }
        params.cube[0] = lut_size_;
        params.cube[1] = tiles_;

        if (multiview_mode_) {
            tgfx::MultiviewRenderPassDesc pass;
            pass.colors.push_back({.texture = output->second, .resolve_texture = {}, .load = tgfx::LoadOp::DontCare});
            pass.view_count = 2;
            pass.color_final_state = tgfx::MultiviewColorFinalState::ColorAttachment;
            if (!render.begin_multiview_pass(pass)) {
                tc::Log::error("[ColorGradingPass] Cannot begin multiview pass");
                return;
            }
        } else {
            render.begin_pass(output->second);
        }
        render.set_viewport(0, 0, static_cast<int>(desc.width), static_cast<int>(desc.height));
        render.set_depth_test(false);
        render.set_depth_write(false);
        render.set_blend(false);
        render.set_cull(tgfx::CullMode::None);
        render.clear_resource_bindings();
        render.bind_shader(vertex, shader.fragment_shader);
        render.use_shader_resource_layout(shader.resolved_shader);
        render.bind_uniform_data("u_params", &params, sizeof(params));
        render.bind_texture("u_input", input->second);
        render.bind_texture("u_lut", lut_texture_);
        render.draw_fullscreen_quad();
        render.end_pass();
    }

    void ColorGradingPass::destroy() {
        if (lut_texture_ && !lifetime_.expired())
            device_->destroy(lut_texture_);
        lut_texture_ = {};
        lut_dirty_ = true;
        device_ = nullptr;
        lifetime_.reset();
        shader_handle_ = tc_shader_handle_invalid();
    }

    void ColorGradingPass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<ColorGradingPass>("ColorGradingPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_input_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_output_res_target(inspect);
        register_grading_fields<ColorGradingPass>(inspect, "ColorGradingPass");
        _register_inspect_lut(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

    MultiviewColorGradingPass::MultiviewColorGradingPass(const std::string& input,
                                                         const std::string& output,
                                                         float exposure_value,
                                                         int method_value)
        : ColorGradingPass(input, output, exposure_value, method_value) {
        multiview_mode_ = true;
        pass_name_set("MultiviewColorGrading");
        link_to_type_registry("MultiviewColorGradingPass");
    }

    void MultiviewColorGradingPass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<MultiviewColorGradingPass>(
            "MultiviewColorGradingPass", "termin-render-passes", "ColorGradingPass");
        auto& inspect = descriptor.inspect();
        MultiviewColorGradingPass::_register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

} // namespace termin
