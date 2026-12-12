#pragma once

#include "box_collider.hpp"
#include "collider_primitive.hpp"
#include "sphere_collider.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace termin {
    namespace colliders {

        /**
         * Capsule collider — капсула (цилиндр с полусферами на концах).
         *
         * Геометрия определяется:
         * - half_height: половина высоты цилиндрической части (без учёта полусфер)
         * - radius: радиус цилиндра и полусфер
         * - transform: позиция центра, ориентация (ось = local Z) и масштаб
         *
         * Эффективные размеры:
         * - effective_half_height = half_height * scale.z
         * - effective_radius = radius * min(scale.x, scale.y)
         */
        class CapsuleCollider : public ColliderPrimitive {
        public:
            double half_height; // Половина высоты цилиндрической части
            double radius;      // Радиус

            CapsuleCollider()
                : ColliderPrimitive(),
                  half_height(0.25),
                  radius(0.25) {}

            CapsuleCollider(double half_height, double radius, const GeneralPose3& t = GeneralPose3())
                : ColliderPrimitive(t),
                  half_height(half_height),
                  radius(radius) {}

            // Создать из общей высоты (включая полусферы)
            static CapsuleCollider
            from_total_height(double total_height, double radius, const GeneralPose3& t = GeneralPose3()) {
                double hh = std::max(0.0, (total_height - 2.0 * radius) / 2.0);
                return CapsuleCollider(hh, radius, t);
            }

            // ==================== Эффективные размеры ====================

            /**
             * Половина высоты с учётом scale.z.
             */
            double effective_half_height() const {
                return half_height * transform.scale.z;
            }

            /**
             * Радиус с учётом radial scale (min of x, y).
             */
            double effective_radius() const {
                return radius * std::min(transform.scale.x, transform.scale.y);
            }

            /**
             * Направление оси (local Z, трансформированный rotation).
             */
            Vec3 axis_direction() const {
                return transform.ang.rotate(Vec3(0, 0, 1));
            }

            /**
             * Концы капсулы (центры полусфер) в мировых координатах.
             */
            Vec3 world_a() const {
                double hh = effective_half_height();
                Vec3 local_a(0, 0, -hh);
                return pose().transform_point(local_a);
            }

            Vec3 world_b() const {
                double hh = effective_half_height();
                Vec3 local_b(0, 0, +hh);
                return pose().transform_point(local_b);
            }

            // ==================== Интерфейс Collider ====================

            ColliderType type() const override {
                return ColliderType::Capsule;
            }

            AABB aabb() const override {
                Vec3 a = world_a();
                Vec3 b = world_b();
                double r = effective_radius();
                Vec3 rv(r, r, r);
                Vec3 min_pt = a.cwise_min(b);
                Vec3 max_pt = a.cwise_max(b);
                return AABB(min_pt - rv, max_pt + rv);
            }

            RayHit closest_to_ray(const Ray3& ray) const override;
            ColliderHit closest_from_primitive(const ColliderPrimitive& first) const override {
                return first.closest_to_capsule_impl(*this);
            }

            std::unique_ptr<ColliderPrimitive> clone_at(const GeneralPose3& pose) const override {
                return std::make_unique<CapsuleCollider>(half_height, radius, pose);
            }

            Vec3 support(const Vec3& direction) const override {
                Vec3 a = world_a();
                Vec3 b = world_b();
                Vec3 base = (direction.dot(b - a) >= 0) ? b : a;
                double len = direction.norm();
                if (len < 1e-12)
                    return base;
                return base + direction * (effective_radius() / len);
            }

            // Double dispatch implementations
            ColliderHit closest_to_box_impl(const BoxCollider& box) const override;
            ColliderHit closest_to_sphere_impl(const SphereCollider& sphere) const override;
            ColliderHit closest_to_capsule_impl(const CapsuleCollider& capsule) const override;

        private:
            /**
             * Ближайшие точки между двумя отрезками.
             */
            static void
            closest_points_segments(const Vec3& a1, const Vec3& b1, const Vec3& a2, const Vec3& b2, Vec3& p1, Vec3& p2);

            /**
             * Проекция точки на отрезок [A, B], возвращает параметр t ∈ [0, 1].
             */
            static double project_to_segment(const Vec3& p, const Vec3& a, const Vec3& b);

            /**
             * Пересечение луча со сферой, возвращает t или nullopt.
             */
            static std::optional<double>
            sphere_ray_hit(const Vec3& center, double r, const Vec3& origin, const Vec3& dir);
        };

        // ==================== Реализация методов ====================

        inline double CapsuleCollider::project_to_segment(const Vec3& p, const Vec3& a, const Vec3& b) {
            Vec3 ab = b - a;
            double len_sq = ab.dot(ab);
            if (len_sq < 1e-16)
                return 0.0;
            double t = (p - a).dot(ab) / len_sq;
            return std::clamp(t, 0.0, 1.0);
        }

        inline void CapsuleCollider::closest_points_segments(
            const Vec3& a1, const Vec3& b1, const Vec3& a2, const Vec3& b2, Vec3& p1, Vec3& p2) {
            Vec3 d1 = b1 - a1;
            Vec3 d2 = b2 - a2;
            Vec3 r = a1 - a2;

            double a = d1.dot(d1);
            double e = d2.dot(d2);
            double f = d2.dot(r);

            double s = 0, t = 0;

            if (a < 1e-10 && e < 1e-10) {
                // Оба отрезка вырождены в точки
                p1 = a1;
                p2 = a2;
                return;
            }

            if (a < 1e-10) {
                // Первый отрезок вырожден
                s = 0;
                t = std::clamp(f / e, 0.0, 1.0);
            } else {
                double c = d1.dot(r);
                if (e < 1e-10) {
                    // Второй отрезок вырожден
                    t = 0;
                    s = std::clamp(-c / a, 0.0, 1.0);
                } else {
                    double b = d1.dot(d2);
                    double denom = a * e - b * b;

                    if (std::abs(denom) > 1e-10) {
                        s = std::clamp((b * f - c * e) / denom, 0.0, 1.0);
                    } else {
                        s = 0;
                    }

                    t = (b * s + f) / e;

                    if (t < 0) {
                        t = 0;
                        s = std::clamp(-c / a, 0.0, 1.0);
                    } else if (t > 1) {
                        t = 1;
                        s = std::clamp((b - c) / a, 0.0, 1.0);
                    }
                }
            }

            p1 = a1 + d1 * s;
            p2 = a2 + d2 * t;
        }

        inline std::optional<double>
        CapsuleCollider::sphere_ray_hit(const Vec3& center, double r, const Vec3& origin, const Vec3& dir) {
            Vec3 m = origin - center;
            double b = m.dot(dir);
            double c = m.dot(m) - r * r;
            double disc = b * b - c;

            if (disc < 0)
                return std::nullopt;

            double sqrt_disc = std::sqrt(disc);
            double t0 = -b - sqrt_disc;
            if (t0 >= 0)
                return t0;

            double t1 = -b + sqrt_disc;
            if (t1 >= 0)
                return t1;

            return std::nullopt;
        }

        inline RayHit CapsuleCollider::closest_to_ray(const Ray3& ray) const {
            RayHit result;

            Vec3 A = world_a();
            Vec3 B = world_b();
            double R = effective_radius();
            Vec3 O = ray.origin;
            Vec3 D = ray.direction;

            Vec3 axis = B - A;
            double length = axis.norm();

            // Вырожденная капсула → сфера
            if (length < 1e-10) {
                SphereCollider sphere(R, GeneralPose3(Quat::identity(), A, Vec3(1, 1, 1)));
                return sphere.closest_to_ray(ray);
            }

            Vec3 U = axis / length;

            // Проверка: луч внутри капсулы?
            double proj0 = (O - A).dot(U);
            Vec3 closest_axis_pt = A + U * std::clamp(proj0, 0.0, length);
            double dist_axis0 = (O - closest_axis_pt).norm();
            if (dist_axis0 <= R + 1e-8) {
                result.point_on_collider = O;
                result.point_on_ray = O;
                result.distance = 0.0;
                // Preserve the overlap-at-origin contract. A strict interior
                // point has no surface normal; a boundary origin does.
                if (dist_axis0 > 1e-10 && std::abs(dist_axis0 - R) <= 1e-8)
                    result.normal = (O - closest_axis_pt) / dist_axis0;
                return result;
            }

            std::vector<double> t_candidates;

            // 1. Пересечение с цилиндрической частью
            Vec3 w = O - A;
            double w_par = w.dot(U);
            Vec3 w_perp = w - U * w_par;
            double D_par = D.dot(U);
            Vec3 D_perp = D - U * D_par;

            double a = D_perp.dot(D_perp);
            double b = 2.0 * D_perp.dot(w_perp);
            double c = w_perp.dot(w_perp) - R * R;

            if (a > 1e-12) {
                double disc = b * b - 4.0 * a * c;
                if (disc >= 0) {
                    double sqrt_disc = std::sqrt(disc);
                    double t0 = (-b - sqrt_disc) / (2.0 * a);
                    double t1 = (-b + sqrt_disc) / (2.0 * a);

                    for (double t : {t0, t1}) {
                        if (t < 0)
                            continue;
                        double s = w_par + t * D_par; // параметр вдоль оси
                        if (s >= 0 && s <= length) {
                            t_candidates.push_back(t);
                        }
                    }
                }
            }

            // 2. Пересечение со сферическими концами
            auto t_sphere_a = sphere_ray_hit(A, R, O, D);
            if (t_sphere_a)
                t_candidates.push_back(*t_sphere_a);

            auto t_sphere_b = sphere_ray_hit(B, R, O, D);
            if (t_sphere_b)
                t_candidates.push_back(*t_sphere_b);

            // Есть пересечение?
            if (!t_candidates.empty()) {
                double t_hit = *std::min_element(t_candidates.begin(), t_candidates.end());
                Vec3 p_hit = ray.point_at(t_hit);
                result.point_on_ray = p_hit;
                result.point_on_collider = p_hit;
                result.distance = 0.0;
                const Vec3 axis_point = A + (B - A) * project_to_segment(p_hit, A, B);
                result.normal = (p_hit - axis_point).normalized();
                return result;
            }

            // Нет пересечения — ближайшие точки между лучом и осью капсулы
            const double FAR = 1e6;
            Vec3 ray_end = O + D * FAR;

            Vec3 p_seg, p_ray_seg;
            closest_points_segments(A, B, O, ray_end, p_seg, p_ray_seg);

            Vec3 dir_vec = p_ray_seg - p_seg;
            double n = dir_vec.norm();

            if (n > 1e-10) {
                result.point_on_collider = p_seg + dir_vec * (R / n);
            } else {
                // Луч параллелен оси
                Vec3 normal = U.cross(Vec3(1, 0, 0));
                if (normal.norm() < 1e-8) {
                    normal = U.cross(Vec3(0, 1, 0));
                }
                normal = normal.normalized();
                result.point_on_collider = p_seg + normal * R;
            }

            result.point_on_ray = p_ray_seg;
            result.distance = (result.point_on_collider - p_ray_seg).norm();

            return result;
        }

        inline ColliderHit CapsuleCollider::closest_to_sphere_impl(const SphereCollider& sphere) const {
            ColliderHit result;

            Vec3 A = world_a();
            Vec3 B = world_b();
            double R = effective_radius();
            Vec3 C = sphere.center();
            double sphere_r = sphere.effective_radius();

            // Проекция центра сферы на ось капсулы
            double t = project_to_segment(C, A, B);
            Vec3 closest_on_axis = A + (B - A) * t;

            Vec3 diff = C - closest_on_axis;
            double dist = diff.norm();

            if (dist > 1e-10) {
                result.normal = diff / dist;
            } else {
                result.normal = Vec3(0, 0, 1);
            }

            result.point_on_a = closest_on_axis + result.normal * R;
            result.point_on_b = C - result.normal * sphere_r;
            result.distance = dist - R - sphere_r;

            return result;
        }

        inline ColliderHit CapsuleCollider::closest_to_capsule_impl(const CapsuleCollider& other) const {
            ColliderHit result;

            Vec3 a1 = world_a(), b1 = world_b();
            Vec3 a2 = other.world_a(), b2 = other.world_b();
            double r1 = effective_radius();
            double r2 = other.effective_radius();

            Vec3 p1, p2;
            closest_points_segments(a1, b1, a2, b2, p1, p2);

            Vec3 diff = p2 - p1;
            double dist = diff.norm();

            if (dist > 1e-10) {
                result.normal = diff / dist;
            } else {
                result.normal = Vec3(0, 0, 1);
            }

            result.point_on_a = p1 + result.normal * r1;
            result.point_on_b = p2 - result.normal * r2;
            result.distance = dist - r1 - r2;

            return result;
        }

        namespace detail {
            struct SegmentBoxClosest {
                double parameter;
                Vec3 point_on_box;
            };

            inline SegmentBoxClosest closest_segment_box(const Vec3& start, const Vec3& direction, const Vec3& half) {
                // Between face-plane crossings the same coordinates are clamped,
                // so the squared distance to the box is quadratic in t.
                std::array<double, 8> breaks{0.0, 1.0};
                std::size_t count = 2;
                for (int axis = 0; axis < 3; ++axis) {
                    if (direction[axis] == 0.0)
                        continue;
                    for (double face : {-half[axis], half[axis]}) {
                        const double t = (face - start[axis]) / direction[axis];
                        if (t > 0.0 && t < 1.0)
                            breaks[count++] = t;
                    }
                }
                std::sort(breaks.begin(), breaks.begin() + count);

                SegmentBoxClosest best{0.0, start.clamped(-half, half)};
                double best_distance_squared = (start - best.point_on_box).norm_squared();
                for (std::size_t i = 1; i < count; ++i) {
                    const double low = breaks[i - 1];
                    const double high = breaks[i];
                    const double middle = (low + high) * 0.5;
                    const Vec3 middle_point = start + direction * middle;
                    const Vec3 delta = middle_point - middle_point.clamped(-half, half);
                    double curvature = 0.0;
                    for (int axis = 0; axis < 3; ++axis) {
                        if (delta[axis] != 0.0)
                            curvature += direction[axis] * direction[axis];
                    }
                    const double t = curvature > 0.0
                        ? std::clamp(middle - delta.dot(direction) / curvature, low, high)
                        : middle;
                    const Vec3 point = start + direction * t;
                    const Vec3 box_point = point.clamped(-half, half);
                    const double distance_squared = (point - box_point).norm_squared();
                    if (distance_squared < best_distance_squared) {
                        best = {t, box_point};
                        best_distance_squared = distance_squared;
                    }
                }
                return best;
            }

            struct SegmentBoxExit {
                Vec3 direction;
                double distance;
            };

            inline SegmentBoxExit segment_box_exit(const Vec3& a, const Vec3& b, const Vec3& half) {
                SegmentBoxExit exit{Vec3::unit_x(), std::numeric_limits<double>::infinity()};
                const auto check_axis = [&](const Vec3& axis) {
                    const double support = half.dot(axis.cwise_abs());
                    const double a_projection = a.dot(axis);
                    const double b_projection = b.dot(axis);
                    const auto [low, high] = std::minmax(a_projection, b_projection);
                    const double positive = support - low;
                    const double negative = support + high;
                    if (positive < exit.distance)
                        exit = {axis, positive};
                    if (negative < exit.distance)
                        exit = {-axis, negative};
                    return exit.distance >= 0.0;
                };
                const std::array axes{Vec3::unit_x(), Vec3::unit_y(), Vec3::unit_z()};
                for (const Vec3& axis : axes) {
                    if (!check_axis(axis))
                        return exit;
                }
                // The facets of box minus segment have normals from box faces
                // and from the cross products of the segment with box edges.
                const Vec3 segment = b - a;
                for (const Vec3& axis : axes) {
                    const Vec3 cross = segment.cross(axis);
                    const double length = std::hypot(cross.x, cross.y, cross.z);
                    if (length > 0.0 && !check_axis(cross / length))
                        return exit;
                }
                return exit;
            }
        } // namespace detail

        inline ColliderHit CapsuleCollider::closest_to_box_impl(const BoxCollider& box) const {
            const Pose3 box_pose = box.pose();
            const Vec3 a = box_pose.inverse_transform_point(world_a());
            const Vec3 b = box_pose.inverse_transform_point(world_b());
            const Vec3 direction = b - a;
            const Vec3 half = box.effective_half_size().cwise_abs();
            const double radius = effective_radius();
            const detail::SegmentBoxExit exit = detail::segment_box_exit(a, b, half);

            // Move an intersecting segment to the boundary before finding its
            // witness. Use the same parameter on the original capsule axis.
            const double depth = std::max(exit.distance, 0.0);
            const auto closest = detail::closest_segment_box(a + exit.direction * depth, direction, half);
            const Vec3 axis_point = a + direction * closest.parameter;
            const Vec3 delta = closest.point_on_box - axis_point;
            const double gap = exit.distance < 0.0 ? std::hypot(delta.x, delta.y, delta.z) : 0.0;
            const Vec3 normal = gap > 0.0 ? delta / gap : -exit.direction;
            return {box_pose.transform_point(axis_point + normal * radius),
                    box_pose.transform_point(closest.point_on_box),
                    box_pose.transform_vector(normal),
                    gap - depth - radius};
        }

        // BoxCollider::closest_to_capsule_impl определён здесь
        inline ColliderHit BoxCollider::closest_to_capsule_impl(const CapsuleCollider& capsule) const {
            ColliderHit hit = capsule.closest_to_box_impl(*this);
            std::swap(hit.point_on_a, hit.point_on_b);
            hit.normal = hit.normal * (-1.0);
            return hit;
        }

        // SphereCollider::closest_to_capsule_impl определён здесь
        inline ColliderHit SphereCollider::closest_to_capsule_impl(const CapsuleCollider& capsule) const {
            ColliderHit hit = capsule.closest_to_sphere_impl(*this);
            std::swap(hit.point_on_a, hit.point_on_b);
            hit.normal = hit.normal * (-1.0);
            return hit;
        }

    } // namespace colliders
} // namespace termin
