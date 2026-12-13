#include "lightmap.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace termin::bake {
    namespace {

        struct Texel {
            uint32_t face = UINT32_MAX;
            float u = 0, v = 0;
            float distance2 = std::numeric_limits<float>::infinity();
        };

        // Work in pixel coordinates with centres at integer values. Retain the
        // nearest point of the chart out to the full 2x2 bilinear footprint.
        // On a shared diagonal an interior sample always wins over a border.
        void rasterize(std::vector<Texel>& coverage, int width, int height, const float* uv, uint32_t face) {
            std::array<Vec3, 3> corner;
            std::array<Vec3, 3> bary{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
            for (int i = 0; i < 3; ++i) {
                const double u = uv[2 * i], v = uv[2 * i + 1];
                if (!(u >= 0 && u <= 1 && v >= 0 && v <= 1))
                    throw std::invalid_argument("lightmap UVs must be finite and normalized");
                corner[i] = {u * width - 0.5, v * height - 0.5, 0};
            }
            const auto& [a, b, c] = corner;
            const Vec3 ab = b - a, ac = c - a;
            const double area = ab.cross(ac).z;
            if (area == 0)
                return;
            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
            const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
            const int y1 = std::min(height - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    Texel& hit = coverage[y * width + x];
                    if (hit.distance2 == 0)
                        continue;
                    const Vec3 p{double(x), double(y), 0};
                    const double u = (p - a).cross(ac).z / area, v = ab.cross(p - a).z / area;
                    if (u >= 0 && v >= 0 && u + v <= 1) {
                        hit = {face, static_cast<float>(u), static_cast<float>(v), 0};
                        continue;
                    }
                    for (int k = 0; k < 3; ++k) {
                        const int l = (k + 1) % 3;
                        const Vec3 edge = corner[l] - corner[k];
                        const double t = std::clamp((p - corner[k]).dot(edge) / edge.dot(edge), 0.0, 1.0);
                        const Vec3 delta = p - (corner[k] + edge * t);
                        const double d2 = delta.dot(delta);
                        if (d2 >= hit.distance2 || d2 > 2.0)
                            continue;
                        const Vec3 coord = bary[k] * (1 - t) + bary[l] * t;
                        hit = {face, static_cast<float>(coord.x), static_cast<float>(coord.y), static_cast<float>(d2)};
                    }
                }
            }
        }

        // Copy the nearest interior sample into the border. Adjacent packed
        // rectangles always have two gutters between their interiors. Very
        // narrow features with no interior centre keep their projected sample.
        size_t padding_source(const std::vector<Texel>& cover, size_t i, int width, int height) {
            const int x = static_cast<int>(i % width), y = static_cast<int>(i / width);
            size_t best = i;
            int distance = 3;
            for (int v = std::max(0, y - 1); v <= std::min(y + 1, height - 1); ++v) {
                for (int u = std::max(0, x - 1); u <= std::min(x + 1, width - 1); ++u) {
                    const size_t j = v * width + u;
                    const int d2 = (v - y) * (v - y) + (u - x) * (u - x);
                    if (cover[j].distance2 == 0 && d2 < distance) {
                        best = j;
                        distance = d2;
                    }
                }
            }
            return best;
        }

        void append(std::vector<float>& buffer, Vec3 point) {
            for (int i = 0; i < 3; ++i)
                buffer.push_back(static_cast<float>(point[i]));
        }

    } // namespace

    size_t trace_lightmap(const StaticVisibility& visibility,
                          const float* vertices,
                          const float* uv,
                          size_t width,
                          size_t height,
                          const StaticVisibility::TransportSettings& settings,
                          float* pixels) {
        if (!width || !height || width > lightmap_limit || height > lightmap_limit ||
            visibility.triangle_count() >= UINT32_MAX)
            throw std::invalid_argument("invalid lightmap dimensions or triangle count");
        std::vector<Texel> cover(width * height);
        for (size_t i = 0; i < visibility.triangle_count(); ++i)
            rasterize(cover, static_cast<int>(width), static_cast<int>(height), uv + 6 * i, static_cast<uint32_t>(i));

        constexpr size_t block = 262144;
        const size_t patch_size = settings.resolution * settings.resolution * StaticVisibility::surface_channels;
        std::vector<float> positions, normals, faces, radiance;
        std::vector<size_t> targets;
        size_t count = 0;
        const auto flush = [&]() {
            if (targets.empty())
                return;
            radiance.resize(4 * targets.size());
            visibility.surface_light(positions.data(), normals.data(), faces.data(), radiance, settings);
            for (size_t j = 0; j < targets.size(); ++j)
                std::copy_n(radiance.data() + 4 * j, 4, pixels + 4 * targets[j]);
            count += targets.size();
            targets.clear();
            positions.clear();
            normals.clear();
            faces.clear();
        };

        for (size_t i = 0; i < cover.size(); ++i) {
            const Texel& at = cover[i];
            if (at.face == UINT32_MAX || (at.distance2 > 0 && padding_source(cover, i, width, height) != i))
                continue;
            const float* p = vertices + 9 * at.face;
            const Vec3 a{p[0], p[1], p[2]}, b{p[3], p[4], p[5]}, c{p[6], p[7], p[8]};
            Vec3 face;
            if (!(b - a).cross(c - a).try_normalized(face, 0))
                throw std::invalid_argument("nonzero lightmap UV area for a collapsed triangle");
            // Nudge exact edge hits into their own face before applying the
            // geometric ray offset. This avoids starting inside a neighbour.
            constexpr double inset = 1e-5;
            const double u = at.u * (1 - 3 * inset) + inset, v = at.v * (1 - 3 * inset) + inset;
            const float* patch = settings.surfaces + patch_size * at.face;
            const Vec3 normal =
                StaticVisibility::surface_normal(patch, settings.resolution, u, v).normalized_or(face, 0);
            if (face.dot(normal) < 0)
                face = -face;
            append(positions, a + (b - a) * u + (c - a) * v);
            append(normals, normal);
            append(faces, face);
            targets.push_back(i);
            if (targets.size() == block)
                flush();
        }
        flush();
        if (!count)
            throw std::invalid_argument("no lightmap texels covered");
        for (size_t i = 0; i < cover.size(); ++i) {
            if (cover[i].face == UINT32_MAX || cover[i].distance2 == 0)
                continue;
            const auto src = padding_source(cover, i, width, height);
            if (src != i)
                std::copy_n(pixels + 4 * src, 4, pixels + 4 * i);
        }
        return count;
    }

} // namespace termin::bake
