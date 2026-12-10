#pragma once

#include <memory>

#include <termin/gui_native/native_widget.hpp>
#include <termin/gui_native/render_prepared_widget.hpp>
#include <tgfx/tgfx_material_handle.hpp>

namespace tgfx {
    struct PreparedCanvasMaterial2D;
}

namespace termin::gui_native {
    class MaterialWidget final : public NativeWidget, public RenderPreparedWidget {
    public:
        MaterialWidget();

        void set_material(TcMaterial material);
        tc_ui_rect uv_rect() const { return uv_rect_; }
        bool set_uv_rect(tc_ui_rect uv);

        void prepare_render(tgfx::RenderContext2& context, tgfx::FontAtlas* default_font, float density_scale) override;
        void release_render_resources() override;
        void paint(tc_ui_document_handle document, tc_ui_paint_context* context) override;

    private:
        TcMaterial material_;
        tc_ui_rect uv_rect_{0.0f, 0.0f, 1.0f, 1.0f};
        std::shared_ptr<const tgfx::PreparedCanvasMaterial2D> prepared_;
    };
} // namespace termin::gui_native
