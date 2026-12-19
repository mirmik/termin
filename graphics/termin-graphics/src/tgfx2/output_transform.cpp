#include "tgfx2/output_transform.hpp"

#include <algorithm>

#include <tcbase/tc_log.hpp>

#include "tgfx2/builtin_shader_sources.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/pixel_format_utils.hpp"
#include "tgfx2/render_context.hpp"
#include "tgfx2/tc_shader_bridge.hpp"

extern "C" {
#include "tgfx/resources/tc_shader_registry.h"
}

namespace tgfx {

    namespace {

        constexpr const char* kOutputTransformShaderUuid = "termin-engine-output-transform";
        constexpr const char* kMultiviewOutputTransformShaderUuid = "termin-engine-multiview-output-transform";

        enum class TargetEncodingMode : uint32_t { Linear = 0, HardwareSRGB = 1, ShaderSRGB = 2 };

        struct alignas(16) OutputTransformGpuParams {
            uint32_t sampled_input_is_srgb = 0;
            TargetEncodingMode target_encoding_mode = TargetEncodingMode::Linear;
            float dither_step = 0.0f;
            uint32_t dither_enabled = 0;
        };

        static_assert(sizeof(OutputTransformGpuParams) == 16);

    } // namespace

    OutputTransformRenderer::~OutputTransformRenderer() {
        close();
    }

