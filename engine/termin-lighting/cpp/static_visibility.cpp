#include "static_visibility.hpp"
#include "parallel_probes.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>

namespace termin::bake {
    namespace {
        Vec3f xyz(const float* p) {
            return {p[0], p[1], p[2]};
        }

        // Double intermediates keep the offset and intersection tests accurate
        // even for triangles distant from the world origin. Both windings block.
        bool intersects_triangle(Vec3 origin,
                                 Vec3 direction,
                                 double radius,
                                 Vec3 a,
                                 Vec3 b,
                                 Vec3 c,
                                 double& distance,
                                 double& u,
                                 double& v,
                                 bool include_origin) {
            const Vec3 e1 = b - a;
            const Vec3 e2 = c - a;
            const Vec3 p = direction.cross(e2);
            const double det = e1.dot(p);
            if (det == 0)
                return false;
            const Vec3 offset = origin - a;
            u = offset.dot(p) / det;
            if (u < 0 || u > 1)
                return false;
            const Vec3 q = offset.cross(e1);
            v = direction.dot(q) / det;
            if (v < 0 || u + v > 1)
                return false;
            distance = e2.dot(q) / det;
            return (include_origin ? distance >= 0 : distance > 0) && distance <= radius;
        }

        bool intersects_bounds(Vec3 origin, Vec3 inverse, double radius, Vec3f lower, Vec3f upper) {
            if (inverse.x != 0 && inverse.y != 0 && inverse.z != 0) {
                const Vec3 a = (lower.to_double() - origin).cwise_product(inverse);
                const Vec3 b = (upper.to_double() - origin).cwise_product(inverse);
                return std::max(0.0, a.cwise_min(b).max_component()) <=
                       std::min(radius, a.cwise_max(b).min_component());
            }
            double near_t = 0, far_t = radius;
            for (int i = 0; i < 3; ++i) {
                if (inverse[i] == 0) {
                    if (origin[i] < lower[i] || origin[i] > upper[i])
                        return false;
                    continue;
                }
                const double a = (lower[i] - origin[i]) * inverse[i];
                const double b = (upper[i] - origin[i]) * inverse[i];
                near_t = std::max(near_t, std::min(a, b));
                far_t = std::min(far_t, std::max(a, b));
                if (near_t > far_t)
                    return false;
            }
            return true;
        }

        constexpr double two_pi = 2 * std::numbers::pi;
        constexpr double golden_angle = two_pi / (std::numbers::phi * std::numbers::phi);

        // Seed the sampling pattern by position, never by row or thread ID.
        uint32_t sample_seed(Vec3f position) {
            uint32_t hash = 2166136261u;
            for (int axis = 0; axis < 3; ++axis) {
                const float value = position[axis];
                hash = (hash ^ (value == 0 ? 0u : std::bit_cast<uint32_t>(value))) * 16777619u;
            }
            hash ^= hash >> 16;
            hash *= 0x7feb352du;
            hash ^= hash >> 15;
            return hash;
        }

        double random_unit(uint32_t& seed) {
            seed += 0x9e3779b9u;
            uint32_t x = seed;
            x = (x ^ (x >> 16)) * 0x7feb352du;
            x = (x ^ (x >> 15)) * 0x846ca68bu;
            x ^= x >> 16;
            return (x + 0.5) / 4294967296.0;
        }

        Vec3 tangent_to(Vec3 normal) {
            const Vec3 axis = std::abs(normal.z) < 0.9 ? Vec3::unit_z() : Vec3::unit_y();
            return axis.cross(normal).normalized();
        }

        std::vector<Vec3> cosine_samples(int samples, double phase = 0) {
            // A uniform disk lifted onto the hemisphere gives a cosine density.
            std::vector<Vec3> directions;
            directions.reserve(samples);
            for (int j = 0; j < samples; ++j) {
                const double r2 = (j + 0.5) / samples;
                const double r = std::sqrt(r2);
                const double a = golden_angle * j + phase;
                directions.emplace_back(r * std::cos(a), r * std::sin(a), std::sqrt(1 - r2));
            }
            return directions;
        }

