// editor_interaction_system.hpp - Singleton editor interaction coordinator
// Owns selection state and the retained editor overlay. Receives events from
// EditorViewportInputManager.
#pragma once

#include "core/tc_scene.h"
#include "render/tc_display.h"
#include "render/tc_viewport.h"
#include "termin/editor/camera_frustum_debug_gizmo.hpp"
#include "termin/editor/editor_overlay_scene3d.hpp"
#include "termin/editor/selection_manager.hpp"
#include "termin/render/transform_gizmo.hpp"
#include "termin/editor/editor_snap.hpp"
#include "termin/input/input_events.hpp"
#include <termin/camera/screen_ray.hpp>
#include <termin/geom/affine3.hpp>
#include <termin/geom/general_pose3.hpp>
#include <termin/geom/ray3.hpp>
#include <termin/geom/vec2.hpp>
#include <termin/geom/vec3.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

struct tc_mesh_hit;
struct tc_mesh_ray;

namespace termin {

    struct EditorInteractionSystemTestAccess;

    struct SurfacePickResult {
        Entity entity;
        bool has_world_point = false;
        Vec3 world_point{0.0, 0.0, 0.0};
        float depth = 1.0f;
        double view_depth = 0.0;
        double reproject_screen_error = 0.0;
        double reproject_depth_error = 0.0;
        bool has_mesh_hit = false;
        Vec3 mesh_point{0.0, 0.0, 0.0};
        Vec3 mesh_normal{0.0, 0.0, 0.0};
        uint32_t mesh_triangle_index = 0;
        Vec3i mesh_indices{0, 0, 0};
    };

    struct EditorEntityClickEvent {
        Entity entity;
        Vec2f screen{0.0f, 0.0f};
        SurfacePickResult surface;
    };

    struct ViewportPointerEvent {
        std::string phase;
        Vec2f screen{0.0f, 0.0f};
        Vec2f delta{0.0f, 0.0f};
        int button = -1;
        int action = -1;
        int mods = 0;
    };

    class EditorInteractionSystem {
        friend struct EditorInteractionSystemTestAccess;

    public:
        // Shared state
        SelectionManager selection;

        EditorOverlayScene3D& overlay_scene() noexcept {
            return _overlay_scene;
        }
        const EditorOverlayScene3D& overlay_scene() const noexcept {
            return _overlay_scene;
        }

    private:
        enum class PointerSequenceOwner {
            None,
            Overlay,
            ViewportHandler,
            Picking,
        };

        EditorOverlayScene3D _overlay_scene;
        PointerSequenceOwner _pointer_sequence_owner = PointerSequenceOwner::None;
        std::optional<int> _pointer_sequence_button;
        // Cancellation ends logical ownership immediately, while the matching
        // physical Up still has to be contained. Keep its initiating button so
        // an unrelated chord release cannot end suppression.
        std::unordered_set<int> _cancelled_pointer_buttons;
        Vec2f _last_pointer_screen{0.0f, 0.0f};
        int _last_pointer_mods = 0;
        // A gizmo-target transition may be reentered by an overlay callback.
        // The newest transition owns the retained visuals; older callers stop
        // when their revision no longer matches.
        std::uint64_t _overlay_transition_revision = 0;
        TransformGizmo _transform_gizmo;
        std::optional<Pose3> _work_plane;
        visual::VisualItem3DHandle _transform_gizmo_visual = tc_visual_item3d_handle_invalid();
        std::vector<visual::VisualItem3DHandle> _component_visual_items;

        // Click/drag detection
        float _press_x = 0.0f;
        float _press_y = 0.0f;
        bool _has_press = false;
        float _click_threshold = 5.0f;

        // Pending events (processed after render when ID buffer is ready)
        struct PendingEvent {
            Vec2f screen{0.0f, 0.0f};
            tc_viewport_handle vp = TC_VIEWPORT_HANDLE_INVALID;
            tc_display_handle display = TC_DISPLAY_HANDLE_INVALID;
            bool valid = false;
        };
        PendingEvent _pending_press;
        PendingEvent _pending_release;
        PendingEvent _pending_hover;

        struct PendingEntityPick {
            PendingEvent event;
            Vec2i fbo{0, 0};
            uint64_t color_request = 0;
            bool valid = false;
        };
        struct PendingSurfacePick {
            PendingEvent event;
            Vec2i fbo{0, 0};
            uint64_t color_request = 0;
            uint64_t depth_request = 0;
            bool color_ready = false;
            bool depth_ready = false;
            float color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            float depth = 1.0f;
            bool valid = false;
        };
        PendingEntityPick _async_hover_pick;
        PendingSurfacePick _async_release_pick;

        bool _camera_frustums_visible = false;
        tc_scene_handle _camera_frustum_scene = TC_SCENE_HANDLE_INVALID;
        int _camera_frustum_view_width = 0;
        int _camera_frustum_view_height = 0;

