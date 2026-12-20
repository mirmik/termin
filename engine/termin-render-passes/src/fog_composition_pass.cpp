#include <termin/render/fog_composition_pass.hpp>

#include <cmath>
#include <span>

#include <tcbase/tc_log.hpp>
#include <termin/render/execute_context.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

namespace termin {
    namespace {
        bool is_hdr(tgfx::PixelFormat format) {
            return format == tgfx::PixelFormat::RGBA16F || format == tgfx::PixelFormat::RGBA32F;
        }
    } // namespace

    std::set<const char*> FogCompositionPass::compute_reads() const {
        std::set<const char*> reads{input_res.c_str()};
        if (!linear_depth_res.empty())
            reads.insert(linear_depth_res.c_str());
        if (!output_res_target.empty())
            reads.insert(output_res_target.c_str());
        return reads;
    }

    std::set<const char*> FogCompositionPass::compute_writes() const {
        return {output_res.c_str()};
    }

    std::vector<std::pair<std::string, std::string>> FogCompositionPass::get_inplace_aliases() const {
        if (output_res_target.empty())
            return {};
        return {{output_res_target, output_res}};
    }

    std::vector<ResourceSpec> FogCompositionPass::get_resource_specs() const {
        ResourceSpec output{output_res};
        output.format = "rgba16f";
        output.has_depth = false;
        return {std::move(output)};
    }

    void FogCompositionPass::collect_scene_shader_usages(tc_scene_handle scene,
                                                         const std::function<void(TcShader)>& emit) const {
        collect_scene_render_usages(scene, emit, nullptr);
    }

    void FogCompositionPass::collect_scene_render_usages(tc_scene_handle,
                                                         const std::function<void(TcShader)>& emit,
                                                         ScenePipelineSelection* selection) const {
        TcShader shader(
            tgfx::register_builtin_shader_from_catalog(shader_uuid(selection ? selection->target.sample_count : 1)));
        if (emit)
            emit(shader);
        if (selection)
            selection->add_fullscreen(shader);
        else if (emit && uses_attachment_depth())
            emit(TcShader(tgfx::register_builtin_shader_from_catalog(shader_uuid(4))));
    }

    bool FogCompositionPass::begin_composition(ExecuteContext& ctx, View& view) {
        Inputs inputs;
        if (!prepare_inputs(ctx, inputs))
            return false;
        view = inputs.view;
        return begin_draw(ctx, inputs, shader_uuid(inputs.samples), main_program_);
    }

