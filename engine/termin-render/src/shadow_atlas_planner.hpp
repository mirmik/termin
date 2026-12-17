#pragma once

#include <termin/render/view_lighting.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace termin {

    // One bit per 128x128 square. Fill rows first so the texture can omit
    // unused rows. The allocation includes a guard on every side.
    class ShadowAtlasPlanner {
        static constexpr int unit = 128;
        static constexpr int border = 4;
        static constexpr int side = shadow_atlas_max_size / unit;
        static_assert(side <= 32);
        using Grid = std::array<uint32_t, side>;
        Grid grid_{};
        ShadowAtlasConfig config_;
        const RenderViewState& view_;
        const ShadowAtlas& previous_;
        ShadowAtlas& result_;
        int size_;

        double projected_pixels(const RenderCamera& camera, const Light& light) const {
            const double range = light.range.value_or(0);
            const double radius = range > 0 ? range : light.shadows.max_distance;
            const auto& p = camera.projection;
            const double scale = std::max(std::abs(p(0, 0)) * config_.width, std::abs(p(2, 1)) * config_.height);
            if (p(3, 3) != 0)
                return scale * radius;
            const auto& v = camera.view;
            const auto& l = light.position;
            const double depth = v(0, 1) * l.x + v(1, 1) * l.y + v(2, 1) * l.z + v(3, 1);
            if (depth <= radius)
                return size_;
            return scale * radius / std::sqrt(depth * depth - radius * radius);
        }

        int desired(const Light& light, uint64_t id) const {
            const int cap = int(std::bit_floor(unsigned(std::clamp(light.shadows.map_resolution, unit, size_))));
            double pixels = view_.primary ? projected_pixels(*view_.primary, light) : 0;
            if (view_.stereo)
                pixels = std::max({pixels,
                                   projected_pixels(view_.stereo->left, light),
                                   projected_pixels(view_.stereo->right, light)});
            if (!(pixels > 0))
                return cap;
            const auto* old = previous_.find(id);
            if (old && old->size <= cap && pixels >= old->size * 0.4 && pixels <= old->size * 1.2)
                return old->size;
            int edge = unit;
            while (edge < cap && edge < pixels)
                edge *= 2;
            return edge;
        }

        bool take(int x, int y, int edge) {
            const int n = edge / unit;
            const uint32_t mask = (UINT32_MAX >> (32 - n)) << x;
            for (int j = y; j < y + n; ++j)
                if (grid_[j] & mask)
                    return false;
            for (int j = y; j < y + n; ++j)
                grid_[j] |= mask;
            return true;
        }

        bool place_face(uint64_t id, int face, int edge, int resolution) {
            auto claim = [&](int x, int y) {
                if (!take(x / unit, y / unit, edge))
                    return false;
                result_.tiles.push_back({id, face, x + border, y + border, edge, resolution});
                return true;
            };
            const auto* old = previous_.find(id, face);
            if (old && old->size == edge && old->x - border + edge <= size_ && old->y - border + edge <= size_ &&
                claim(old->x - border, old->y - border))
                return true;
            for (int y = 0; y + edge <= size_; y += edge)
                for (int x = 0; x + edge <= size_; x += edge)
                    if (claim(x, y))
                        return true;
            return false;
        }

    public:
        ShadowAtlasPlanner(ShadowAtlasConfig config,
                           const RenderViewState& view,
                           const ShadowAtlas& previous,
                           ShadowAtlas& result)
            : config_(config),
              view_(view),
              previous_(previous),
              result_(result),
              size_(int(std::bit_floor(unsigned(std::clamp(config.max_size, 0, shadow_atlas_max_size))))) {}

        bool enabled() const {
            return size_ >= unit;
        }

        bool place(const Light& light, uint64_t id, int faces) {
            if (light.shadows.map_resolution <= 0)
                return false;
            const size_t start = result_.tiles.size();
            const auto initial = grid_;
            for (int edge = desired(light, id); edge >= unit; edge /= 2) {
                const int resolution = std::min(light.shadows.map_resolution, edge - 2 * border);
                int face = 0;
                while (face < faces && place_face(id, face, edge, resolution))
                    ++face;
                if (face == faces) {
                    result_.occupied += faces * edge * edge;
                    for (const auto& t : std::span(result_.tiles).subspan(start)) {
                        result_.width = std::max(result_.width, t.x - border + edge);
                        result_.height = std::max(result_.height, t.y - border + edge);
                    }
                    return true;
                }
                // Retry the whole cube at the next smaller resolution.
                result_.tiles.resize(start);
                grid_ = initial;
            }
            return false;
        }
    };
} // namespace termin
