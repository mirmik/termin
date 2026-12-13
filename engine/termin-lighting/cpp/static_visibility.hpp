#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <termin/geom/vec3.hpp>
#include <termin/lighting/light.hpp>

namespace termin::bake {

    // Offline only. Own the input triangle soup and keep the BVH immutable
    // between queries. All pointer arguments refer to packed float32 triples.
    class StaticVisibility {
    public:
        static constexpr size_t surface_channels = 12;

        enum class ProbeFormat {
            Rgb,
            SH1
        };

        struct IndirectSettings {
            const float* surfaces; // [source triangle][v][u][surface_channels]
            size_t resolution;
            Vec3 sky;
            int samples;
            int bounces;
            double radius;
            double bias;
            ProbeFormat format;
            std::span<const Light> mixed, baked;
        };

        StaticVisibility(const float* vertices, size_t triangle_count);

        size_t triangle_count() const {
            return triangles_.size();
        }

        void hemisphere(const float* points,
                        const float* normals,
                        std::span<float> output,
                        int samples,
                        double radius,
                        double bias) const;
        void directional(const float* points,
                         const float* normals,
                         std::span<float> output,
                         Vec3 direction,
                         double radius,
                         double bias) const;
        void indirect(const float* points, std::span<float> output, const IndirectSettings& settings) const;
        void filter_indirect(const float* rgb,
                             float* output,
                             ProbeFormat format,
                             Vec3i shape,
                             Vec3 origin,
                             float spacing,
                             float bias) const;

    private:
        struct Triangle {
            Vec3f a, b, c;
            uint32_t source;
        };
        struct Hit {
            const Triangle* triangle;
            double distance, u, v;
        };
        struct Node {
            Vec3f lower, upper;
            uint32_t first, count;
            uint32_t escape; // Index after this subtree in depth-first order.
        };

        std::vector<Triangle> triangles_;
        std::vector<Node> nodes_;

        void build(uint32_t begin, uint32_t end);
        // Without a hit record, stop at the first blocker in traversal order.
        bool
        trace(Vec3 origin, Vec3 direction, double radius, Hit* nearest = nullptr, bool include_origin = false) const;
        bool visible_light(Vec3 origin, const Light& light, const LightSample& sample, double radius) const;
        Vec3 trace_indirect(Vec3 origin, Vec3 direction, const IndirectSettings& settings, uint32_t seed) const;
    };

} // namespace termin::bake
