#pragma once

#include "box_collider.hpp"
#include "collider_primitive.hpp"
#include <algorithm>
#include <cmath>

namespace termin {
    namespace colliders {

        // Forward declaration
        class CapsuleCollider;

        /**
         * Sphere collider — сфера.
         *
         * Геометрия определяется:
         * - radius: радиус в локальных координатах
         * - transform: позиция и масштаб (rotation игнорируется - сфера симметрична)
         *
         * Эффективный радиус = radius * min(scale.x, scale.y, scale.z)
         */
        class SphereCollider : public ColliderPrimitive {
        public:
            double radius; // Радиус (до применения scale)

            SphereCollider()
                : ColliderPrimitive(),
                  radius(0.5) {}

            SphereCollider(double radius, const GeneralPose3& t = GeneralPose3())
                : ColliderPrimitive(t),
                  radius(radius) {}

            // ==================== Эффективные размеры ====================

            /**
             * Радиус с учётом uniform scale.
             */
            double effective_radius() const {
                return radius * uniform_scale();
            }

            // ==================== Интерфейс Collider ====================

            ColliderType type() const override {
                return ColliderType::Sphere;
            }

            AABB aabb() const override {
                Vec3 c = center();
                double r = effective_radius();
                Vec3 rv(r, r, r);
                return AABB(c - rv, c + rv);
            }

            RayHit closest_to_ray(const Ray3& ray) const override;
            ColliderHit closest_from_primitive(const ColliderPrimitive& first) const override {
                return first.closest_to_sphere_impl(*this);
            }

            std::unique_ptr<ColliderPrimitive> clone_at(const GeneralPose3& pose) const override {
                return std::make_unique<SphereCollider>(radius, pose);
            }

            Vec3 support(const Vec3& direction) const override {
                double len = direction.norm();
                if (len < 1e-12)
                    return center();
                return center() + direction * (effective_radius() / len);
            }

            // Double dispatch implementations
            ColliderHit closest_to_box_impl(const BoxCollider& box) const override;
            ColliderHit closest_to_sphere_impl(const SphereCollider& sphere) const override;
            ColliderHit closest_to_capsule_impl(const CapsuleCollider& capsule) const override;
        };

        // ==================== Реализация методов ====================

        inline RayHit SphereCollider::closest_to_ray(const Ray3& ray) const {
            RayHit result;

            Vec3 C = center();
            double R = effective_radius();
            Vec3 O = ray.origin;
            Vec3 D = ray.direction;

            Vec3 OC = O - C;
            double b = 2.0 * D.dot(OC);
            double c = OC.dot(OC) - R * R;
            double disc = b * b - 4.0 * c;

            // Нет пересечения — вернуть ближайшие точки
            if (disc < 0) {
                double t = (C - O).dot(D);
                if (t < 0)
                    t = 0;

                Vec3 p_ray = ray.point_at(t);
                Vec3 dir_vec = p_ray - C;
                double dist = dir_vec.norm();

                if (dist > 1e-10) {
                    result.point_on_collider = C + dir_vec * (R / dist);
                } else {
                    result.point_on_collider = C + Vec3(R, 0, 0);
                }
                result.point_on_ray = p_ray;
                result.distance = (result.point_on_collider - p_ray).norm();
                return result;
            }

            // Есть пересечения: берём ближайшее t >= 0
            double sqrt_disc = std::sqrt(disc);
            double t1 = (-b - sqrt_disc) * 0.5;
            double t2 = (-b + sqrt_disc) * 0.5;

            double t_hit = -1;
            if (t1 >= 0) {
                t_hit = t1;
            } else if (t2 >= 0) {
                t_hit = t2;
            }

            // Пересечение позади луча
            if (t_hit < 0) {
                double t = (C - O).dot(D);
                if (t < 0)
                    t = 0;

                Vec3 p_ray = ray.point_at(t);
                Vec3 dir_vec = p_ray - C;
                double dist = dir_vec.norm();

                result.point_on_collider = C + dir_vec * (R / dist);
                result.point_on_ray = p_ray;
                result.distance = (result.point_on_collider - p_ray).norm();
                return result;
            }

            // Корректное пересечение
            Vec3 p_ray = ray.point_at(t_hit);
            Vec3 dir_vec = p_ray - C;
            double dist = dir_vec.norm();

            if (dist > 1e-10) {
                result.point_on_collider = C + dir_vec * (R / dist);
            } else {
                result.point_on_collider = p_ray;
            }
            result.point_on_ray = p_ray;
            result.distance = 0.0;
            result.normal = dist > 1e-10 ? dir_vec / dist : Vec3();

            return result;
        }

        inline ColliderHit SphereCollider::closest_to_sphere_impl(const SphereCollider& other) const {
            ColliderHit result;

            Vec3 c_a = center();
            Vec3 c_b = other.center();
            double r_a = effective_radius();
            double r_b = other.effective_radius();

            Vec3 diff = c_b - c_a;
            double dist = diff.norm();
            double sum_r = r_a + r_b;

            if (dist > 1e-10) {
                result.normal = diff / dist;
            } else {
                result.normal = Vec3(0, 0, 1);
            }

            result.point_on_a = c_a + result.normal * r_a;
            result.point_on_b = c_b - result.normal * r_b;
            result.distance = dist - sum_r;

            return result;
        }

        inline ColliderHit SphereCollider::closest_to_box_impl(const BoxCollider& box) const {
            const Vec3 sphere_center = center();
            const double sphere_radius = effective_radius();
            const Pose3 box_pose = box.pose();
            // Work in the box's orthonormal frame so distances include its scale.
            const Vec3 local_center = box_pose.inverse_transform_point(sphere_center);
            const Vec3 half = box.effective_half_size().cwise_abs();
            Vec3 closest = local_center.clamped(-half, half);
            const Vec3 toward_box = closest - local_center;

            Vec3 local_normal;
            double center_gap;
            if (toward_box != Vec3::zero()) {
                center_gap = std::hypot(toward_box.x, toward_box.y, toward_box.z);
                local_normal = toward_box / center_gap;
            } else {
                // The center is inside or on the box. Choose the nearest face
                // and point the normal inward so moving A against it separates.
                const Vec3 face_distance = half - local_center.cwise_abs();
                int axis = 0;
                for (int i = 1; i < 3; ++i) {
                    if (face_distance[i] < face_distance[axis])
                        axis = i;
                }
                const double outward = local_center[axis] < 0.0 ? -1.0 : 1.0;
                closest[axis] = outward * half[axis];
                local_normal[axis] = -outward;
                center_gap = -face_distance[axis];
            }

            const Vec3 normal = box_pose.transform_vector(local_normal);
            return {sphere_center + normal * sphere_radius,
                    box_pose.transform_point(closest),
                    normal,
                    center_gap - sphere_radius};
        }

        // BoxCollider::closest_to_sphere_impl определён здесь, после SphereCollider
        inline ColliderHit BoxCollider::closest_to_sphere_impl(const SphereCollider& sphere) const {
            // Используем симметрию: sphere-box = -(box-sphere)
            ColliderHit hit = sphere.closest_to_box_impl(*this);
            // Меняем местами точки и инвертируем нормаль
            std::swap(hit.point_on_a, hit.point_on_b);
            hit.normal = hit.normal * (-1.0);
            return hit;
        }

    } // namespace colliders
} // namespace termin
