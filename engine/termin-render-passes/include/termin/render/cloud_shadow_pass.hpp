#pragma once

#include <memory>
#include <termin/render/atmosphere_gpu.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/scene_shader_usage_provider.hpp>
#include <termin/render_passes/export.h>
#include <tgfx/frame_graph_resource.hpp>
#include <tgfx2/handles.hpp>

namespace termin {
    namespace atmosphere_detail {
        class NoiseTile;
    }

    struct CloudProjection {
        float origin_x, origin_y, size_m, resolution;
        float slope_x, slope_y, start_z, end_z;
        int sun, steps;
        uint32_t direct_count;
        float padding;
        float density[TC_ATMOSPHERE_MAX_VOLUMES];
        float bounds[4]; // Union projected onto the atlas plane, in metres.
        atmosphere_detail::Region local[TC_ATMOSPHERE_MAX_VOLUMES];
    };
    static_assert(sizeof(CloudProjection) == 208);

    // All handles belong to the producer, valid for this graph execution.
    class TERMIN_RENDER_PASSES_API CloudShadowResource final : public FrameGraphResource {
    public:
        CloudProjection projection{};
        tgfx::TextureHandle texture{};
        tgfx::SamplerHandle sampler{};
        const atmosphere_detail::NoiseTile* tile = nullptr;

        const char* resource_type() const override {
            return "cloud_shadow";
        }
        void bind(tgfx::RenderContext2& render) const;
        static const CloudShadowResource* require(const ExecuteContext& ctx, const std::string& name);
    };

    TERMIN_RENDER_PASSES_API bool register_cloud_shadow_resource_type();

    class TERMIN_RENDER_PASSES_API CloudShadowPass final : public CxxFramePass, public SceneShaderUsageProvider {
    public:
        std::string output_res = "cloud_shadow";
        bool shadows_enabled = true;
        float center_x = 0, center_y = 0;
        float size_m = 128.0f;
        int resolution = 128;
        int light_steps = 32;

        INSPECT_FIELD(CloudShadowPass, output_res, "Cloud Shadow", "string")
        INSPECT_FIELD(CloudShadowPass, shadows_enabled, "Cloud Shadows Enabled", "bool")
        INSPECT_FIELD(CloudShadowPass, center_x, "X Center (m)", "float")
        INSPECT_FIELD(CloudShadowPass, center_y, "Y Center (m)", "float")
        INSPECT_FIELD(CloudShadowPass, size_m, "Side Length (m)", "float")
        INSPECT_FIELD(CloudShadowPass, resolution, "Resolution per Slice", "int")
        INSPECT_FIELD(CloudShadowPass, light_steps, "Steps to Light", "int")
        INSPECT_TYPE_METADATA(CloudShadowPass, graph, make_pass_graph_metadata({}, {{"output_res", "cloud_shadow"}}))

        CloudShadowPass();
        ~CloudShadowPass() override;
        static void register_type();
        std::set<const char*> compute_reads() const override {
            return {};
        }
        std::set<const char*> compute_writes() const override {
            return {output_res.c_str()};
        }
        std::vector<ResourceSpec> get_resource_specs() const override;
        void collect_scene_shader_usages(tc_scene_handle scene,
                                         const std::function<void(TcShader)>& emit) const override;
        void execute(ExecuteContext& ctx) override;
        void destroy() override;

    private:
        struct Cache;
        std::unique_ptr<Cache> cache_;
    };
} // namespace termin
