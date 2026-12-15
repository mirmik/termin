// skybox_pass.hpp - tgfx2-native skybox rendering.
//
// Stage 5.I: driven entirely by the tgfx2 material UBO path. The canonical
// @program .shader source is loaded from built-in shader resources and parsed
// during scene shader preparation or on first use. The parser auto-generates the std140
// MaterialParams layout from @property entries, and values (camera matrices +
// colors + variant selector) are packed each frame and bound through reflected
// material resources. No hand-coded layout, no gradient/solid shader split.
// The pass uses RenderContext2's fullscreen geometry; a projected cube is not
// a safe fullscreen primitive because its edges cross the camera plane.
#pragma once

#include "tc_inspect_cpp.hpp"
#include "termin/materials/shader_parser.hpp"
#include "termin/render/frame_pass.hpp"
<<<<<<< HEAD
#include "termin/render/raster_plan.hpp"
=======
#include "termin/render/scene_shader_usage_provider.hpp"
>>>>>>> 33e1eae5c116a57b6b21d53036532eff45aec28f
#include "termin/render_passes/export.h"
#include "tgfx2/handles.hpp"
extern "C" {
#include <core/tc_scene_skybox.h>
#include <tgfx/resources/tc_shader_registry.h>
}

#include <string>

namespace tgfx {
    class IRenderDevice;
}

namespace termin {

    // TC_SKYBOX_NONE disables the authored skybox style, but the default
    // pipeline still needs an opaque background before scene geometry is
    // drawn. In that case the scene background color is the effective solid
    // skybox color.
    TERMIN_RENDER_PASSES_API tc_scene_skybox resolve_skybox_for_render(tc_scene_skybox authored,
                                                                       tc_srgb_color background);

<<<<<<< HEAD
    class TERMIN_RENDER_PASSES_API SkyBoxPass : public CxxFramePass, public RasterScopeProvider {
=======
    class TERMIN_RENDER_PASSES_API SkyBoxPass : public CxxFramePass, public SceneShaderUsageProvider {
>>>>>>> 33e1eae5c116a57b6b21d53036532eff45aec28f
    public:
        static constexpr auto depth_compare = tgfx::CompareOp::LessEqual;
        RasterScopePlan raster_scope_plan() const override { return {output_res, 1, {}, depth_compare, true}; }
        std::string input_res = "empty";
        std::string output_res = "color";

    private:
        // tgfx2 resources, all created lazily on first execute when the device
        // becomes reachable through ExecuteContext::ctx2. Destroyed in destroy().
        // Shader handle lives on the tc_shader registry (hash-based dedup across
        // pass re-creations) so Play/Stop doesn't re-run shaderc.
        tgfx::IRenderDevice* device2_ = nullptr;
        tc_shader_handle skybox_shader_handle_ = tc_shader_handle_invalid();
        tgfx::BufferHandle params_ubo_{};
        // The layout is copied from the exact publication used for drawing.
        uint64_t catalog_revision_ = 0;
        uint32_t layout_version_ = 0;
        MaterialUboLayout skybox_layout_;

    public:
        static void register_type();
        INSPECT_FIELD(SkyBoxPass, input_res, "Input", "string")
        INSPECT_FIELD(SkyBoxPass, output_res, "Output", "string")
        INSPECT_TYPE_METADATA(SkyBoxPass,
                              graph,
                              make_pass_graph_metadata({{"input_res", "fbo"}},
                                                       {{"output_res", "fbo"}},
                                                       {{"input_res", "output_res"}}))

        SkyBoxPass(const std::string& input = "empty",
                   const std::string& output = "color",
                   const std::string& pass_name = "Skybox");

        std::set<const char*> compute_reads() const override;
        std::set<const char*> compute_writes() const override;

        std::vector<std::pair<std::string, std::string>> get_inplace_aliases() const override {
            return {{input_res, output_res}};
        }

        std::vector<ResourceSpec> get_resource_specs() const override;

        void execute(ExecuteContext& ctx) override;
        void collect_scene_shader_usages(tc_scene_handle scene,
                                         const std::function<void(TcShader)>& emit) const override;
        bool get_raster_contract(ExecuteContext& ctx, tc_raster_pass_contract& out_contract) const override;
        bool record_raster(ExecuteContext& ctx) override;
        void destroy() override;

    private:
        TcShaderRead ensure_resources(ExecuteContext& ctx);
        bool execute_impl(ExecuteContext& ctx, bool raster_scope_already_open);
    };

} // namespace termin
