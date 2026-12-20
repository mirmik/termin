#pragma once

#include <optional>
#include <string_view>
#include <termin/render/render_export.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <unordered_map>

struct tc_pass;

namespace termin {
    class RenderPipeline;

    // Static part of a raster contract. No textures, viewports or ExecuteContext
    // are fabricated for a scene that has not been activated yet.
    struct RasterScopePlan {
        std::string_view resource;
        uint32_t views = 1;
        std::string_view resolve_to{};
        std::optional<tgfx::CompareOp> depth_override{};
        bool clear_depth = false;
        // Standalone passes open their own render scope and never participate
        // in a later color resolve. Shadow maps have no frame-graph color FBO.
        enum class Scope { Shared, Standalone, DepthOnly };
        Scope scope = Scope::Shared;
    };

    class RENDER_CORE_API RasterScopeProvider {
    public:
        virtual ~RasterScopeProvider() = default;
        virtual RasterScopePlan raster_scope_plan() const = 0;
    };

    // Extent and resource identity are checked separately: planning compares
    // extent expressions, live resolution compares actual texture dimensions.
    RENDER_CORE_API bool
    compatible_color_resolve(const tgfx::TextureDesc& source, const tgfx::TextureDesc& target, uint32_t views);

    using RasterTargets = std::unordered_map<const tc_pass*, tgfx::PipelineCacheKeyState>;

    // Standard schedule, with no debugging barriers or capture boundaries.
    RENDER_CORE_API RasterTargets plan_raster_targets(const RenderPipeline& pipeline, tgfx::PixelFormat output,
                                                     tgfx::CompareOp initial_depth = tgfx::CompareOp::Less);
} // namespace termin
