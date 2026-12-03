#include <termin/render/world2d_quad_geometry.hpp>

#include <algorithm>

namespace termin {
    std::array<Vec3, 4> world2d_quad_corners(const World2DQuadRect& local_rect, const Mat44& model) {
        // On the XZ plane, this winding has normal -Y.
        return {
            model.transform_point({local_rect.min_x, 0.0, local_rect.min_z}),
            model.transform_point({local_rect.min_x, 0.0, local_rect.max_z}),
            model.transform_point({local_rect.max_x, 0.0, local_rect.max_z}),
            model.transform_point({local_rect.max_x, 0.0, local_rect.min_z}),
        };
    }

    AABB world2d_quad_bounds(const World2DQuadRect& local_rect, const Mat44& model) {
        const auto corners = world2d_quad_corners(local_rect, model);
        return AABB::from_points(corners.data(), corners.size());
    }

    bool world2d_quad_outside_frustum(const World2DQuadRect& rect, const Mat44f& model_view_projection) {
        const auto min_x = static_cast<float>(rect.min_x);
        const auto min_z = static_cast<float>(rect.min_z);
        const auto max_x = static_cast<float>(rect.max_x);
        const auto max_z = static_cast<float>(rect.max_z);
        const std::array<Vec4f, 4> corners{{
            model_view_projection.transform_homogeneous({min_x, 0.0f, min_z, 1.0f}),
            model_view_projection.transform_homogeneous({min_x, 0.0f, max_z, 1.0f}),
            model_view_projection.transform_homogeneous({max_x, 0.0f, max_z, 1.0f}),
            model_view_projection.transform_homogeneous({max_x, 0.0f, min_z, 1.0f}),
        }};
        const auto all = [&corners](auto outside_plane) {
            return std::all_of(corners.begin(), corners.end(), outside_plane);
        };
        return all([](const Vec4f& p) { return p.x < -p.w; }) ||
               all([](const Vec4f& p) { return p.x > p.w; }) ||
               all([](const Vec4f& p) { return p.y < -p.w; }) ||
               all([](const Vec4f& p) { return p.y > p.w; }) ||
               all([](const Vec4f& p) { return p.z < 0.0f; }) ||
               all([](const Vec4f& p) { return p.z > p.w; });
    }

    bool ray_intersects_world2d_quad(const Ray3& ray,
                                     const World2DQuadRect& local_rect,
                                     const Mat44& model,
                                     double* out_ray_parameter) {
        const auto corners = world2d_quad_corners(local_rect, model);
        RayTriangleHit first;
        RayTriangleHit second;
        const bool hit_first = try_intersect_ray_triangle(ray, corners[0], corners[1], corners[2], first);
        const bool hit_second = try_intersect_ray_triangle(ray, corners[0], corners[2], corners[3], second);
        if (!hit_first && !hit_second) {
            return false;
        }
        if (out_ray_parameter) {
            *out_ray_parameter = hit_first && hit_second ? std::min(first.ray_parameter, second.ray_parameter)
                                                         : (hit_first ? first.ray_parameter : second.ray_parameter);
        }
        return true;
    }

} // namespace termin