    public:
        // Callbacks to Python
        std::function<void()> on_request_update;
        std::function<void(const GeneralPose3&, const GeneralPose3&)> on_transform_end;
        std::function<void(const KeyEvent&)> on_key;
        std::function<bool(const EditorEntityClickEvent&)> on_entity_click;
        std::function<bool(const ViewportPointerEvent&)> on_viewport_pointer_event;

    public:
        EditorInteractionSystem();
        ~EditorInteractionSystem();

        // Singleton for editor input/picking coordination inside the app native
        // module.
        static EditorInteractionSystem* instance();
        static void set_instance(EditorInteractionSystem* inst);
        void clear_callbacks();

        // Transform gizmo access
        TransformGizmo* transform_gizmo() {
            return &_transform_gizmo;
        }
        void set_gizmo_target(Entity entity);
        void set_work_plane(std::optional<Pose3> work_plane);
        void set_camera_frustums_visible(bool visible);
        bool camera_frustums_visible() const {
            return _camera_frustums_visible;
        }
        void set_camera_frustum_render_context(tc_scene_handle scene, int width, int height);
        tc_scene_handle camera_frustum_scene() const {
            return _camera_frustum_scene;
        }
        double camera_frustum_aspect_override() const;

        // Picking (reads from ID buffer)
        Entity pick_entity_at(Vec2f screen, tc_viewport_handle viewport, tc_display_handle display);
        SurfacePickResult pick_surface_at(Vec2f screen, tc_viewport_handle viewport, tc_display_handle display);

        // Post-render processing - call once per frame after rendering
        void after_render();
        void render_overlays(ImmediateRenderer* renderer,
                             tgfx::RenderContext2* render_context,
                             const Mat44f& view,
                             const Mat44f& projection);
        bool
        handle_key_event(const KeyEvent& event, Vec2f cursor, tc_viewport_handle viewport, tc_display_handle display);

        // Called by EditorViewportInputManager instances
        bool on_mouse_button(int button,
                             int action,
                             int mods,
                             uint32_t click_count,
                             float x,
                             float y,
                             tc_viewport_handle vp,
                             tc_display_handle display);
        bool on_mouse_move(float x, float y, float dx, float dy, tc_viewport_handle vp, tc_display_handle display);
        void on_focus_lost();

    private:
        void _process_pending_press();
        void _process_pending_release();
        void _process_pending_hover();
        bool _dispatch_entity_click(Vec2f screen, const SurfacePickResult& pick);
        bool _dispatch_viewport_pointer(const ViewportPointerEvent& event, bool* callback_failed = nullptr);
        bool
        _route_overlay_pointer(visual::PointerEventKind3D kind, Vec2f screen, int button, tc_viewport_handle viewport);
        bool _start_async_entity_pick(Vec2f screen, tc_viewport_handle vp, tc_display_handle display);
        bool _start_async_surface_pick(Vec2f screen, tc_viewport_handle vp, tc_display_handle display);
        void _poll_async_hover_pick();
        void _poll_async_release_pick();
        void _handle_double_click(Vec2f screen, tc_viewport_handle vp, tc_display_handle display);
        void _rebuild_component_visual_gizmos(Entity entity);
        void _clear_component_visual_gizmos();
        void _destroy_transform_gizmo_visual();
        void _cancel_overlay_pointer_state(bool quarantine_active_sequence, const char* context);
        void _cancel_pointer_sequence(bool quarantine_active_sequence, const char* context);
        bool _route_owned_pointer_button(PointerSequenceOwner owner,
                                         visual::PointerEventKind3D overlay_kind,
                                         const ViewportPointerEvent& event,
                                         tc_viewport_handle viewport,
                                         tc_display_handle display);
        bool _snap_transform_gizmo_target(Vec2f cursor, tc_viewport_handle viewport, tc_display_handle display);

        bool _window_to_fbo_coords(Vec2f screen, tc_viewport_handle vp, tc_display_handle display, Vec2i& fbo);
        Entity _entity_from_pick_color(const float color[4], tc_viewport_handle viewport);
        SurfacePickResult
        _surface_from_pick_color_depth(const float color[4], float depth, Vec2i fbo, tc_viewport_handle viewport);
        static bool _try_populate_surface_projection(SurfacePickResult& result,
                                                     const Mat44& projection,
                                                     const Mat44& view,
                                                     const Vec2& pixel_center,
                                                     double depth,
                                                     const Rect2& framebuffer_rect,
                                                     ScreenRayError* error);
        static bool _try_build_surface_mesh_ray(const Ray3& world_ray,
                                                const Affine3d& entity_affine,
                                                const Mat44f& mesh_offset,
                                                tc_mesh_ray& ray);
        static bool _try_apply_surface_mesh_hit(SurfacePickResult& result,
                                                const tc_mesh_hit& hit,
                                                const Mat44f& mesh_offset,
                                                const Affine3d& entity_affine);

        // Get ray from screen coordinates
        std::optional<Ray3> _screen_to_ray(Vec2f screen, tc_viewport_handle vp);

        void _request_update();
    };

} // namespace termin
