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
#include <termin/render/render_item_collection.hpp>
#include <termin/render/render_item_submission.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_mesh_bridge.hpp>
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

    void ScenePipelineSelection::add(const TcShader& shader, const tgfx::PipelineCacheLookupKey& key,
                                     ScenePipelineUsage::Input input) const {
        for (const auto& usage : usages)
            if (usage.input == input && tc_shader_handle_eq(usage.shader.handle, shader.handle) &&
                tgfx::PipelineCacheKeyEqual{}(usage.state, key))
                return;
        auto version = shader.read();
        if (version && tc_shader_is_executable(version.get()))
            usages.push_back({TcShader::snapshot(version.get()), tgfx::PipelineCacheKey(key), input});
    }

    void ScenePipelineSelection::add_mesh(const TcShader& shader, const tc_render_item& item,
                                          ScenePipelineUsage::Input input, tgfx::RasterState raster) const {
        if (item.kind != TC_RENDER_ITEM_KIND_MESH) return;
        auto mesh = read_render_item_mesh(item.payload.mesh);
        tgfx::VertexLayoutDesc layout{};
        tgfx::PipelineCacheLookupKey key;
        static_cast<tgfx::PipelineCacheKeyState&>(key) = target;
        if (!mesh || !tgfx::describe_tc_submesh(mesh.get(), item.payload.mesh.submesh_index, layout, key.topology))
            return;
        key.raster = raster;
        key.raster.cull = render_item_cull_mode(item, raster.cull);
        key.blend = inputs.blend;
        key.blend.enabled = false;
        key.depth_stencil.depth_test = key.depth_stencil.depth_write = key.depth_format != tgfx::PixelFormat::Undefined;
        key.vertex_layouts = std::span(&layout, 1);
        key.vertex_layouts_hash = tgfx::hash_vertex_layout_descs(&layout, 1);
        add(shader, key, input);
    }

    void ScenePipelineSelection::add_fullscreen(const TcShader& shader) const {
        tgfx::PipelineCacheLookupKey key;
        static_cast<tgfx::PipelineCacheKeyState&>(key) = target;
        key.depth_format = tgfx::PixelFormat::Undefined;
        key.depth_stencil.depth_test = key.depth_stencil.depth_write = false;
        key.raster.cull = tgfx::CullMode::None;
        key.blend.src_alpha = key.blend.src_color;
        key.blend.dst_alpha = key.blend.dst_color;
        auto layout = tgfx::RenderContext2::fullscreen_quad_vertex_layout_desc();
        key.vertex_layouts = std::span(&layout, 1);
        key.vertex_layouts_hash = tgfx::hash_vertex_layout_descs(&layout, 1);
        add(shader, key, ScenePipelineUsage::Input::Fullscreen);
    }

    tgfx::PipelineCacheKey ScenePipelineUsage::resolve(tgfx::RenderContext2& context,
                                                       const tgfx::PreparedShader* prepared) const {
        const auto source = shader.read();
        Tgfx2ShaderView view;
        if (!source || !tc_shader_resolve_tgfx2(source.get(), &context.device(), &view, prepared))
            throw std::runtime_error("failed to resolve scene graphics pipeline shader");
        auto key = state;
        key.vertex_shader = input == Input::Fullscreen ? context.fsq_vertex_shader() : view.vertex_shader;
        key.fragment_shader = view.fragment_shader;
        if (!key.vertex_shader || !key.fragment_shader)
            throw std::runtime_error(std::string("missing pipeline shader stage for ") + source->uuid);
        if (input != Input::Exact && input != Input::Fullscreen) {
            const auto base = input == Input::Position ? MaterialMeshVertexInput::Position :
                              input == Input::PositionNormal ? MaterialMeshVertexInput::PositionNormal :
                              MaterialMeshVertexInput::FullMaterial;
            const auto semantics = material_mesh_vertex_input_for_shader(view.resolved_shader.get(), base);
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
        // Export needs the same shader choice as prewarming even though it
        // discards PSOs. An explicit HDR target can select a 4x sample shader
        // without knowing the format of the external display.
        std::vector<ScenePipelineUsage> plans;
        return collect_render_usages_for_pipeline(scene, pipeline, tgfx::PixelFormat::Undefined, &plans);
    }

    std::vector<TcShader> collect_render_usages_for_pipeline(tc_scene_handle scene, const RenderPipeline& pipeline,
                                                             tgfx::PixelFormat output,
                                                             std::vector<ScenePipelineUsage>* plans,
                                                             ScenePipelineInputs inputs) {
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
        const auto targets = plans ? plan_raster_targets(pipeline, output, inputs.depth_compare) : RasterTargets{};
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
                ScenePipelineSelection selection{target->second, *plans, inputs};
                scene_provider->collect_scene_render_usages(scene, emit, &selection);
            } else {
                scene_provider->collect_scene_shader_usages(scene, emit);
            }
        }

        return shaders;
    }

} // namespace termin
