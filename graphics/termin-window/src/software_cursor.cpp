#include "software_cursor.hpp"

#include <SDL2/SDL.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tcbase/tc_log.h>
#include <tgfx2/i_render_device.hpp>

namespace termin {
    namespace {
        // SDL2 visibility belongs to the video subsystem, not an SDL_Window.
        // Transfer the claim on pointer focus changes even if the new window
        // is polled first. Never enable a cursor hidden by the application.
        SDL_Window* hidden_for = nullptr;
        int previous_visibility = SDL_ENABLE;

        constexpr int size = 25;
        constexpr int resolution = size * 2;
        struct Point { float x, y; };

        Point hotspot(WindowCursor shape) {
            switch (shape) {
            case WindowCursor::Default: return {2, 2};
            case WindowCursor::Hand: return {9, 2};
            default: return {12, 12};
            }
        }

        float segment_distance(Point p, Point a, Point b) {
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / (dx * dx + dy * dy), 0.f, 1.f);
            const float x = p.x - a.x - t * dx, y = p.y - a.y - t * dy;
            return std::sqrt(x * x + y * y);
        }

        template<size_t N>
        float polygon_distance(Point p, const Point (&points)[N]) {
            bool inside = false;
            float distance = size;
            Point a = points[N - 1];
            for (Point b : points) {
                if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y))
                    inside = !inside;
                distance = std::min(distance, segment_distance(p, a, b));
                a = b;
            }
            return inside ? -distance : distance;
        }

        // Signed distance to the white fill in logical pixels. A dark outline
        // keeps the same silhouette readable on both light and dark scenes.
        float distance_to_shape(WindowCursor shape, Point p) {
            static constexpr Point arrow[] = {
                {2,2}, {18,14}, {11,14}, {15,21}, {11.7f,22.7f}, {8,15.4f}, {2,21}};
            static constexpr Point hand[] = {
                {7.5f,13}, {7.5f,3}, {8.5f,2}, {10,2}, {11,3}, {11,11},
                {11.5f,8}, {13.5f,8}, {14.5f,9}, {14.5f,12}, {15,9}, {17,9},
                {18,10}, {18,13}, {18.5f,11}, {20,11}, {21,12}, {21,17},
                {19,22}, {9,22}, {3,14}, {3,12.5f}, {4.5f,12}, {7.5f,15}};
            if (shape == WindowCursor::Default) return polygon_distance(p, arrow);
            if (shape == WindowCursor::Hand) return polygon_distance(p, hand);
            const float x = std::abs(p.x - 12), y = std::abs(p.y - 12);
            if (shape == WindowCursor::Text)
                return std::min(std::max(x, y - 9), std::max(x - 4, std::abs(y - 9))) - .8f;
            if (shape == WindowCursor::Crosshair)
                return std::max(std::min(x, y), std::max(x, y) - 9) - .8f;
            const auto resize = [](float along, float across) {
                const Point q{std::abs(along), std::abs(across)};
                return std::min(std::max(q.y, q.x - 10), segment_distance(q, {6,4}, {10,0})) - .85f;
            };
            switch (shape) {
            case WindowCursor::ResizeHorizontal: return resize(x, y);
            case WindowCursor::ResizeVertical: return resize(y, x);
            case WindowCursor::ResizeNWSE: return resize((p.x + p.y - 24) * .7071f, (p.x - p.y) * .7071f);
            case WindowCursor::ResizeNESW: return resize((p.x - p.y) * .7071f, (p.x + p.y - 24) * .7071f);
            default: return std::min(resize(x, y), resize(y, x));
            }
        }

        tgfx::TextureHandle create_sprite(tgfx::IRenderDevice& device, WindowCursor shape) {
            std::array<uint8_t, resolution * resolution * 4> pixels{};
            size_t i = 0;
            for (int y = 0; y < resolution; ++y) {
                for (int x = 0; x < resolution; ++x) {
                    const float d = distance_to_shape(shape, {x * .5f - .25f, y * .5f - .25f});
                    const auto fill = static_cast<uint8_t>(255 * std::clamp(.5f - d * 2, 0.f, 1.f));
                    pixels[i++] = fill;
                    pixels[i++] = fill;
                    pixels[i++] = fill;
                    pixels[i++] = static_cast<uint8_t>(255 * std::clamp(3.f - d * 2, 0.f, 1.f));
                }
            }
            tgfx::TextureDesc desc;
            desc.width = desc.height = resolution;
            desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
            auto texture = device.create_texture(desc);
            if (texture)
                device.upload_texture(texture, pixels);
            return texture;
        }
    }

    void SoftwareCursor::register_image(const std::string& name, int width, int height,
                                        std::span<const uint8_t> rgba, int hot_x, int hot_y) {
        if (name.empty() || width <= 0 || height <= 0 ||
            static_cast<uint64_t>(width) * height * 4 != rgba.size() ||
            hot_x < 0 || hot_x >= width || hot_y < 0 || hot_y >= height)
            throw std::invalid_argument("Expected a named RGBA8 cursor with a hotspot inside the image");
        if (images_.contains(name))
            throw std::invalid_argument("Cursor image already registered: " + name);
        images_.emplace(name, Image{width, height, hot_x, hot_y, {rgba.begin(), rgba.end()}});
    }

    void SoftwareCursor::select_image(const std::string& name) {
        if (name.empty()) {
            selected_ = nullptr;
            return;
        }
        auto it = images_.find(name);
        if (it == images_.end())
            throw std::invalid_argument("Unknown cursor image: " + name);
        selected_ = &it->second;
    }

    void SoftwareCursor::sync_visibility(SDL_Window* window) {
        SDL_Window* focus = SDL_GetMouseFocus();
        const bool active = enabled && window && window == focus && !SDL_GetRelativeMouseMode();
        if (hidden_for && (hidden_for != focus || (hidden_for == window && !active))) {
            if (SDL_ShowCursor(previous_visibility) < 0)
                tc_log_error("[SoftwareCursor] Cannot restore SDL cursor: %s", SDL_GetError());
            hidden_for = nullptr;
        }
        if (active && !hidden_for) {
            previous_visibility = SDL_ShowCursor(SDL_QUERY);
            if (previous_visibility < 0 || SDL_ShowCursor(SDL_DISABLE) < 0) {
                tc_log_error("[SoftwareCursor] Cannot hide SDL cursor: %s", SDL_GetError());
                enabled = false;
                return;
            }
            hidden_for = window;
        }
    }

    tgfx::OutputOverlay SoftwareCursor::overlay(SDL_Window* window, tgfx::IRenderDevice& device,
                                                int width, int height) {
        if (!enabled) return {};
        sync_visibility(window);
        if (hidden_for != window) return {};
        int x, y, w, h;
        SDL_GetMouseState(&x, &y);
        SDL_GetWindowSize(window, &w, &h);
        if (x < 0 || y < 0 || x >= w || y >= h) return {};
        auto* image = shape == WindowCursor::Default ? selected_ : nullptr;
        auto& texture = image ? image->texture : textures_[static_cast<size_t>(shape)];
        if (!texture) {
            if (image) {
                tgfx::TextureDesc desc;
                desc.width = image->width;
                desc.height = image->height;
                desc.format = tgfx::PixelFormat::RGBA8_sRGB;
                desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
                texture = device.create_texture(desc);
                if (texture) {
                    device.upload_texture(texture, image->rgba);
                    image->rgba = {};
                }
            } else {
                texture = create_sprite(device, shape);
            }
            if (!texture) {
                tc_log_error("[SoftwareCursor] Cannot create texture, restoring system cursor");
                enabled = false;
                sync_visibility(window);
                return {};
            }
        }
        const auto anchor = image ? Point{float(image->hot_x), float(image->hot_y)} : hotspot(shape);
        const float sx = static_cast<float>(width) / w;
        const float sy = static_cast<float>(height) / h;
        return {texture, static_cast<int>(std::lround((x - anchor.x) * sx)),
                static_cast<int>(std::lround((y - anchor.y) * sy)),
                std::max(1, static_cast<int>(std::lround((image ? image->width : size) * sx))),
                std::max(1, static_cast<int>(std::lround((image ? image->height : size) * sy)))};
    }

    void SoftwareCursor::close(SDL_Window* window, tgfx::IRenderDevice& device) {
        enabled = false;
        sync_visibility(window);
        for (auto& [name, image] : images_) {
            if (image.texture) device.destroy(image.texture);
        }
        selected_ = nullptr;
        images_.clear();
        for (auto& texture : textures_) {
            if (texture) device.destroy(texture);
            texture = {};
        }
    }
} // namespace termin