        Vec3 cosine_direction(Vec3 normal, uint32_t& seed) {
            const Vec3 u = tangent_to(normal);
            const double phi = two_pi * random_unit(seed);
            const double r2 = random_unit(seed);
            return (u * std::cos(phi) + normal.cross(u) * std::sin(phi)) * std::sqrt(r2) + normal * std::sqrt(1 - r2);
        }

        struct BilinearSample {
            const float *a, *b, *c, *d;
            double tx, ty;

            double channel(size_t i) const {
                const double top = a[i] * (1 - tx) + b[i] * tx;
                const double bottom = c[i] * (1 - tx) + d[i] * tx;
                return top * (1 - ty) + bottom * ty;
            }

            Vec3 normal() const {
                return {channel(4), channel(5), channel(6)};
            }
        };

        BilinearSample sample_patch(const float* patch, size_t r, double u, double v) {
            // Samples are at texel centers. The unused half of the patch holds
            // its reflection across u + v = 1, so ordinary bilinear filtering
            // is continuous at the diagonal and touches no other triangle.
            constexpr size_t stride = StaticVisibility::surface_channels;
            const double x = std::clamp(u * r - 0.5, 0.0, static_cast<double>(r - 1));
            const double y = std::clamp(v * r - 0.5, 0.0, static_cast<double>(r - 1));
            const size_t x0 = static_cast<size_t>(x), y0 = static_cast<size_t>(y);
            const size_t x1 = std::min(x0 + 1, r - 1), y1 = std::min(y0 + 1, r - 1);
            const float* a = patch + (y0 * r + x0) * stride;
            const float* b = patch + (y0 * r + x1) * stride;
            const float* c = patch + (y1 * r + x0) * stride;
            const float* d = patch + (y1 * r + x1) * stride;
            return {a, b, c, d, x - x0, y - y0};
        }

        struct DiffuseSurface {
            Vec3 reflectance, normal, emission;
        };

        DiffuseSurface
        sample_surface(const StaticVisibility::TransportSettings& settings, uint32_t triangle, double u, double v) {
            const size_t r = settings.resolution;
            const float* patch = settings.surfaces + triangle * r * r * StaticVisibility::surface_channels;
            const auto s = sample_patch(patch, r, u, v);
            const Vec3 base{s.channel(0), s.channel(1), s.channel(2)};
            const double metallic = std::clamp(s.channel(8), 0.0, 1.0);
            const Vec3 emission{s.channel(9), s.channel(10), s.channel(11)};
            // Geometry already determines visibility along this path. AO is
            // applied by the receiving shader. Roughness is a specular input.
            const Vec3 diffuse = base.clamped(Vec3::zero(), {1, 1, 1}) * (1 - metallic);
            return {diffuse, s.normal(), emission.cwise_max(Vec3::zero())};
        }

        void check_samples(int samples) {
            if (samples < 1 || samples > 65536)
                throw std::invalid_argument("samples must be in [1, 65536]");
        }

        void check_light(const Light& light) {
            if (!light.color.is_finite() || light.color.min_component() < 0 || !std::isfinite(light.intensity) ||
                light.intensity < 0 || !light.intensity_rgb().is_finite())
                throw std::invalid_argument("light color and intensity must give finite non-negative radiance");
            if (light.type != LightType::Point && !light.direction.normalized().is_finite())
                throw std::invalid_argument("light direction must be finite and nonzero");
            if (light.type != LightType::Directional) {
                if (!light.position.is_finite())
                    throw std::invalid_argument("light position must be finite");
                if (light.range && (!std::isfinite(*light.range) || *light.range < 0))
                    throw std::invalid_argument("light range must be finite and non-negative");
                const auto& a = light.attenuation;
                if (!std::isfinite(a.constant) || !std::isfinite(a.linear) || !std::isfinite(a.quadratic))
                    throw std::invalid_argument("light attenuation must be finite");
            }
            if (light.type == LightType::Spot && !(0 <= light.inner_angle && light.inner_angle <= light.outer_angle &&
                                                   light.outer_angle <= std::numbers::pi))
                throw std::invalid_argument("spot light requires 0 <= inner_angle <= outer_angle <= pi");
        }

