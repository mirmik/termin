#include <termin/render/components_bootstrap.hpp>

#include <termin/camera/camera_component.hpp>
#include <termin/camera/orbit_camera_controller.hpp>
#include <termin/lighting/light_component.hpp>
#include <termin/lighting/light_probe_volume.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/sprite_animator_2d.hpp>
#include <termin/render/sprite_renderer_2d.hpp>
#include <termin/render/tile_map_renderer_2d.hpp>

namespace termin {

    void register_builtin_render_component_types() {
        CameraComponent::register_type();
        OrbitCameraController::register_type();
        LightComponent::register_type();
        LightProbeVolume::register_type();
        MeshRenderer::register_type();
        SpriteRenderer2D::register_type();
        TileMapRenderer2D::register_type();
        SpriteAnimator2D::register_type();
    }

    void register_builtin_render_component_pass_types() {}

} // namespace termin
