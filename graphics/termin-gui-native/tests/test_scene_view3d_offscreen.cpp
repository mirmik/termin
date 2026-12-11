#include <termin/gui_native/offscreen_composition.hpp>
#include <termin/gui_native/scene_view3d.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include <termin/camera/orbit_camera.hpp>
#include <termin_visual_scene/items/static_mesh_item3d.hpp>
#include <termin_visual_scene/tc_visual_annotation3d.h>
#include <tgfx2/device_factory.hpp>

namespace {

    termin::OrbitCamera preview_camera() {
        return {};
    }

    termin::Vec3 preview_normal() {
        const termin::OrbitCamera camera = preview_camera();
        return (camera.eye() - camera.target).normalized();
    }

    termin::Vec3f to_float(const termin::Vec3& value) {
        return {static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z)};
    }

    std::shared_ptr<termin::Mesh3> textured_quad() {
        const termin::OrbitCamera camera = preview_camera();
        const termin::Vec3 forward = (camera.target - camera.eye()).normalized();
        const termin::Vec3 right = forward.cross(termin::Vec3::unit_z()).normalized();
        const termin::Vec3 up = right.cross(forward);
        constexpr double half_extent = 1.6;
        auto mesh = std::make_shared<termin::Mesh3>(
            std::vector<termin::Vec3f>{to_float(camera.target - right * half_extent - up * half_extent),
                                       to_float(camera.target + right * half_extent - up * half_extent),
                                       to_float(camera.target + right * half_extent + up * half_extent),
                                       to_float(camera.target - right * half_extent + up * half_extent)},
            std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3},
            "scene-view3d-textured-quad");
        mesh->uvs = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        return mesh;
    }

    std::shared_ptr<termin::visual::BaseColorTextureData3D> two_color_texture(bool swapped = false) {
        auto texture = std::make_shared<termin::visual::BaseColorTextureData3D>();
        texture->width = 2;
        texture->height = 1;
        texture->rgba8 = swapped ? std::vector<std::uint8_t>{0, 255, 0, 255, 255, 0, 0, 255}
                                 : std::vector<std::uint8_t>{255, 0, 0, 255, 0, 255, 0, 255};
        return texture;
    }

    tgfx::BackendType backend() {
        if (tgfx::backend_is_compiled(tgfx::BackendType::Vulkan))
            return tgfx::BackendType::Vulkan;
        if (tgfx::backend_is_compiled(tgfx::BackendType::D3D11))
            return tgfx::BackendType::D3D11;
        return tgfx::BackendType::Null;
    }

} // namespace