        void check_transport(const StaticVisibility::TransportSettings& settings, size_t triangle_count) {
            check_samples(settings.samples);
            if (settings.bounces < 1 || settings.bounces > 4)
                throw std::invalid_argument("bounces must be in [1, 4]");
            if (!settings.sky.is_finite() || settings.sky.min_component() < 0)
                throw std::invalid_argument("sky must contain finite non-negative radiance");
            for (const auto lights : {settings.mixed, settings.baked})
                for (const Light& light : lights)
                    check_light(light);
            const size_t patch_size = settings.resolution * settings.resolution * StaticVisibility::surface_channels;
            for (size_t i = 0; i < triangle_count * patch_size; ++i) {
                if (!std::isfinite(settings.surfaces[i]))
                    throw std::invalid_argument("non-finite surface value in triangle " +
                                                std::to_string(i / patch_size));
            }
        }

        bool store_rgb(float* output, Vec3 rgb) {
            if (!rgb.is_finite() || rgb.cwise_abs().max_component() > std::numeric_limits<float>::max())
                return false;
            for (int c = 0; c < 3; ++c)
                output[c] = static_cast<float>(rgb[c]);
            return true;
        }

        using ProbeCoefficients = std::array<Vec3, 4>;

        // The clamped-cosine convolution divided by pi is already included:
        // DC = mean(L), first order = 2 mean(L * direction).
        void project_sh(ProbeCoefficients& sum, Vec3 direction, Vec3 radiance) {
            sum[0] += radiance;
            for (int axis = 0; axis < 3; ++axis)
                sum[1 + axis] += radiance * (2 * direction[axis]);
        }

        void check_ray_limits(double radius, double bias) {
            if (!std::isfinite(radius) || radius <= 0)
                throw std::invalid_argument("radius must be finite and positive");
            if (!std::isfinite(bias) || bias < 0)
                throw std::invalid_argument("bias must be finite and non-negative");
        }

        void check_points(const float* points, size_t count, double radius, double bias) {
            check_ray_limits(radius, bias);
            // Validate before starting worker threads so bad input is reported
            // to Python deterministically and no worker can throw.
            for (size_t i = 0; i < count; ++i) {
                if (!xyz(points + 3 * i).is_finite())
                    throw std::invalid_argument("non-finite point at row " + std::to_string(i));
            }
        }

        void check_normals(const float* normals, size_t count, const char* name) {
            for (size_t i = 0; i < count; ++i) {
                const Vec3f normal = xyz(normals + 3 * i);
                if (!normal.is_finite() || normal == Vec3f::zero())
                    throw std::invalid_argument(std::string("non-finite or zero ") + name + " at row " +
                                                std::to_string(i));
            }
        }

        Vec3 unit_normal(const float* normals, size_t i) {
            const Vec3 normal = xyz(normals + 3 * i).to_double();
            // Squaring any nonzero float32 is safe in double.
            return normal / normal.norm();
        }

        template <class Query>
        void for_each_probe(const float* points,
                            const float* normals,
                            std::span<float> output,
                            int samples,
                            double radius,
                            double bias,
                            Query query) {
            check_points(points, output.size(), radius, bias);
            check_normals(normals, output.size(), "normal");
            parallel_probes(output.size(), samples, [&](size_t i) {
                const Vec3f point = xyz(points + 3 * i);
                const Vec3 n = unit_normal(normals, i);
                output[i] = query(point, point.to_double() + n * bias, n);
            });
        }
    } // namespace

    Vec3 StaticVisibility::surface_normal(const float* patch, size_t resolution, double u, double v) {
        return sample_patch(patch, resolution, u, v).normal();
    }

    StaticVisibility::StaticVisibility(const float* vertices, size_t triangle_count) {
        if (triangle_count > std::numeric_limits<uint32_t>::max())
            throw std::invalid_argument("too many triangles for the visibility BVH");
        triangles_.reserve(triangle_count);
        for (size_t i = 0; i < triangle_count; ++i) {
            const auto* p = vertices + i * 9;
            Triangle t{xyz(p), xyz(p + 3), xyz(p + 6), static_cast<uint32_t>(i)};
            if (!t.a.is_finite() || !t.b.is_finite() || !t.c.is_finite())
                throw std::invalid_argument("non-finite vertex in triangle " + std::to_string(i));
            triangles_.push_back(t);
        }
        if (triangle_count) {
            order_probe_faces(0, static_cast<uint32_t>(triangle_count));
            build(0, static_cast<uint32_t>(triangle_count), 0);
        }
    }

