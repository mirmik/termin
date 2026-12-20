#include "lightmap_internal.hpp"
#include "parallel_probes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace termin::bake {
    namespace {

        // Rotated grid. One position in each row and column of a 4x4 grid.
        constexpr std::array<Vec3, LightmapStats::positions> offsets{
            {{-0.375, -0.125, 0}, {0.125, -0.375, 0}, {0.375, 0.125, 0}, {-0.125, 0.375, 0}}};
        using Footprint = std::array<Sample, offsets.size()>;

        // Work in pixel coordinates with centres at integer values. Retain the
        // nearest point of the chart out to the full 2x2 bilinear footprint.
        // On a shared diagonal an interior sample always wins over a border.
        void rasterize(std::vector<Texel>& coverage,
                       std::span<Footprint> footprints,
                       int width,
                       int height,
                       int first_row,
                       int end_row,
                       const float* uv,
                       uint32_t face) {
            std::array<Vec3, 3> corner;
            std::array<Vec3, 3> bary{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
            for (int i = 0; i < 3; ++i) {
                const double u = uv[2 * i], v = uv[2 * i + 1];
                corner[i] = {u * width - 0.5, v * height - 0.5, 0};
            }
            const auto& [a, b, c] = corner;
            const Vec3 ab = b - a, ac = c - a;
            const double area = ab.cross(ac).z;
            if (area == 0)
                return;
            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
            const int y0 = std::max(first_row, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
            const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
            const int y1 = std::min(end_row - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const Vec3 p{double(x), double(y), 0};
                    // Rasterize each origin independently. Adjacent triangles
                    // can share a texel, but a different chart is a gutter away.
                    auto& taps = footprints[(y - first_row) * width + x];
                    for (size_t j = 0; j < taps.size(); ++j) {
                        if (taps[j].face != UINT32_MAX)
                            continue;
                        const Vec3 d = p + offsets[j] - a;
                        const double u = d.cross(ac).z / area, v = ab.cross(d).z / area;
                        if (u >= 0 && v >= 0 && u + v <= 1)
                            taps[j] = {face, static_cast<float>(u), static_cast<float>(v)};
                    }
                    Texel& hit = coverage[y * width + x];
                    if (hit.distance2 == 0)
                        continue;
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

        using Receiver = StaticVisibility::Receiver;
        using Settings = StaticVisibility::TransportSettings;

    } // namespace

    Receiver lightmap_receiver(const float* vertices, const Settings& settings, Sample sample) {
        const float* p = vertices + 9 * size_t(sample.face);
        const Vec3 a{p[0], p[1], p[2]}, b{p[3], p[4], p[5]}, c{p[6], p[7], p[8]};
        Vec3 face = (b - a).cross(c - a).normalized_or(Vec3::zero(), 0);
        // Keep exact edge hits on their own face before applying the ray offset.
        constexpr double inset = 1e-5;
        const double u = sample.u * (1 - 3 * inset) + inset, v = sample.v * (1 - 3 * inset) + inset;
        const size_t stride = settings.resolution * settings.resolution * StaticVisibility::surface_channels;
        const auto* patch = settings.surfaces + stride * sample.face;
        const Vec3 normal = StaticVisibility::surface_normal(patch, settings.resolution, u, v).normalized_or(face, 0);
        if (face.dot(normal) < 0)
            face = -face;
        return {a + (b - a) * u + (c - a) * v, normal, face};
    }

    namespace {
        enum class Selection : uint8_t {
            Open,
            Guarded,
            Recovered,
            CenterOnly
        };

        // Test the actual biased origins. Reject taps across a wall, including
        // open taps behind a very thin partition. A buried centre can escape
        // a low trim only if it has a local cap, and the path over that cap
        // and down to the candidate is clear. Never lift the lighting rays.
        Selection select_origins(const StaticVisibility& visibility,
                                 const Settings& settings,
                                 const float* vertices,
                                 const Receiver& center,
                                 const Footprint& taps,
                                 std::array<Receiver, offsets.size()>& out,
                                 size_t& count) {
            const Vec3 start = center.point + center.face * settings.bias;
            std::array<Receiver, offsets.size()> recovered;
            size_t outside = 0;
            bool guarded = false;
            for (const Sample& tap : taps) {
                if (tap.face == UINT32_MAX)
                    continue;
                const Receiver candidate = lightmap_receiver(vertices, settings, tap);
                const Vec3 end = candidate.point + candidate.face * settings.bias;
                if (!visibility.blocked(start, end)) {
                    out[count++] = candidate;
                    continue;
                }
                guarded = true;
                const Vec3 lift = center.face * (end - start).norm();
                if (visibility.blocked(start, start + lift) && !visibility.blocked(end, end + lift) &&
                    !visibility.blocked(start + lift, end + lift))
                    recovered[outside++] = candidate;
            }
            if (outside) {
                count = outside;
                std::copy_n(recovered.begin(), count, out.begin());
                return Selection::Recovered;
            }
            if (!count) {
                out[count++] = center;
                return Selection::CenterOnly;
            }
            return guarded ? Selection::Guarded : Selection::Open;
        }

    } // namespace

    LightmapStats trace_lightmap(const StaticVisibility& visibility,
                                 const float* vertices,
                                 const float* uv,
                                 size_t receiver_count,
                                 size_t width,
                                 size_t height,
                                 const Settings& settings,
                                 float* pixels,
                                 std::span<const size_t> section_counts) {
        if (!width || !height || width > lightmap_limit || height > lightmap_limit ||
            !receiver_count || receiver_count > visibility.triangle_count() || visibility.triangle_count() >= UINT32_MAX)
            throw std::invalid_argument("invalid lightmap dimensions or triangle count");
        // Receivers are the prefix of the BVH input. The integrator still
        // traces against all geometry and uses the original surface indices.
        size_t remaining = receiver_count;
        for (size_t count : section_counts) {
            if (!count || count > remaining)
                throw std::invalid_argument("invalid lightmap section size");
            remaining -= count;
        }
        if (!section_counts.empty() && remaining)
            throw std::invalid_argument("lightmap sections do not cover all triangles");
        const StaticVisibility::SurfaceIntegrator integrator(visibility, settings);

        // Only the centre coverage is atlas-sized. Bin triangles in horizontal
        // strips so the four extra raster layers stay below 13 MiB at 4096².
        constexpr size_t rows = 64;
        std::vector<std::vector<uint32_t>> strips((height + rows - 1) / rows);
        for (size_t i = 0; i < receiver_count; ++i) {
            const float* t = uv + 6 * i;
            for (int j = 0; j < 6; ++j)
                if (!(t[j] >= 0 && t[j] <= 1))
                    throw std::invalid_argument("lightmap UVs must be finite and normalized");
            const double area =
                (double(t[2]) - t[0]) * (double(t[5]) - t[1]) - (double(t[4]) - t[0]) * (double(t[3]) - t[1]);
            if (area == 0)
                continue;
            const float* p = vertices + 9 * i;
            const Vec3 a{p[0], p[1], p[2]}, b{p[3], p[4], p[5]}, c{p[6], p[7], p[8]};
            Vec3 normal;
            if (!(b - a).cross(c - a).try_normalized(normal, 0))
                throw std::invalid_argument("nonzero lightmap UV area for a collapsed triangle");
            const double lo = std::min({t[1], t[3], t[5]}) * double(height) - 0.5;
            const double hi = std::max({t[1], t[3], t[5]}) * double(height) - 0.5;
            const size_t begin = static_cast<size_t>(std::max(0.0, std::floor(lo))) / rows;
            const size_t last = std::min(height - 1, static_cast<size_t>(std::ceil(hi))) / rows;
            for (size_t j = begin; j <= last; ++j)
                strips[j].push_back(static_cast<uint32_t>(i));
        }

        std::vector<Texel> cover(width * height);
        LightmapStats stats;
        std::unordered_map<uint32_t, LightmapStats::Recovery> recoveries;
        std::atomic<bool> overflow{false};
        for (size_t strip = 0; strip < strips.size(); ++strip) {
            const size_t first = strip * rows, end = std::min(first + rows, height);
            const size_t size = (end - first) * width;
            std::vector<Footprint> footprints(size);
            for (uint32_t face : strips[strip])
                rasterize(cover, footprints, width, height, first, end, uv + 6 * size_t(face), face);

            std::vector<Selection> selections(size);
            parallel_probes(size, settings.samples, [&](size_t j) {
                const size_t i = first * width + j;
                if (cover[i].distance2 != 0)
                    return;
                const auto center = lightmap_receiver(vertices, settings, cover[i]);
                std::array<Receiver, offsets.size()> origins;
                size_t count = 0;
                selections[j] = select_origins(visibility, settings, vertices, center, footprints[j], origins, count);
                if (!integrator.evaluate({origins.data(), count}, pixels + 4 * i))
                    overflow.store(true, std::memory_order_relaxed);
            });
            // Merge in atlas order, independent of thread scheduling.
            for (size_t j = 0; j < size; ++j) {
                const size_t i = first * width + j;
                if (cover[i].distance2 != 0)
                    continue;
                ++stats.texels;
                stats.guarded += selections[j] == Selection::Guarded;
                stats.center_only += selections[j] == Selection::CenterOnly;
                if (selections[j] == Selection::Recovered) {
                    ++stats.recovered;
                    auto& example = recoveries[cover[i].face];
                    if (!example.texels)
                        example = {cover[i].face,
                                   0,
                                   i % width,
                                   i / width,
                                   lightmap_receiver(vertices, settings, cover[i]).point};
                    ++example.texels;
                }
            }
        }
        // Padding can read across strip boundaries. Only ever copy interior
        // pixels, so projected slivers and gutters can be processed in parallel.
        std::atomic<size_t> projected{0};
        parallel_probes(cover.size(), settings.samples, [&](size_t i) {
            if (cover[i].face == UINT32_MAX || cover[i].distance2 == 0)
                return;
            const auto src = padding_source(cover, i, width, height);
            if (src != i) {
                // Keep the actual donor for seam visibility checks. Its
                // distance stays nonzero so it cannot become a donor itself.
                static_cast<Sample&>(cover[i]) = cover[src];
                std::copy_n(pixels + 4 * src, 4, pixels + 4 * i);
                return;
            }
            const auto sample = lightmap_receiver(vertices, settings, cover[i]);
            if (!integrator.evaluate({&sample, 1}, pixels + 4 * i))
                overflow.store(true, std::memory_order_relaxed);
            projected.fetch_add(1, std::memory_order_relaxed);
        });
        if (overflow.load(std::memory_order_relaxed))
            throw std::overflow_error("surface lighting exceeds float32 range");
        stats.texels += projected;
        if (!stats.texels)
            throw std::invalid_argument("no lightmap texels covered");
        for (const auto& [face, recovery] : recoveries)
            stats.examples.push_back(recovery);
        const size_t limit = std::min<size_t>(16, stats.examples.size());
        std::partial_sort(
            stats.examples.begin(),
            stats.examples.begin() + limit,
            stats.examples.end(),
            [](const auto& a, const auto& b) { return a.texels != b.texels ? a.texels > b.texels : a.face < b.face; });
        stats.examples.resize(limit);
        if (!section_counts.empty())
            stats.seam_samples =
                stitch_lightmap(visibility, vertices, uv, width, height, settings, cover, section_counts, pixels);
        return stats;
    }

} // namespace termin::bake
