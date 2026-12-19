#include <termin/render/cloud_shadow_pass.hpp>
#include <termin/lighting/shadow.hpp>
#include <termin/lighting/environment_lighting.hpp>
#include <termin/render/bloom_pass.hpp>
#include <termin/render/annotation_pass.hpp>
#include <termin/render/color_pass.hpp>
#include <termin/render/debug_geometry_pass.hpp>
#include <termin/render/debug_triangle_pass.hpp>
#include <termin/render/grayscale_pass.hpp>
#include <termin/render/ground_grid_pass.hpp>
#include <termin/render/homogeneous_fog_pass.hpp>
#include <termin/render/atmosphere_pass.hpp>
#include <termin/render/sunlit_atmosphere_pass.hpp>
#include <termin/render/id_pass.hpp>
#include <termin/render/present_pass.hpp>
#include <termin/render/resolve_pass.hpp>
#include <termin/render/shadow_pass.hpp>
#include <termin/render/skybox_pass.hpp>
#include <termin/render/standard_deferred_lighting_pass.hpp>
#include <termin/render/standard_gbuffer_pass.hpp>
#include <termin/render/tonemap_pass.hpp>
#include <termin/render/color_grading_pass.hpp>
#include <termin/render/ui_widget_pass.hpp>
#include <termin/render/world2d_pass.hpp>
#include <termin/render_passes/bootstrap.hpp>

namespace termin {

    void register_builtin_render_passes() {
        (void)register_shadow_map_array_resource_type();
        (void)register_environment_lighting_resource_type();
        (void)register_cloud_shadow_resource_type();
        (void)register_homogeneous_fog_resource_type();
        (void)register_sunlit_atmosphere_resource_type();
        BloomPass::register_type();
        ColorPass::register_type();
        AnnotationPass::register_type();
        MultiviewColorPass::register_type();
        DebugTrianglePass::register_type();
        DebugGeometryPass::register_type();
        EnvironmentLightingPass::register_type();
        GrayscalePass::register_type();
        GroundGridPass::register_type();
        HomogeneousFogPass::register_type();
        AtmospherePass::register_type();
        SunlitAtmospherePass::register_type();
        CloudShadowPass::register_type();
        IdPass::register_type();
        PresentToScreenPass::register_type();
        BlitPass::register_type();
        ResolvePass::register_type();
        MultiviewResolvePass::register_type();
        ShadowPass::register_type();
        SkyBoxPass::register_type();
        StandardDeferredLightingPass::register_type();
        StandardGBufferPass::register_type();
        TonemapPass::register_type();
        MultiviewTonemapPass::register_type();
        ColorGradingPass::register_type();
        MultiviewColorGradingPass::register_type();
        World2DPass::register_type();
        UIWidgetPass::register_type();
    }

} // namespace termin