    // The BSP uses a limited number of cuts per cell. Keep its spatial
    // priority (longest-axis median order) independent of ray BVH layout.
    void StaticVisibility::order_probe_faces(uint32_t begin, uint32_t end) {
        if (end - begin <= 4) {
            for (uint32_t i = begin; i < end; ++i)
                triangles_[i].probe_rank = i;
            return;
        }
        auto box = triangles_[begin].bounds();
        for (uint32_t i = begin + 1; i < end; ++i)
            box = box.merge(triangles_[i].bounds());
        const Vec3 extent = box.max_point.to_double() - box.min_point.to_double();
        int axis = extent.y > extent.x ? 1 : 0;
        if (extent.z > extent[axis])
            axis = 2;
        const auto middle = begin + (end - begin) / 2;
        std::nth_element(
            triangles_.begin() + begin,
            triangles_.begin() + middle,
            triangles_.begin() + end,
            [axis](const Triangle& a, const Triangle& b) { return a.center_sum()[axis] < b.center_sum()[axis]; });
        order_probe_faces(begin, middle);
        order_probe_faces(middle, end);
    }

    namespace {
        // Bin centroids but score the complete triangle bounds. A median cut
        // through terrain can otherwise leave large overlapping subtrees.
        constexpr int bin_count = 12;

        struct Bin {
            AABBf bounds;
            uint32_t count = 0;

            void add(AABBf box, uint32_t n) {
                if (n) {
                    bounds = count ? bounds.merge(box) : box;
                    count += n;
                }
            }

            double cost() const {
                if (!count)
                    return 0;
                return count * AABB(bounds.min_point.to_double(), bounds.max_point.to_double()).surface_area();
            }
        };
    } // namespace

    void StaticVisibility::build(uint32_t begin, uint32_t end, unsigned depth) {
        AABBf box = triangles_[begin].bounds();
        const Vec3 first = triangles_[begin].center_sum();
        AABB centers{first, first};
        for (uint32_t i = begin + 1; i < end; ++i) {
            box = box.merge(triangles_[i].bounds());
            centers.extend(triangles_[i].center_sum());
        }
        const size_t index = nodes_.size();
        const uint32_t count = end - begin;
        nodes_.push_back({box.min_point, box.max_point, begin, count, 0});
        if (count > 4) {
            const Vec3 extent = centers.size();
            const Vec3 scale{extent.x > 0 ? bin_count / extent.x : 0,
                             extent.y > 0 ? bin_count / extent.y : 0,
                             extent.z > 0 ? bin_count / extent.z : 0};
            const auto bin = [&](Vec3 c, int axis) {
                return std::min(bin_count - 1, int((c[axis] - centers.min_point[axis]) * scale[axis]));
            };
            int axis = -1, cut = 0;
            // Bound recursion even if every cut peels off a single outlier.
            if (depth < 48) {
                std::array<std::array<Bin, bin_count>, 3> bins{};
                for (uint32_t i = begin; i < end; ++i) {
                    const auto c = triangles_[i].center_sum();
                    const auto b = triangles_[i].bounds();
                    for (int k = 0; k < 3; ++k)
                        bins[k][bin(c, k)].add(b, 1);
                }
                double best = std::numeric_limits<double>::infinity();
                for (int k = 0; k < 3; ++k) {
                    if (extent[k] == 0)
                        continue;
                    Bin left, right;
                    std::array<double, bin_count> suffix;
                    for (int j = bin_count - 1; j > 0; --j) {
                        right.add(bins[k][j].bounds, bins[k][j].count);
                        suffix[j] = right.cost();
                    }
                    for (int j = 0; j < bin_count - 1; ++j) {
                        left.add(bins[k][j].bounds, bins[k][j].count);
                        const double cost = left.cost() + suffix[j + 1];
                        if (cost < best) {
                            best = cost;
                            axis = k;
                            cut = j;
                        }
                    }
                }
            }
            uint32_t middle = begin + count / 2;
            if (axis >= 0) {
                const auto pivot = std::partition(triangles_.begin() + begin,
                                                  triangles_.begin() + end,
                                                  [&](const Triangle& t) { return bin(t.center_sum(), axis) <= cut; });
                middle = static_cast<uint32_t>(pivot - triangles_.begin());
            }
            nodes_[index].count = 0;
            build(begin, middle, depth + 1);
            build(middle, end, depth + 1);
        }
        nodes_[index].escape = static_cast<uint32_t>(nodes_.size());
    }

