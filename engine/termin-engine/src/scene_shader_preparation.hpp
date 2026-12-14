#pragma once

#include <termin/engine/engine_core.hpp>
#include <tc_render_target_config.h>
#include <map>

namespace termin::engine_detail {

    // Same UUID/name resolution for planning and the live render target.
    tc_pipeline_handle create_target_pipeline(RenderingManager& manager, const tc_render_target_config& target);

    class SceneShaderPreparation {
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
        EngineCore::SceneResourceWork plan(RenderingManager& manager, tc_scene_handle scene);
    };

} // namespace termin::engine_detail
