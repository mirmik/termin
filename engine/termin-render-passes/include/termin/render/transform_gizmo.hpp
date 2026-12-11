#pragma once

#include "termin/render/gizmo.hpp"
#include "tgfx/types.hpp"
#include <termin/entity/entity.hpp>
#include <termin/geom/general_pose3.hpp>
#include <termin/geom/mat44.hpp>
#include <termin/geom/quat.hpp>

#include <functional>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace tgfx {
    class RenderContext2;
}

namespace termin {
    class SolidPrimitiveRenderer;

    enum class EditorSnapSource {
        None = 0,
        VisibleGeometry = 1,
        NavMesh = 2,
        GroundCollision = 3,
    };

    // ============================================================
    // TransformElement
    // ============================================================

    enum class TransformElement {
        TRANSLATE_X = 0,
        TRANSLATE_Y = 1,
        TRANSLATE_Z = 2,
        TRANSLATE_XY = 3,
        TRANSLATE_XZ = 4,
        TRANSLATE_YZ = 5,
        ROTATE_X = 6,
        ROTATE_Y = 7,
        ROTATE_Z = 8,
    };

    // ============================================================
    // TransformGizmoTarget
    // ============================================================

    class TransformGizmoTarget {
    public:
        virtual ~TransformGizmoTarget() = default;

        virtual bool valid() const = 0;
        virtual Vec3 global_position() const = 0;
        virtual Quat global_orientation() const = 0;
        virtual GeneralPose3 local_pose_for_undo() const = 0;
        virtual void set_global_position(const Vec3& position) = 0;
        virtual void set_global_orientation(const Quat& orientation) = 0;

        virtual Entity entity() const {
            return Entity();
        }
        virtual bool supports_transform_undo() const {
            return false;
        }
        virtual bool supports_rotation() const {
            return true;
        }
        virtual bool can_snap() const {
            return false;
        }
        virtual EditorSnapSource preferred_snap_source() const {
            return EditorSnapSource::None;
        }
    };

    class EntityTransformGizmoTarget : public TransformGizmoTarget {
    private:
        Entity _entity;

    public:
        explicit EntityTransformGizmoTarget(Entity entity)
            : _entity(entity) {}

        bool valid() const override {
            return _entity.valid();
        }
        Vec3 global_position() const override {
            return _entity.transform().global_position();
        }
        Quat global_orientation() const override {
            return _entity.transform().global_rotation();
        }
        GeneralPose3 local_pose_for_undo() const override {
            return _entity.transform().local_pose();
        }
        void set_global_position(const Vec3& position) override {
            _entity.transform().set_global_position(position);
        }
        void set_global_orientation(const Quat& orientation) override {
            _entity.transform().set_global_orientation(orientation);
        }
        Entity entity() const override {
            return _entity;
        }
        bool supports_transform_undo() const override {
            return true;
        }
        bool can_snap() const override {
            return true;
        }
        EditorSnapSource preferred_snap_source() const override {
            return EditorSnapSource::VisibleGeometry;
        }
    };

    // ============================================================
    // TransformGizmo
    // ============================================================

    class TERMIN_RENDER_PASSES_API TransformGizmo : public Gizmo {
    public:
        // Callbacks
        std::function<void()> on_transform_changed;
        // Called when drag ends with (old_pose, new_pose) for undo support
        std::function<void(const GeneralPose3&, const GeneralPose3&)> on_drag_end;

        // Configuration
        float size = 1.5f;

    private:
        std::string _orientation_mode = "local"; // "local" or "world"
        std::optional<Quat> _planar_rotation;
        std::uint32_t _enabled_elements = (1u << 9) - 1;

        // Target being edited. EntityTransformGizmoTarget preserves the old behavior.
        std::shared_ptr<TransformGizmoTarget> _target;
        Vec3f _target_position{0.0f, 0.0f, 0.0f};

        // Undo support - pose at drag start
        GeneralPose3 _drag_start_pose;
        Vec3 _drag_start_global_position{0.0, 0.0, 0.0};
        Quat _drag_start_global_orientation{};
        bool _drag_active = false;