    bool StaticVisibility::trace(Vec3 origin,
                                 Vec3 direction,
                                 double radius,
                                 Hit* nearest,
                                 bool include_origin,
                                 const ReceiverGroups* ignore) const {
        // A zero inverse marks a parallel slab, including origins on its faces.
        const Vec3 inverse{direction.x == 0 ? 0 : 1 / direction.x,
                           direction.y == 0 ? 0 : 1 / direction.y,
                           direction.z == 0 ? 0 : 1 / direction.z};
        bool found = false;
        double bounds_radius = radius;
        for (size_t i = 0; i < nodes_.size();) {
            const Node& node = nodes_[i];
            if (!intersects_bounds(origin, inverse, bounds_radius, node.lower, node.upper)) {
                i = node.escape;
                continue;
            }
            for (uint32_t j = 0; j < node.count; ++j) {
                const Triangle& t = triangles_[node.first + j];
                double distance, u, v;
                if (!intersects_triangle(origin,
                                         direction,
                                         radius,
                                         t.a.to_double(),
                                         t.b.to_double(),
                                         t.c.to_double(),
                                         distance,
                                         u,
                                         v,
                                         include_origin))
                    continue;
                if (ignore && ignore->contains(t.source))
                    continue;
                if (!nearest)
                    return true;
                if (found && distance == radius && t.source >= nearest->triangle->source)
                    continue;
                *nearest = {&t, distance, u, v};
                radius = distance;
                // Slab and triangle distances round differently. Let coincident
                // faces reach the exact distance/source tie-break above.
                bounds_radius = distance * (1 + 8 * std::numeric_limits<double>::epsilon());
                found = true;
            }
            ++i;
        }
        return found;
    }

    void StaticVisibility::hemisphere(const float* points,
                                      const float* normals,
                                      std::span<float> output,
                                      int samples,
                                      double radius,
                                      double bias) const {
        check_samples(samples);
        const auto directions = cosine_samples(samples);
        for_each_probe(points, normals, output, samples, radius, bias, [&](Vec3f point, Vec3 origin, Vec3 n) {
            const Vec3 tangent = tangent_to(n);
            const double angle = sample_seed(point) * (two_pi / 4294967296.0);
            const Vec3 u = tangent * std::cos(angle) + n.cross(tangent) * std::sin(angle);
            const Vec3 v = n.cross(u);
            int open = 0;
            for (const Vec3& d : directions)
                open += !trace(origin, u * d.x + v * d.y + n * d.z, radius);
            return static_cast<float>(open) / samples;
        });
    }

    void StaticVisibility::directional(const float* points,
                                       const float* normals,
                                       std::span<float> output,
                                       Vec3 direction,
                                       double radius,
                                       double bias) const {
        Vec3 unit;
        if (!direction.try_normalized(unit, 0))
            throw std::invalid_argument("direction must be finite and nonzero");
        for_each_probe(points, normals, output, 1, radius, bias, [&](Vec3f, Vec3 origin, Vec3) {
            return trace(origin, unit, radius) ? 0.f : 1.f;
        });
    }

    bool
    StaticVisibility::visible_light(Vec3 origin, const Light& light, const LightSample& sample, double radius) const {
        if (sample.radiance.max_component() <= 0)
            return false;
        if (light.type == LightType::Directional)
            return !trace(origin, sample.L, radius);
        // Stop at the source, including for a biased origin. An object behind
        // the light must never occlude it. The emitter itself is not a blocker.
        return !trace(origin, light.position - origin, std::nextafter(1.0, 0.0));
    }

    Vec3 StaticVisibility::direct_diffuse(
        Vec3 point, Vec3 origin, Vec3 normal, Vec3 face, std::span<const Light> lights, double radius) const {
        Vec3 sum{};
        for (const Light& light : lights) {
            if (light.type != LightType::Directional && light.range && *light.range > 0 &&
                (light.position - point).norm_squared() > *light.range * *light.range)
                continue;
            // Sample attenuation at the actual surface. Only the visibility
            // ray is offset so that nearby lights keep the correct distance.
            const LightSample sample = light.sample(point);
            const double cosine = normal.dot(sample.L);
            if (cosine > 0 && face.dot(sample.L) > 0 && visible_light(origin, light, sample, radius))
                sum += sample.radiance * (cosine / std::numbers::pi);
        }
        return sum;
    }

