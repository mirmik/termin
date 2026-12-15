#pragma once

#include <termin/engine/engine_core.hpp>
#include <tc_render_target_config.h>
#include <map>
#include <optional>
#include <termin/render/render_pipeline.hpp>
#include <termin/render/scene_shader_usage_provider.hpp>
#include <tgfx2/tc_shader_cache.hpp>

namespace termin::engine_detail {

    // Same UUID/name resolution for planning and the live render target.
    tc_pipeline_handle create_target_pipeline(RenderingManager& manager, const tc_render_target_config& target);

    using PreparedPrograms = std::map<tgfx::TcShaderKey, std::shared_ptr<const tgfx::PreparedShader>>;

    class ScenePipelinePreparation {
        tgfx::IRenderDevice* device_ = nullptr;
        std::weak_ptr<const void> lifetime_;
        uint64_t artifact_revision_ = 0;
        std::vector<ScenePipelineUsage> usages_;
        PreparedPrograms programs_;
        std::optional<tgfx::PipelineBatch> batch_;

    public:
        std::vector<ScenePipelineUsage>* select(tgfx::IRenderDevice& device, tgfx::PipelineCache& cache);
        void accept(PreparedPrograms programs) { programs_ = std::move(programs); }
        bool advance(tgfx::RenderContext2* context, tgfx::PipelineCache* cache);
        bool pending() const { return batch_ && batch_->pending(); }
    };

    class SceneShaderPreparation {
        struct Target {
            std::string uuid, name;
            tgfx::PixelFormat output;
            tc_pipeline_template_handle source = tc_pipeline_template_handle_invalid();
            uint32_t version = 0;
            uint64_t layer_mask = UINT64_MAX;
            bool operator==(const Target& other) const {
                return uuid == other.uuid && name == other.name && output == other.output && layer_mask == other.layer_mask &&
                       tc_pipeline_template_handle_eq(source, other.source) && version == other.version;
            }
        };
        static std::vector<Target> targets(tc_scene_handle scene);

        struct Program {
            std::string source_hash;
            uint32_t version;
            bool operator==(const Program&) const = default;
        };
        // The immediate transition following preload must not queue a second
        // worker job for the same immutable programs.
        std::map<std::string, Program> ready_;
        uint64_t revision_ = 0;
        tgfx::ShaderArtifactTarget target_ = tgfx::ShaderArtifactTarget::None;

    public:
        // Request-local state. Pass instances and the scene stay on the owner
        // thread, including when a request is cancelled between ticks.
        struct Selection {
            Selection() = default;
            Selection(const Selection&) = delete;
            Selection& operator=(const Selection&) = delete;
            tgfx::IRenderDevice* device = nullptr;
            std::weak_ptr<const void> lifetime;
            std::vector<Target> targets;
            std::vector<float> shadow_slopes;
            size_t next = 0;
            RenderPipeline pipeline;
            std::map<std::string, Program> selected;
            std::vector<TcShaderRead> versions;
            ~Selection() {
                if (pipeline.is_valid()) pipeline.destroy();
            }
        };

        bool plan(RenderingManager& manager, tc_scene_handle scene, ScenePipelinePreparation& pipelines,
                  Selection& selection, EngineCore::SceneResourceWork& work);
    };

} // namespace termin::engine_detail