int main() {
    const tgfx::BackendType selected = backend();
    if (selected == tgfx::BackendType::Null) {
        std::printf("SceneView3D offscreen test skipped: no supported backend\n");
        return 77;
    }

    const tc_visual_scene3d_handle scene_handle = tc_visual_scene3d_create();
    termin::visual::TcVisualScene3D scene{scene_handle};
    auto static_mesh = std::make_unique<termin::visual::StaticMeshItem3D>(textured_quad());
    auto* static_mesh_ptr = static_mesh.get();
    static_mesh_ptr->set_base_color_texture(two_color_texture());
    const auto item = scene.adopt(std::move(static_mesh));
    if (!item) {
        std::fprintf(stderr, "failed to create SceneView3D smoke item\n");
        return 1;
    }

    int actions = 0;
    {
        termin::gui_native::OffscreenGuiCompositionConfig config;
        config.width = 64;
        config.height = 64;
        config.backend = selected;
        config.continuous_rendering = false;
        config.renderer.font_path = TERMIN_GUI_NATIVE_TEST_FONT;
        config.shader_compiler_path = TERMIN_GUI_NATIVE_TEST_SHADERC;
        termin::gui_native::OffscreenGuiComposition composition(std::move(config));

        auto* view = new termin::gui_native::SceneView3D(scene);
        composition.document().adopt(view);
        composition.document().add_root(*view);
        termin::OrbitCamera camera = preview_camera();
        int provider_calls = 0;
        view->set_camera_provider([&camera, &provider_calls](termin::gui_native::ViewportSurfaceSize size)
                                      -> std::optional<termin::gui_native::SceneView3DCamera> {
            ++provider_calls;
            if (size != termin::gui_native::ViewportSurfaceSize{64, 64})
                return std::nullopt;
            return termin::gui_native::SceneView3DCamera{
                camera.view_matrix().to_tc_mat44(), camera.projection_matrix(1.0).to_tc_mat44(), camera.eye()};
        });
        view->interaction().set_action_handler(*item, [&](const termin::visual::ActionEvent3D& action) {
            if (action.part == 1)
                ++actions;
        });

        if (!composition.render_frame() || provider_calls == 0 || view->texture_id() == 0 ||
            view->framebuffer_size() != termin::gui_native::ViewportSurfaceSize{64, 64}) {
            std::fprintf(stderr, "SceneView3D did not publish its offscreen framebuffer\n");
            return 1;
        }
        const std::vector<float> pixels = composition.read_frame_rgba_float();
        float brightest = 0.0f;
        for (size_t index = 0; index + 3 < pixels.size(); index += 4) {
            brightest = std::max(brightest, std::max({pixels[index], pixels[index + 1], pixels[index + 2]}));
        }
        if (brightest < 0.3f) {
            std::fprintf(stderr, "SceneView3D triangle was not visible in headless readback\n");
            return 1;
        }
        const auto pixel = [&](int x, int y, int channel) {
            return pixels[(static_cast<std::size_t>(y) * 64 + x) * 4 + channel];
        };
        if (pixel(16, 32, 0) <= pixel(16, 32, 1) + 0.2f || pixel(48, 32, 1) <= pixel(48, 32, 0) + 0.2f) {
            std::fprintf(stderr, "SceneView3D base-color texture was not spatially distinguishable\n");
            return 1;
        }

        static_mesh_ptr->set_base_color_texture(two_color_texture(true));
        view->invalidate_scene();
        if (!composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not render a replacement base-color texture\n");
            return 1;
        }
        const std::vector<float> replaced = composition.read_frame_rgba_float();
        const auto replaced_pixel = [&](int x, int y, int channel) {
            return replaced[(static_cast<std::size_t>(y) * 64 + x) * 4 + channel];
        };
        if (replaced_pixel(16, 32, 1) <= replaced_pixel(16, 32, 0) + 0.2f ||
            replaced_pixel(48, 32, 0) <= replaced_pixel(48, 32, 1) + 0.2f) {
            std::fprintf(stderr, "SceneView3D retained a stale base-color texture after replacement\n");
            return 1;
        }

        view->set_shading_mode(termin::gui_native::SceneView3DShadingMode::Smooth);
        if (!composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not render a smooth textured static mesh\n");
            return 1;
        }
        view->set_shading_mode(termin::gui_native::SceneView3DShadingMode::Flat);

        static_mesh_ptr->clear_base_color_texture();
        static_mesh_ptr->set_tint({0.34f, 0.72f, 0.95f, 1.0f});
        const termin::Vec3f light_direction = to_float(preview_normal());
        static_mesh_ptr->set_flat_lighting(light_direction, 0.28f, 0.72f);
        view->invalidate_scene();
        if (!composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not render a flat-lit static mesh\n");
            return 1;
        }
        const std::vector<float> lit = composition.read_frame_rgba_float();
        const float lit_blue = lit[(static_cast<std::size_t>(32) * 64 + 32) * 4 + 2];

        static_mesh_ptr->set_flat_lighting(light_direction * -1.0f, 0.28f, 0.72f);
        view->invalidate_scene();
        if (!composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not update flat-light direction\n");
            return 1;
        }
        const std::vector<float> shadowed = composition.read_frame_rgba_float();
        const float shadowed_blue = shadowed[(static_cast<std::size_t>(32) * 64 + 32) * 4 + 2];
        if (lit_blue <= shadowed_blue + 0.3f) {
            std::fprintf(stderr, "SceneView3D flat lighting did not distinguish lit and shadowed faces\n");
            return 1;
        }

        static_mesh_ptr->set_flat_lighting(light_direction, 0.28f, 0.72f);
        view->set_shading_mode(termin::gui_native::SceneView3DShadingMode::Smooth);
        if (view->shading_mode() != termin::gui_native::SceneView3DShadingMode::Smooth || !composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not render a smooth-lit static mesh\n");
            return 1;
        }
        const std::vector<float> smooth = composition.read_frame_rgba_float();
        const float smooth_blue = smooth[(static_cast<std::size_t>(32) * 64 + 32) * 4 + 2];
        if (smooth_blue <= shadowed_blue + 0.3f) {
            std::fprintf(stderr, "SceneView3D generated smooth normals did not light the mesh\n");
            return 1;
        }

        view->set_wireframe_enabled(true);
        if (!view->wireframe_enabled() || !composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not render wireframe mode\n");
            return 1;
        }
        const std::vector<float> wireframe = composition.read_frame_rgba_float();
        const float wireframe_interior = wireframe[(static_cast<std::size_t>(32) * 64 + 16) * 4 + 2];
        if (wireframe_interior >= 0.2f) {
            std::fprintf(stderr, "SceneView3D wireframe mode filled a triangle interior\n");
            return 1;
        }
        view->set_wireframe_enabled(false);
        view->set_shading_mode(termin::gui_native::SceneView3DShadingMode::Flat);

        composition.push_pointer(tc_ui_pointer_event{TC_UI_POINTER_DOWN, 32.0f, 32.0f, 0, 1, 0});
        composition.push_pointer(tc_ui_pointer_event{TC_UI_POINTER_UP, 32.0f, 32.0f, 0, 1, 0});
        if (composition.pump_input() != 2 || actions != 1) {
            std::fprintf(stderr, "SceneView3D did not route the headless click to its item\n");
            return 1;
        }
        const tc_visual_item3d_handle marker = tc_visual_annotation_item3d_create(scene_handle);
        const tc_visual_annotation3d disc{.kind = TC_VISUAL_ANNOTATION_DISC,
                                          .rgba = 0xff00ffff,
                                          .points = {{static_cast<float>(camera.target.x),
                                                      static_cast<float>(camera.target.y),
                                                      static_cast<float>(camera.target.z)}},
                                          .radius_dip = 6.0f};
        const char text[] = "P1";
        const tc_visual_annotation_text3d label{
            .anchor = {disc.points[0][0], disc.points[0][1], disc.points[0][2]},
            .rgba = 0x00ff00ff,
            .font_size_dip = 12.0f,
            .offset_dip = {8.0f, -6.0f},
            .before_shape = 1,
            .utf8_length = sizeof(text) - 1,
        };
        if (!tc_visual_annotation_item3d_set_with_text(scene_handle, marker, &disc, 1, &label, 1, text, sizeof(text) - 1))
            return 1;
        for (const double distance : {5.0, 30.0}) {
            camera.distance = distance;
            view->invalidate_scene();
            if (!composition.render_frame())
                return 1;
            const auto marked = composition.read_frame_rgba_float();
            const auto magenta = [&](int x, int y) {
                const auto index = (static_cast<std::size_t>(y) * 64 + x) * 4;
                return marked[index] > 0.75f && marked[index + 1] < 0.25f && marked[index + 2] > 0.75f;
            };
            if (!magenta(32, 32) || !magenta(36, 32) || magenta(40, 32)) {
                std::fprintf(
                    stderr, "SceneView3D disc has incorrect position, color or radius at distance %g\n", distance);
                return 1;
            }
            int green_pixels = 0;
            for (int y = 12; y <= 26; ++y) {
                for (int x = 40; x < 60; ++x) {
                    const auto index = (static_cast<std::size_t>(y) * 64 + x) * 4;
                    if (marked[index] < 0.25f && marked[index + 1] > 0.6f && marked[index + 2] < 0.25f)
                        ++green_pixels;
                }
            }
            if (green_pixels < 8) {
                std::fprintf(stderr, "SceneView3D label is missing at distance %g\n", distance);
                return 1;
            }
        }
        if (!scene.destroy(*item)) {
            std::fprintf(stderr, "failed to destroy SceneView3D textured item\n");
            return 1;
        }
        view->invalidate_scene();
        if (!composition.render_frame()) {
            std::fprintf(stderr, "SceneView3D did not release a destroyed textured item\n");
            return 1;
        }
        composition.close();
    }
    tc_visual_scene3d_destroy(scene_handle);
    return EXIT_SUCCESS;
}
