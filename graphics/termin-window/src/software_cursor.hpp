#pragma once

#include <array>
#include <unordered_map>
#include <vector>
#include <termin/platform/backend_window.hpp>
#include <tgfx2/output_transform.hpp>

struct SDL_Window;

namespace termin {

    // One cache per presentation window, alive until GPU work has drained.
    class SoftwareCursor {
    public:
        WindowCursor shape = WindowCursor::Default;
        bool enabled = false;

        void register_image(const std::string& name, int width, int height,
                            std::span<const uint8_t> rgba, int hot_x, int hot_y);
        void select_image(const std::string& name);
        void sync_visibility(SDL_Window* window);
        tgfx::OutputOverlay overlay(SDL_Window* window, tgfx::IRenderDevice& device, int width, int height);
        void close(SDL_Window* window, tgfx::IRenderDevice& device);

    private:
        struct Image {
            int width, height, hot_x, hot_y;
            std::vector<uint8_t> rgba;
            tgfx::TextureHandle texture{};
        };
        std::unordered_map<std::string, Image> images_;
        Image* selected_ = nullptr;
        std::array<tgfx::TextureHandle, 9> textures_{};
    };

} // namespace termin
