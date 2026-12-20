#pragma once

#include <memory>
#include <string>
#include <termin/entity/component.hpp>
#include <termin/render/color_grading_settings.hpp>
#include <termin/render/render_lifecycle.hpp>
#include <termin/render_passes/export.h>

namespace termin {

    struct CameraGradeBinding;

    class TERMIN_RENDER_PASSES_API ColorGradingComponent final
        : public CxxComponent, public RenderLifecycle, public ColorGradingSettings {
    public:
        ColorGradingComponent();
        static void register_type();

        std::string target_name;
        std::string pass_name = "ColorGrading";

        void prepare_render(const RenderPrepareContext& context) override;
        void on_render_detach(const RenderAttachmentContext&) override;
        void request_render() const;

    private:
        std::shared_ptr<const CameraGradeBinding> binding_;
        const char* warning_ = nullptr;
        void unbind(const char* reason);
    };

} // namespace termin
