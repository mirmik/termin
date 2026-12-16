#pragma once

#include "core/tc_entity_pool.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <termin/export.hpp>
#include <termin/geom/affine3.hpp>
#include <termin/geom/general_pose3.hpp>

namespace termin {

    class Entity;

    enum class TransformKind : uint8_t {
        Rigid = TC_TRANSFORM_RIGID,
        Similarity = TC_TRANSFORM_SIMILARITY,
        AxisScaled = TC_TRANSFORM_AXIS_SCALED,
        Affine = TC_TRANSFORM_AFFINE,
    };

    // Transform view into entity pool data. Uses an entity handle for safe access.
    struct ENTITY_API GeneralTransform3 {
        tc_entity_handle _h = TC_ENTITY_HANDLE_INVALID;

        GeneralTransform3() = default;
        GeneralTransform3(tc_entity_handle h)
            : _h(h) {}
        GeneralTransform3(tc_entity_pool_handle pool_handle, tc_entity_id id)
            : _h(tc_entity_handle_make(pool_handle, id)) {}
        GeneralTransform3(tc_entity_pool* pool, tc_entity_id id);

        tc_entity_pool* pool_ptr() const;
        bool valid() const;
        explicit operator bool() const {
            return valid();
        }

        GeneralPose3 local_pose() const;
        void set_local_pose(const GeneralPose3& pose);
        Vec3 local_position() const;
        void set_local_position(const Vec3& p);
        Quat local_rotation() const;
        void set_local_rotation(const Quat& q);
        Vec3 local_scale() const;
        void set_local_scale(const Vec3& s);
        Vec3 global_position() const;
        Quat global_rotation() const;
        // Logical world pose. Scale and shear remain available only through the
        // explicit graded transform APIs below.
        Pose3 global_pose() const;
        void set_global_position(const Vec3& p);
        void set_global_orientation(const Quat& q);
        // Updates logical world position/orientation while preserving authored
        // local scale.
        void set_global_pose(const Pose3& pose);
        TransformKind kind() const;
        Basis3d linear_basis() const;
        Affine3d global_affine() const;
        std::optional<Vec3> decomposed_global_scale() const;
        Vec3 basis_axis_lengths() const;
        // Unity-style lossy world scale: lengths of the exact world-basis columns.
        Vec3 lossy_scale() const;
        // Logical world rotation/position paired with lossy_scale().
        GeneralPose3 lossy_global_pose() const;
        std::optional<Pose3> try_rigid_pose() const;
        void relocate(const GeneralPose3& pose);
        void relocate(const Pose3& pose);

        GeneralTransform3 parent() const;
        void set_parent(GeneralTransform3 new_parent);
        // Check a proposed transform without requiring a live entity (e.g. a hidden branch).
        static std::optional<GeneralPose3> try_oriented_pose(const Affine3d& affine,
                                                            const Quat& orientation,
                                                            double tolerance = 1.0e-10);
        bool try_reparent_preserve_world(GeneralTransform3 new_parent, double tolerance = 1.0e-10);
        void unparent();
        size_t children_count() const;
        GeneralTransform3 child_at(size_t index) const;

        Entity entity() const;
        const char* name() const;
        void mark_dirty();

        Vec3 transform_point(const Vec3& p) const;
        Vec3 transform_point_inverse(const Vec3& p) const;
        Vec3 transform_vector(const Vec3& v) const;
        Vec3 transform_vector_inverse(const Vec3& v) const;
        Vec3 transform_normal(const Vec3& n) const;
        Vec3 transform_direction(const Vec3& d) const;
        Vec3 transform_direction_inverse(const Vec3& d) const;
        Vec3 forward(double distance = 1.0) const;
        Vec3 backward(double distance = 1.0) const;
        Vec3 up(double distance = 1.0) const;
        Vec3 down(double distance = 1.0) const;
        Vec3 right(double distance = 1.0) const;
        Vec3 left(double distance = 1.0) const;
        void world_matrix(double* m) const;
        bool try_inverse_world_affine(Affine3d& inverse, double epsilon = 1.0e-12) const;
        void inverse_world_matrix(double* m, double epsilon = 1.0e-12) const;

        tc_entity_handle handle() const {
            return _h;
        }
        tc_entity_pool* pool() const {
            return pool_ptr();
        }
        tc_entity_pool_handle pool_handle() const {
            return _h.pool;
        }
        tc_entity_id id() const {
            return _h.id;
        }
    };

} // namespace termin