        // Screen scale (adjusted based on camera distance)
        float _screen_scale = 1.0f;

        // Hover/active state
        std::optional<TransformElement> _hovered_element;
        std::optional<TransformElement> _active_element;

        // Geometry parameters
        float _arrow_length = 1.0f;
        float _shaft_radius = 0.02f;
        float _head_radius = 0.06f;
        float _head_length_ratio = 0.2f;
        float _ring_major_radius = 0.75f;
        float _ring_minor_radius = 0.02f;
        float _plane_offset = 0.25f;
        float _plane_size = 0.2f;
        float _pick_tolerance = 0.03f;

        // Translation drag state
        std::optional<Vec3f> _drag_start_projection;
        Vec3f _drag_axis{0.0f, 0.0f, 0.0f};
        Vec3f _drag_center{0.0f, 0.0f, 0.0f};

        // Rotation drag state
        Quat _rot_start_quat = Quat::identity();
        Vec3f _rot_vec0{0.0f, 0.0f, 0.0f};
        bool _has_rot_vec0 = false;
        Vec3f _rot_axis{0.0f, 0.0f, 0.0f};

    public:
        TransformGizmo() {
            visible = false;
        }
        ~TransformGizmo() override = default;

        // Target
        Entity target() const;
        void set_target(Entity entity);
        void set_target(std::shared_ptr<TransformGizmoTarget> target);
        void clear_target();
        bool has_target() const {
            return _has_target();
        }
        bool can_snap() const;
        EditorSnapSource preferred_snap_source() const;
        Vec3 snap_reference_position() const;
        Entity snap_target_entity() const;
        bool snap_to(const Vec3& position);

        void set_screen_scale(float scale) {
            _screen_scale = scale;
        }
        const std::string& orientation_mode() const {
            return _orientation_mode;
        }
        void set_orientation_mode(const std::string& mode);
        void set_planar_rotation(std::optional<Quat> rotation) { _planar_rotation = rotation; }
        void set_enabled_elements(std::uint32_t mask) { _enabled_elements = mask; }
        void set_drag_end_handler(std::function<void(const GeneralPose3&, const GeneralPose3&)> handler) {
            on_drag_end = handler;
        }

        // Gizmo interface
        bool uses_solid_renderer() const override {
            return true;
        }

        void draw_solid(SolidPrimitiveRenderer* renderer,
                        tgfx::RenderContext2* ctx2,
                        const Mat44f& view,
                        const Mat44f& proj) override;

        void draw_transparent_solid(SolidPrimitiveRenderer* renderer,
                                    tgfx::RenderContext2* ctx2,
                                    const Mat44f& view,
                                    const Mat44f& proj) override;

        std::vector<GizmoCollider> get_colliders() override;

        void on_hover_enter(int collider_id) override;
        void on_hover_exit(int collider_id) override;
        void on_click(int collider_id, const Vec3f* hit_position) override;
        void on_drag(int collider_id, const Vec3f& position, const Vec3f& delta) override;
        void on_release(int collider_id) override;
        void on_cancel(int collider_id) override;

    private:
        bool _has_target() const;
        void _update_position();
        Vec3f _get_position();
        Vec3f _get_world_axis(const std::string& axis);
        bool _element_enabled(TransformElement element) const;
        Vec3 _constrain_position(const Vec3& position, const Vec3& reference) const;

        SrgbColor _get_color(const std::string& axis, TransformElement element);
        SrgbColor _get_plane_color(const std::string& plane, TransformElement element);

        float _scaled(float value) const {
            return value * size * _screen_scale;
        }

        void _apply_translation(const Vec3f& projected_position);
        void _apply_rotation(TransformElement element, const Vec3f& plane_hit);
        void _reset_drag_state();

        static bool _is_translate_element(TransformElement e);
        static bool _is_plane_element(TransformElement e);
        static bool _is_rotate_element(TransformElement e);
        static std::string _get_axis_for_element(TransformElement e);
    };

} // namespace termin
