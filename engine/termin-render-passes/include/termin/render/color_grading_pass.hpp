#pragma once

#include <memory>
#include <termin/render/color_grading_settings.hpp>
#include "tc_inspect_cpp.hpp"
#include "termin/render/frame_pass.hpp"
#include "termin/render_passes/export.h"
#include "tgfx2/handles.hpp"
extern "C" {
#include <tgfx/resources/tc_shader_registry.h>
}

namespace tgfx {
    class IRenderDevice;
    class RenderContext2;
}

namespace termin {

    struct CameraGradeBinding;
    class ColorGradingComponent;

    // Linear HDR in, linear color out. The display sink owns the transfer function.
    class TERMIN_RENDER_PASSES_API ColorGradingPass : public CxxFramePass, public ColorGradingSettings {
    public:
        std::string input_res = "color";
        std::string output_res = "color";
        std::string output_res_target;
        // Effective settings are resolved per draw. Authored parameters stay intact.
        ColorGradingSettings effective_settings() const;

        // Inline .cube data keeps a serialized graph independent of the host filesystem.
        const std::string& lut() const { return lut_; }
        void set_lut(std::string data);
        static int validate_lut(const std::string& data);

        ColorGradingPass(const std::string& input = "color",
                         const std::string& output = "color",
                         float exposure_ev = 0.0f,
                         int method = 0);
        ~ColorGradingPass() override;
        std::set<const char*> compute_reads() const override;
        std::set<const char*> compute_writes() const override;
        std::vector<std::pair<std::string, std::string>> get_inplace_aliases() const override;
        void execute(ExecuteContext& ctx) override;
        void destroy() override;

        static void register_type();
        INSPECT_FIELD(ColorGradingPass, input_res, "Input", "string")
        INSPECT_FIELD(ColorGradingPass, output_res, "Output", "string")
        INSPECT_FIELD(ColorGradingPass, output_res_target, "Output Target", "string")
        INSPECT_FIELD_ACCESSORS(ColorGradingPass, std::string, lut, "3D LUT (.cube)", "string",
                                [](ColorGradingPass* p) { return p->lut(); },
                                [](ColorGradingPass* p, std::string data) { p->set_lut(std::move(data)); })
        INSPECT_TYPE_METADATA(ColorGradingPass,
                              graph,
                              make_pass_graph_metadata({{"input_res", "fbo"}, {"output_res_target", "fbo"}},
                                                       {{"output_res", "fbo"}},
                                                       {{"output_res_target", "output_res"}}))

    protected:
        bool multiview_mode_ = false;

    private:
        friend class ColorGradingComponent;
        std::weak_ptr<const CameraGradeBinding> camera_grade_;
        bool prepare_lut(tgfx::RenderContext2& render);
        std::string lut_;
        bool lut_dirty_ = true;
        int lut_size_ = 0;
        int tiles_ = 0;
        tgfx::IRenderDevice* device_ = nullptr;
        std::weak_ptr<const void> lifetime_;
        tgfx::TextureHandle lut_texture_;
        tc_shader_handle shader_handle_ = tc_shader_handle_invalid();
    };

    class TERMIN_RENDER_PASSES_API MultiviewColorGradingPass final : public ColorGradingPass {
    public:
        static void register_type();
        INSPECT_TYPE_METADATA(MultiviewColorGradingPass,
                              graph,
                              make_pass_graph_metadata({{"input_res", "multiview_fbo"},
                                                        {"output_res_target", "external_xr_multiview_fbo"}},
                                                       {{"output_res", "external_xr_multiview_fbo"}},
                                                       {{"output_res_target", "output_res"}}))

        MultiviewColorGradingPass(const std::string& input = "color",
                                  const std::string& output = "XR_MULTIVIEW_TARGET",
                                  float exposure_ev = 0.0f,
                                  int method = 0);
    };

} // namespace termin