    bool FogCompositionPass::prepare_inputs(ExecuteContext& ctx, Inputs& inputs) const {
        const auto* camera = ctx.view.primary_view();
        if (!ctx.ctx2 || !camera) {
            tc::Log::error("[%s] a render context and primary camera are required", type_name_);
            return false;
        }
        auto& render = *ctx.ctx2;
        auto& device = render.device();
        const auto color = ctx.tex2_reads.find(input_res);
        const bool attachment = uses_attachment_depth();
        const auto& depth_inputs = attachment ? ctx.tex2_depth_reads : ctx.tex2_reads;
        const auto& depth_name = attachment ? input_res : linear_depth_res;
        const auto depth = depth_inputs.find(depth_name);
        const auto output = ctx.tex2_writes.find(output_res);
        if (color == ctx.tex2_reads.end() || !color->second || depth == depth_inputs.end() || !depth->second ||
            output == ctx.tex2_writes.end() || !output->second || output->second == color->second ||
            output->second == depth->second) {
            tc::Log::error("[%s] expected HDR '%s', %s depth '%s' and a separate output '%s'",
                           type_name_,
                           input_res.c_str(),
                           attachment ? "attachment" : "linear_inverse",
                           depth_name.c_str(),
                           output_res.c_str());
            return false;
        }
        const auto hdr = device.texture_desc(color->second);
        const auto z = device.texture_desc(depth->second);
        const auto target = device.texture_desc(output->second);
        const auto samples = target.sample_count;
        if (target.array_layers != 1 || hdr.array_layers != 1 || z.array_layers != 1 || hdr.sample_count != samples ||
            z.sample_count != samples ||
            (samples != 1 && !(attachment && samples == 4 && device.capabilities().supports_sample_shading))) {
            tc::Log::error(
                "[%s] HDR, depth and output require matching 2D samples (1x or scene depth with 4x sample shading)",
                type_name_);
            return false;
        }
        if (!target.width || !target.height || hdr.width != target.width || hdr.height != target.height ||
            z.width != target.width || z.height != target.height) {
            tc::Log::error("[%s] expected equal extents, got HDR %ux%u, depth %ux%u, output %ux%u",
                           type_name_,
                           hdr.width,
                           hdr.height,
                           z.width,
                           z.height,
                           target.width,
                           target.height);
            return false;
        }
        const bool valid_depth = attachment
                                     ? z.format == tgfx::PixelFormat::D32F
                                     : (z.format == tgfx::PixelFormat::R16F || z.format == tgfx::PixelFormat::R32F);
        if (!is_hdr(hdr.format) || !is_hdr(target.format) || !valid_depth) {
            tc::Log::error("[%s] expected RGBA16F/32F color and %s depth",
                           type_name_,
                           attachment ? "D32F scene" : "R16F/32F linear_inverse");
            return false;
        }

        Mat44 inverse_projection, inverse_view;
        if (!std::isfinite(camera->near_clip) || !std::isfinite(camera->far_clip) ||
            camera->near_clip >= camera->far_clip || !camera->projection.try_inverse(inverse_projection) ||
            !camera->view.try_inverse(inverse_view)) {
            tc::Log::error("[%s] invalid clipping range or singular camera transform", type_name_);
            return false;
        }
        if (!std::isfinite(max_distance) || max_distance < 0) {
            tc::Log::error("[%s] max_distance must be finite and nonnegative", type_name_);
            return false;
        }
        inputs.view = {inverse_projection.to_float(),
                       inverse_view.to_float(),
                       float(camera->near_clip),
                       float(camera->far_clip),
                       fog_enabled ? max_distance : 0.0f};

        inputs.color = color->second;
        inputs.depth = depth->second;
        inputs.width = target.width;
        inputs.height = target.height;
        inputs.samples = samples;
        return true;
    }

    bool FogCompositionPass::begin_draw(ExecuteContext& ctx,
                                        const Inputs& inputs,
                                        const char* uuid,
                                        Program& program,
                                        tgfx::TextureHandle intermediate) const {
        auto& render = *ctx.ctx2;
        auto& device = render.device();
        if (program.uuid != uuid) {
            program.uuid = uuid;
            program.handle = tc_shader_handle_invalid();
        }
        Tgfx2ShaderView shader;
        const auto vertex = render.fsq_vertex_shader();
        if (!vertex || !builtin_shader_resolve_tgfx2(uuid, &program.handle, &device, &shader) ||
            !shader.fragment_shader) {
            tc::Log::error("[%s] fullscreen shader is unavailable", type_name_);
            return false;
        }
        const FrameGraphColorAttachment attachment{output_res.c_str(), tgfx::LoadOp::DontCare};
        tgfx::RenderPassDesc pass;
        uint32_t width = inputs.width, height = inputs.height;
        if (intermediate) {
            const auto target = device.texture_desc(intermediate);
            width = target.width;
            height = target.height;
            pass.colors.push_back({.texture = intermediate, .resolve_texture = {}, .load = tgfx::LoadOp::DontCare});
        } else if (!ctx.build_render_pass(std::span(&attachment, 1), nullptr, pass)) {
            tc::Log::error("[%s] invalid output '%s'", type_name_, output_res.c_str());
            return false;
        }
        if (!render.begin_pass(pass)) {
            tc::Log::error("[%s] failed to begin fullscreen pass", type_name_);
            return false;
        }
        render.set_viewport(0, 0, static_cast<int>(width), static_cast<int>(height));
        render.set_depth_test(false);
        render.set_depth_write(false);
        render.set_blend(false);
        render.set_cull(tgfx::CullMode::None);
        render.clear_resource_bindings();
        render.bind_shader(vertex, shader.fragment_shader);
        render.use_shader_resource_layout(shader.resolved_shader);
        render.bind_texture("scene_hdr", inputs.color);
        render.bind_texture(uses_attachment_depth() ? "scene_depth" : "linear_depth", inputs.depth);
        return true;
    }

    void FogCompositionPass::finish_composition(ExecuteContext& ctx) {
        ctx.ctx2->draw_fullscreen_quad();
        ctx.ctx2->end_pass();
    }
} // namespace termin