    StaticVisibility::PathResult
    StaticVisibility::trace_path(Vec3 origin, Vec3 direction, const TransportSettings& settings, uint32_t seed) const {
        Vec3 radiance{};
        Vec3 throughput{1, 1, 1};
        for (int depth = 0; depth <= settings.bounces; ++depth) {
            Hit hit{};
            if (!trace(origin, direction, settings.radius, &hit)) {
                // Probes and texels account for the direct sky separately.
                // Report it on this first miss without a second visibility ray.
                if (depth > 0 && direction.z > 0)
                    radiance += throughput.cwise_product(settings.sky);
                return {radiance, depth == 0 && direction.z > 0};
            }
            const Triangle& t = *hit.triangle;
            const auto surface = sample_surface(settings, t.source, hit.u, hit.v);
            radiance += throughput.cwise_product(surface.emission);
            if (depth == settings.bounces)
                break;
            throughput = throughput.cwise_product(surface.reflectance);
            if (throughput.max_component() == 0)
                break;

            const Vec3 a = t.a.to_double();
            Vec3 face;
            if (!(t.b.to_double() - a).cross(t.c.to_double() - a).try_normalized(face, 0))
                break;
            if (face.dot(direction) > 0)
                face = -face;
            // Flip the shading frame along with the two-sided geometry.
            // Interpolated normals can cancel or face away from the receiver.
            Vec3 normal = surface.normal.normalized_or(face, 0);
            if (normal.dot(face) < 0)
                normal = -normal;
            if (normal.dot(direction) >= 0)
                normal = face;
            const Vec3 point = origin + direction * hit.distance;
            origin = point + face * settings.bias;
            // Next-event estimation at each diffuse vertex. Throughput already
            // contains this surface's diffuse reflectance. Both light classes
            // participate here, independent of their real-time shadow settings.
            for (const auto lights : {settings.mixed, settings.baked}) {
                if (!lights.empty())
                    radiance +=
                        throughput.cwise_product(direct_diffuse(point, origin, normal, face, lights, settings.radius));
            }
            direction = cosine_direction(normal, seed);
            // A tilted normal map cannot send light through the wall.
            if (direction.dot(face) <= 0)
                break;
        }
        return {radiance, false};
    }

    void StaticVisibility::indirect(const float* points,
                                    std::span<float> output,
                                    const TransportSettings& settings,
                                    ProbeFormat format) const {
        const size_t coefficients = format == ProbeFormat::SH1 ? 4 : 1;
        const size_t count = output.size() / (coefficients * 3);
        check_points(points, count, settings.radius, settings.bias);
        check_transport(settings, triangles_.size());

        std::atomic<bool> overflow{false};
        parallel_probes(count, settings.samples, [&](size_t i) {
            const Vec3f point = xyz(points + 3 * i);
            uint32_t seed = sample_seed(point);
            const double rotation = two_pi * random_unit(seed);
            const double offset = random_unit(seed);
            ProbeCoefficients sum{};
            for (int j = 0; j < settings.samples; ++j) {
                // A stratified uniform sphere for the isotropic receiving
                // probe. Subsequent directions sample the cosine-weighted BRDF.
                const double z = 1 - 2 * (j + offset) / settings.samples;
                const double r = std::sqrt(1 - z * z);
                const double angle = rotation + golden_angle * j;
                const Vec3 direction{r * std::cos(angle), r * std::sin(angle), z};
                const Vec3 incoming =
                    trace_path(point.to_double(), direction, settings, seed + j * 0x85ebca6bu).indirect;
                if (format == ProbeFormat::SH1)
                    project_sh(sum, direction, incoming);
                else
                    sum[0] += incoming;
            }
            for (size_t c = 0; c < coefficients; ++c)
                sum[c] /= settings.samples;
            // Delta lights are integrated exactly once, outside the sampled
            // average. Mixed direct light belongs to the real-time renderer.
            for (const Light& light : settings.baked) {
                const LightSample sample = light.sample(point.to_double());
                if (visible_light(point.to_double(), light, sample, settings.radius))
                    project_sh(sum, sample.L, sample.radiance / (4 * std::numbers::pi));
            }
            for (size_t c = 0; c < coefficients; ++c) {
                if (!store_rgb(output.data() + 3 * (coefficients * i + c), sum[c])) {
                    overflow.store(true, std::memory_order_relaxed);
                    return;
                }
            }
        });
        if (overflow.load(std::memory_order_relaxed))
            throw std::overflow_error("indirect radiance exceeds float32 range");
    }

