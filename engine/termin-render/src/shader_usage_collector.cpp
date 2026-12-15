#include <termin/render/shader_usage_collector.hpp>

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include <core/tc_drawable_protocol.h>
#include <core/tc_scene.h>
#include <core/tc_scene_drawable.h>
#include <tcbase/tc_log.hpp>
#include <termin/render/drawable.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/render_pipeline.hpp>
#include <termin/render/raster_plan.hpp>
#include <termin/render/material_pipeline.hpp>
#include <tgfx2/tc_shader_bridge.hpp>
#include <stdexcept>
#include <termin/render/scene_shader_usage_provider.hpp>
#include <tgfx/resources/tc_material.h>

namespace termin {

    namespace {

        struct ShaderUsageCollectContext {
            std::vector<TcShader>* shaders = nullptr;
            std::unordered_set<std::string>* seen = nullptr;
            const char* log_context = "collect_scene_shader_usages";
        };

        static void append_shader_usage(TcShader shader, ShaderUsageCollectContext* ctx) {
            if (!ctx || !ctx->shaders || !ctx->seen) {
                return;
            }

            const auto version = shader.read();
            if (!version) {
                tc::Log::warn("%s: drawable emitted invalid shader", ctx->log_context);
                return;
            }

            const char* uuid = version->uuid;
            const char* name = version->name ? version->name : "";
            if (uuid[0] == '\0') {
                tc::Log::warn("%s: shader '%s' has empty uuid", ctx->log_context, name);
                return;
            }

            if (!version->fragment_source || version->fragment_source[0] == '\0') {
                tc::Log::warn("%s: shader '%s' [%s] has no fragment source", ctx->log_context, name, uuid);
                return;
            }

            if (ctx->seen->insert(uuid).second) {
                ctx->shaders->push_back(TcShader::snapshot(version.get()));
            }
        }

    } // namespace

    tgfx::PipelineCacheKey ScenePipelineUsage::resolve(tgfx::IRenderDevice& device) const {
        const auto source = shader.read();
        Tgfx2ShaderView view;
        if (!source || !tc_shader_resolve_tgfx2(source.get(), &device, &view))
            throw std::runtime_error("failed to resolve scene graphics pipeline shader");
        auto key = state;
        key.vertex_shader = view.vertex_shader;
        key.fragment_shader = view.fragment_shader;
        if (input == Input::MaterialMesh) {
            const auto semantics = material_mesh_vertex_input_for_shader(view.resolved_shader.get(),
                                                                          MaterialMeshVertexInput::FullMaterial);
            tgfx::VertexLayoutDesc filtered{};
            if (key.vertex_layouts.size() != 1 ||
                !material_mesh_vertex_layout(key.vertex_layouts.front(), semantics, filtered))
                throw std::runtime_error(std::string("invalid material vertex input for ") + source->uuid);
            key.vertex_layouts.front() = filtered;
        }
        for (auto& layout : key.vertex_layouts)
            layout = tgfx::make_vertex_layout_desc(layout);
        key.vertex_layouts_hash = tgfx::hash_vertex_layout_descs(key.vertex_layouts.data(),
                                                                 uint32_t(key.vertex_layouts.size()));
        return key;
    }

    std::vector<TcShader> collect_scene_shader_usages(tc_scene_handle scene) {
        std::vector<TcShader> shaders;

        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("collect_scene_shader_usages: invalid scene handle");
            return shaders;
        }

        tc::Log::error("collect_scene_shader_usages: scene-only drawable shader collection was removed; "
                       "use collect_shader_usages_for_pipeline(scene, pipeline) so passes provide RenderItem phases "
                       "and shader contracts");
        return shaders;
    }

    std::vector<TcShader> collect_shader_usages_for_pipeline(tc_scene_handle scene, const RenderPipeline& pipeline) {
        return collect_render_usages_for_pipeline(scene, pipeline, tgfx::PixelFormat::Undefined, nullptr);
    }

    std::vector<TcShader> collect_render_usages_for_pipeline(tc_scene_handle scene, const RenderPipeline& pipeline,
                                                             tgfx::PixelFormat output,
                                                             std::vector<ScenePipelineUsage>* plans) {
        std::vector<TcShader> shaders;
        std::unordered_set<std::string> seen;

        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("collect_shader_usages_for_pipeline: invalid scene handle");
            return shaders;
        }
        if (!pipeline.is_valid()) {
            tc::Log::error("collect_shader_usages_for_pipeline: invalid render pipeline");
            return shaders;
        }

        ShaderUsageCollectContext ctx{&shaders, &seen, "collect_shader_usages_for_pipeline"};
        const auto targets = plans ? plan_raster_targets(pipeline, output) : RasterTargets{};
        const size_t pass_count = pipeline.pass_count();
        for (size_t i = 0; i < pass_count; ++i) {
            const tc_pass* pass = pipeline.get_pass_at(i);
            if (!pass || !pass->enabled || pass->passthrough) {
                continue;
            }

            const CxxFramePass* cxx_pass = CxxFramePass::from_tc(pass);
            if (!cxx_pass) {
                tc::Log::warn("collect_shader_usages_for_pipeline: skipping non-C++ pass '%s'",
                              tc_pass_type_name(pass));
                continue;
            }

            const auto* scene_provider = dynamic_cast<const SceneShaderUsageProvider*>(cxx_pass);
            if (!scene_provider) {
                continue;
            }
            auto emit = [&](TcShader shader) { append_shader_usage(shader, &ctx); };
            if (auto target = targets.find(pass); target != targets.end()) {
                ScenePipelineSelection selection{target->second, *plans};
                scene_provider->collect_scene_render_usages(scene, emit, &selection);
            } else {
                scene_provider->collect_scene_shader_usages(scene, emit);
            }
        }

        return shaders;
    }

} // namespace termin