    bool OutputTransformRenderer::record(RenderContext2& context,
                                         TextureHandle input,
                                         TextureHandle output,
                                         const OutputTransformParams& params) {
        if (!input || !output) {
            tc::Log::error("[OutputTransform] input and output textures are required");
            return false;
        }

        IRenderDevice& device = context.device();
        if (device_ && device_ != &device) {
            tc::Log::error("[OutputTransform] renderer cannot migrate between graphics devices");
            return false;
        }
        device_ = &device;

        const TextureDesc input_desc = device.texture_desc(input);
        const TextureDesc output_desc = device.texture_desc(output);
        if (input_desc.width == 0 || input_desc.height == 0 || output_desc.width == 0 || output_desc.height == 0) {
            tc::Log::error("[OutputTransform] source or target has zero extent");
            return false;
        }
        if (input_desc.sample_count != 1 || output_desc.sample_count != 1) {
            tc::Log::error("[OutputTransform] programmable transform requires single-sample textures");
            return false;
        }
        if (input_desc.array_layers != output_desc.array_layers) {
            tc::Log::error("[OutputTransform] source and target array layer counts differ");
            return false;
        }

        const bool multiview = output_desc.array_layers > 1;
        const auto& overlay = params.overlay;
        if (overlay.texture && (multiview || overlay.width <= 0 || overlay.height <= 0)) {
            tc::Log::error("[OutputTransform] overlay requires a positive size and a single-view output");
            return false;
        }
        if (multiview && (!device.capabilities().supports_multiview ||
                          output_desc.array_layers > device.capabilities().max_multiview_views)) {
            tc::Log::error("[OutputTransform] target layers exceed backend multiview capabilities");
            return false;
        }

        tc_shader_handle& selected_shader_handle = multiview ? multiview_shader_handle_ : shader_handle_;
        bool& selected_shader_failed = multiview ? multiview_shader_failed_ : shader_failed_;
        const char* selected_shader_uuid =
            multiview ? kMultiviewOutputTransformShaderUuid : kOutputTransformShaderUuid;
        // A missing catalog entry is latched until close(). With a valid
        // record, let the device retry a changed version or resolver.
        if (selected_shader_failed && tc_shader_handle_is_invalid(selected_shader_handle))
            return false;
        termin::Tgfx2ShaderView shader;
        if (!termin::builtin_shader_resolve_tgfx2(selected_shader_uuid, &selected_shader_handle, device_, &shader)) {
            if (!selected_shader_failed) {
                if (tc_shader_handle_is_invalid(selected_shader_handle))
                    tc::Log::error("[OutputTransform] failed to register built-in shader");
                else
                    tc::Log::error("[OutputTransform] failed to prepare built-in shader");
            }
            selected_shader_failed = true;
            return false;
        }
        selected_shader_failed = false;

        const bool dither_enabled = params.dither == OutputDitherMode::StableSpatial && params.target_rgb_bits > 0;
        const uint32_t quantization_levels = params.target_rgb_bits >= 31 ? 0u : ((1u << params.target_rgb_bits) - 1u);
        TargetEncodingMode encoding_mode = TargetEncodingMode::Linear;
        if (params.target_encoding == TextureEncoding::SRGB) {
            encoding_mode = is_srgb_format(output_desc.format) ? TargetEncodingMode::HardwareSRGB
                                                              : TargetEncodingMode::ShaderSRGB;
        }
        const OutputTransformGpuParams gpu_params{
            .sampled_input_is_srgb = params.sampled_input_encoding == TextureEncoding::SRGB ? 1u : 0u,
            .target_encoding_mode = encoding_mode,
            .dither_step = dither_enabled && quantization_levels > 0
                                ? 1.0f / static_cast<float>(quantization_levels)
                                : 0.0f,
            .dither_enabled = dither_enabled ? 1u : 0u,
        };

        if (multiview) {
            MultiviewRenderPassDesc pass;
            pass.view_count = output_desc.array_layers;
            pass.color_final_state = MultiviewColorFinalState::ShaderRead;
            ColorAttachmentDesc color;
            color.texture = output;
            color.load = LoadOp::DontCare;
            color.store = StoreOp::Store;
            pass.colors.push_back(color);
            if (!context.begin_multiview_pass(pass)) {
                tc::Log::error("[OutputTransform] failed to begin multiview output pass");
                return false;
            }
        } else {
            context.begin_pass(output);
        }
        context.set_viewport(0, 0, static_cast<int>(output_desc.width), static_cast<int>(output_desc.height));
        context.set_depth_test(false);
        context.set_depth_write(false);
        context.set_blend(false);
        context.set_cull(CullMode::None);
        context.bind_shader(context.fsq_vertex_shader(), shader.fragment_shader);

        VertexLayoutDesc fsq_layout;
        fsq_layout.stride = 4 * sizeof(float);
        fsq_layout.attribute_count = 2;
        fsq_layout.attributes[0] = {0, VertexFormat::Float2, 0, intern_vertex_semantic("position")};
        fsq_layout.attributes[1] = {
            1, VertexFormat::Float2, 2 * sizeof(float), intern_vertex_semantic("uv")};
        context.set_vertex_layout(fsq_layout);

        context.use_shader_resource_layout(shader.resolved_shader);
        context.bind_uniform_data("u_params", &gpu_params, sizeof(gpu_params));
        context.bind_texture("u_input", input);
        context.draw_fullscreen_quad();
        if (overlay.texture) {
            // Reuse the output shader and attachment. The viewport restricts
            // this second draw to the sprite, leaving the source unmodified.
            const OutputTransformGpuParams sprite_params{.target_encoding_mode = encoding_mode};
            context.set_viewport(overlay.x, overlay.y, overlay.width, overlay.height);
            context.set_blend(true);
            context.set_blend_func_separate(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha,
                                            BlendFactor::One, BlendFactor::OneMinusSrcAlpha);
            context.bind_uniform_data("u_params", &sprite_params, sizeof(sprite_params));
            context.bind_texture("u_input", overlay.texture);
            context.draw_fullscreen_quad();
            context.set_blend(false);
            context.set_viewport(0, 0, static_cast<int>(output_desc.width), static_cast<int>(output_desc.height));
        }
        context.end_pass();
        return true;
    }

    void OutputTransformRenderer::close() {
        device_ = nullptr;
        shader_handle_ = tc_shader_handle_invalid();
        multiview_shader_handle_ = tc_shader_handle_invalid();
        shader_failed_ = false;
        multiview_shader_failed_ = false;
    }

} // namespace tgfx