    StaticVisibility::SurfaceIntegrator::SurfaceIntegrator(const StaticVisibility& visibility,
                                                           const TransportSettings& settings)
        : visibility_(visibility),
          settings_(settings) {
        check_ray_limits(settings.radius, settings.bias);
        check_transport(settings, visibility.triangle_count());
        // Keep the spiral and per-path seeds coherent across batches and UV seams.
        directions_ = cosine_samples(settings.samples, golden_angle * 0.5);
    }

    bool StaticVisibility::SurfaceIntegrator::evaluate(std::span<const Receiver> receivers, float* output) const {
        const auto& settings = settings_;
        const int count = static_cast<int>(receivers.size());
        int sky_hits = 0;
        Vec3 indirect{}, direct{};
        for (int k = 0; k < count; ++k) {
            const auto& [point, normal, face] = receivers[k];
            const Vec3 origin = point + face * settings.bias;
            const Vec3 u = tangent_to(normal);
            const Vec3 v = normal.cross(u);
            // Interleaving gives each origin the full radial range. Every path
            // is evaluated exactly once, including for non-divisible budgets.
            for (int j = k; j < settings.samples; j += count) {
                const Vec3 d = directions_[j];
                const Vec3 direction = u * d.x + v * d.y + normal * d.z;
                if (direction.dot(face) <= 0)
                    continue;
                const auto hit = visibility_.trace_path(origin, direction, settings, (j + 1) * 0x85ebca6bu);
                sky_hits += hit.direct_sky;
                indirect += hit.indirect;
            }
            direct += visibility_.direct_diffuse(point, origin, normal, face, settings.baked, settings.radius);
        }
        const double sky = static_cast<double>(sky_hits) / settings.samples;
        output[0] = static_cast<float>(sky);
        return store_rgb(output + 1, settings.sky * sky + indirect / settings.samples + direct / count);
    }

    void StaticVisibility::surface_light(const float* points,
                                         const float* normals,
                                         const float* geometric_normals,
                                         std::span<float> output,
                                         const TransportSettings& settings) const {
        const size_t count = output.size() / 4;
        check_points(points, count, settings.radius, settings.bias);
        check_normals(normals, count, "normal");
        if (geometric_normals)
            check_normals(geometric_normals, count, "geometric normal");
        const SurfaceIntegrator integrator(*this, settings);
        std::atomic<bool> overflow{false};
        parallel_probes(count, settings.samples, [&](size_t i) {
            const Vec3 point = xyz(points + 3 * i).to_double();
            const Vec3 normal = unit_normal(normals, i);
            const Vec3 face = geometric_normals ? unit_normal(geometric_normals, i) : normal;
            const Receiver receiver{point, normal, face};
            if (!integrator.evaluate({&receiver, 1}, output.data() + 4 * i))
                overflow.store(true, std::memory_order_relaxed);
        });
        if (overflow.load(std::memory_order_relaxed))
            throw std::overflow_error("surface lighting exceeds float32 range");
    }

    std::array<std::vector<float>, 3>
    StaticVisibility::probe_axes(Vec3i shape, Vec3 origin, float spacing, float bias) {
        if (!std::isfinite(spacing) || spacing <= 0)
            throw std::invalid_argument("spacing must be finite and positive");
        if (!std::isfinite(bias) || bias < 0)
            throw std::invalid_argument("bias must be finite and non-negative");
        if (!origin.is_finite() || origin.cwise_abs().max_component() > std::numeric_limits<float>::max())
            throw std::invalid_argument("origin must contain finite float32 coordinates");
        // Match the float32 lattice used when tracing the probes, including
        // the additional positive Z offset. No dense XYZ array is needed.
        std::array<std::vector<float>, 3> axes;
        for (int k = 0; k < 3; ++k) {
            axes[k].resize(shape[k]);
            for (int i = 0; i < shape[k]; ++i) {
                float coordinate = static_cast<float>(i) * spacing;
                coordinate += static_cast<float>(origin[k]);
                if (k == 2)
                    coordinate += bias;
                if (!std::isfinite(coordinate) || (i > 0 && coordinate <= axes[k][i - 1]))
                    throw std::invalid_argument("probe grid exceeds float32 coordinate precision");
                axes[k][i] = coordinate;
            }
        }
        return axes;
    }

