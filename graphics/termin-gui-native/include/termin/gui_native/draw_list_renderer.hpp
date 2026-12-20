#pragma once

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <termin/gui_native/tc_ui_document.h>

#include <tgfx2/canvas2d_renderer.hpp>

namespace termin::gui_native {

    class ColorPicker;
    struct ColorPickerSurface;
    struct UiDocumentPaint;

    struct UiDrawListBatch {
        std::size_t first_command = 0;
        std::size_t command_count = 0;
        tc_ui_presentation_metrics presentation_metrics{};
        UiDocumentPaint* placements = nullptr;
    };

    class UiDrawListRenderer {
    private:
        struct ColorPickerSurfaceTexture {
            tgfx::TextureHandle texture;
            uint32_t width = 0;
            uint32_t height = 0;
            uint64_t revision = 0;
        };
        struct ColorPickerTextures {
            ColorPickerSurfaceTexture saturation_value;
            ColorPickerSurfaceTexture hue;
            ColorPickerSurfaceTexture alpha;
        };
        struct IconTexture {
            std::string icon_id;
            uint32_t width = 0;
            uint32_t height = 0;
            tgfx::TextureHandle texture;
        };
        std::unordered_map<std::string, std::shared_ptr<tgfx::FontAtlas>> fonts_;
        std::array<tgfx::FontAtlas*, TC_UI_FONT_ROLE_COUNT> role_fonts_{};
        int font_preload_size_ = 0;
        tgfx::Canvas2DRenderer canvas_;
        std::unordered_map<ColorPicker*, ColorPickerTextures> color_picker_textures_;
        tgfx::IRenderDevice* color_picker_device_ = nullptr;
        std::vector<IconTexture> icon_textures_;
        tgfx::IRenderDevice* icon_device_ = nullptr;
        bool missing_font_logged_ = false;

    public:
        bool set_default_font_path(const std::string& path, int default_size_px = 14);
        bool set_font_paths(const std::string& default_path,
                            const std::array<std::string, TC_UI_FONT_ROLE_COUNT>& role_paths,
                            int default_size_px = 14);
        tgfx::FontAtlas* default_font() const;
        void bind_text_measurer(tc_ui_document_handle document);
        // Upload generated picker surfaces to the active tgfx2 device and assign
        // their handles to the widget. Call before the document is painted.
        void sync_color_picker_surfaces(tgfx::RenderContext2& context, ColorPicker& picker);
        // Release GPU data before the corresponding widget is destroyed.
        void release_color_picker_surfaces(ColorPicker& picker);
        // A rejected batch does not prevent subsequent batches from drawing.
        // Return the number that reached successful Canvas2D execution.
        std::size_t render(tgfx::RenderContext2& context,
                           const tc_ui_draw_list* draw_list,
                           int width,
                           int height,
                           std::span<const UiDrawListBatch> batches);
        void release_gpu();

    private:
        static bool measure_text(void* user_data,
                                 const char* text_utf8,
                                 size_t text_byte_length,
                                 float font_size,
                                 tc_ui_font_role font_role,
                                 tc_ui_text_metrics* out_metrics);

        static void destroy_picker_surface_texture(tgfx::IRenderDevice* device, ColorPickerSurfaceTexture& surface);
        static void destroy_picker_textures(tgfx::IRenderDevice* device, ColorPickerTextures& textures);
        static bool sync_picker_surface(tgfx::IRenderDevice& device,
                                        const ColorPickerSurface& source,
                                        ColorPickerSurfaceTexture& target);
        tgfx::TextureHandle sync_icon_texture(tgfx::IRenderDevice& device,
                                              std::string_view icon_id,
                                              uint32_t width,
                                              uint32_t height);
        void destroy_icon_textures();
    };

} // namespace termin::gui_native
