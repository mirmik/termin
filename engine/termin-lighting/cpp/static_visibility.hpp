#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <termin/geom/aabb.hpp>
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

        struct TransportSettings {
            const float* surfaces; // [source triangle][v][u][surface_channels]
            size_t resolution;
            Vec3 sky;
            int samples;
            int bounces;
            double radius;
            double bias;
            std::span<const Light> mixed, baked;
        };

        struct Receiver {
            Vec3 point, normal, face;
        };

        // Validate the scene and build one direction set for the whole atlas.
        // A texel may distribute these paths over several surface positions.
        class SurfaceIntegrator {
        public:
            SurfaceIntegrator(const StaticVisibility& visibility, const TransportSettings& settings);
            bool evaluate(std::span<const Receiver> receivers, float* output) const;

        private:
            const StaticVisibility& visibility_;
            const TransportSettings& settings_;
            std::vector<Vec3> directions_;
        };

        StaticVisibility(const float* vertices, size_t triangle_count);

        size_t triangle_count() const {
            return triangles_.size();
        }

        // Interpolate the raw world-space shading normal of a single triangle.
        // The caller knows the face orientation and handles zero-length normals.
        static Vec3 surface_normal(const float* patch, size_t resolution, double u, double v);

        // A chord between nearby points on a curved receiver can cross
        // that receiver. Ignore only the specified face groups in one section.
        struct ReceiverGroups {
            size_t first;
            std::span<const uint32_t> groups;
            uint32_t a, b;

            bool contains(size_t face) const {
                if (face < first || face - first >= groups.size())
                    return false;
                const auto group = groups[face - first];
                return group == a || group == b;
            }
        };

        bool blocked(Vec3 start, Vec3 end, const ReceiverGroups* ignore = nullptr) const {
            return trace(start, end - start, 1, nullptr, true, ignore);
        }

        // Little-endian cell roots followed by postorder plane records.
        std::vector<uint8_t> probe_bsp(Vec3i shape, Vec3 origin, float spacing, float bias) const;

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
        void indirect(const float* points,
                      std::span<float> output,
                      const TransportSettings& settings,
                      ProbeFormat format) const;
        void surface_light(const float* points,
                           const float* normals,
                           const float* geometric_normals,
                           std::span<float> output,
                           const TransportSettings& settings) const;
        void filter_indirect(const float* rgb,
                             float* output,
                             ProbeFormat format,
                             Vec3i shape,
                             Vec3 origin,
                             float spacing,
                             float bias) const;

    private:
        static std::array<std::vector<float>, 3> probe_axes(Vec3i shape, Vec3 origin, float spacing, float bias);

        struct Triangle {
            Vec3f a, b, c;
            uint32_t source;
            uint32_t probe_rank = 0;

            AABBf bounds() const {
                return {a.cwise_min(b).cwise_min(c), a.cwise_max(b).cwise_max(c)};
            }

            Vec3 center_sum() const {
                return a.to_double() + b.to_double() + c.to_double();
            }
        };
        struct Hit {
            const Triangle* triangle;
            double distance, u, v;
        };
        struct PathResult {
            Vec3 indirect;
            bool direct_sky;
        };
        struct Node {
            Vec3f lower, upper;
            uint32_t first, count;
            uint32_t escape; // Index after this subtree in depth-first order.
        };

        std::vector<Triangle> triangles_;
        std::vector<Node> nodes_;

        void order_probe_faces(uint32_t begin, uint32_t end);
        void build(uint32_t begin, uint32_t end, unsigned depth);
        // Without a hit record, stop at the first blocker in traversal order.
        bool trace(Vec3 origin,
                   Vec3 direction,
                   double radius,
                   Hit* nearest = nullptr,
                   bool include_origin = false,
                   const ReceiverGroups* ignore = nullptr) const;
        bool visible_light(Vec3 origin, const Light& light, const LightSample& sample, double radius) const;
        Vec3 direct_diffuse(
            Vec3 point, Vec3 origin, Vec3 normal, Vec3 face, std::span<const Light> lights, double radius) const;
        PathResult trace_path(Vec3 origin, Vec3 direction, const TransportSettings& settings, uint32_t seed) const;
    };

} // namespace termin::bake