    void StaticVisibility::filter_indirect(const float* rgb,
                                           float* output,
                                           ProbeFormat format,
                                           Vec3i shape,
                                           Vec3 origin,
                                           float spacing,
                                           float bias) const {
        const auto axes = probe_axes(shape, origin, spacing, bias);
        const size_t count = static_cast<size_t>(shape.x) * shape.y * shape.z;
        const size_t channels = format == ProbeFormat::SH1 ? 12 : 3;
        for (size_t i = 0; i < count * channels; ++i) {
            if (!std::isfinite(rgb[i]) || (rgb[i] < 0 && i % channels < 3))
                throw std::invalid_argument("invalid indirect RGB at probe " + std::to_string(i / channels));
        }
        const auto cell = [&](size_t i) {
            return Vec3i{static_cast<int>(i % shape.x),
                         static_cast<int>((i / shape.x) % shape.y),
                         static_cast<int>(i / shape.x / shape.y)};
        };
        const auto inside = [&](Vec3i p) {
            return p.x >= 0 && p.x < shape.x && p.y >= 0 && p.y < shape.y && p.z >= 0 && p.z < shape.z;
        };
        const auto index = [&](Vec3i p) {
            return (static_cast<size_t>(p.z) * shape.y + p.y) * shape.x + p.x;
        };
        const auto position = [&](Vec3i p) {
            return Vec3{axes[0][p.x], axes[1][p.y], axes[2][p.z]};
        };

        // The other 13 offsets are the negatives. Cache one visibility bit
        // per undirected edge, so neither atomics nor duplicate rays are needed.
        const std::array<Vec3i, 13> forward{{
            {1, 0, 0},
            {-1, 1, 0},
            {0, 1, 0},
            {1, 1, 0},
            {-1, -1, 1},
            {0, -1, 1},
            {1, -1, 1},
            {-1, 0, 1},
            {0, 0, 1},
            {1, 0, 1},
            {-1, 1, 1},
            {0, 1, 1},
            {1, 1, 1},
        }};
        std::vector<uint16_t> blocked(count);
        if (!nodes_.empty()) {
            parallel_probes(count, 13, [&](size_t i) {
                const Vec3i p = cell(i);
                const Vec3 start = position(p);
                uint16_t mask = 0;
                for (size_t k = 0; k < forward.size(); ++k) {
                    const Vec3i q = p + forward[k];
                    // A non-unit ray parameterizes the closed segment [0, 1].
                    if (inside(q) && this->blocked(start, position(q)))
                        mask |= 1u << k;
                }
                blocked[i] = mask;
            });
        }
        parallel_probes(count, 13, [&](size_t i) {
            const Vec3i p = cell(i);
            std::array<double, 12> sum{};
            for (size_t c = 0; c < channels; ++c)
                sum[c] = static_cast<double>(rgb[channels * i + c]) * 8;
            int total = 8;
            for (size_t k = 0; k < forward.size(); ++k) {
                const Vec3i step = forward[k];
                const int weight = 1 << ((step.x == 0) + (step.y == 0) + (step.z == 0));
                for (const Vec3i q : {p + step, p - step}) {
                    if (!inside(q))
                        continue;
                    const size_t j = index(q);
                    if (blocked[std::min(i, j)] & (1u << k))
                        continue;
                    for (size_t c = 0; c < channels; ++c)
                        sum[c] += static_cast<double>(rgb[channels * j + c]) * weight;
                    total += weight;
                }
            }
            for (size_t c = 0; c < channels; ++c)
                output[channels * i + c] = static_cast<float>(sum[c] / total);
        });
    }
} // namespace termin::bake
