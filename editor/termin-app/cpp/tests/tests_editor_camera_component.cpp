#include "guard_main.h"
#include "termin/editor/editor_camera_component.hpp"
#include <termin/camera/orbit_camera_controller.hpp>
#include <core/tc_camera_capability.h>
#include <render/tc_render_target.h>
#include <render/tc_viewport.h>
#include <array>
#include <cmath>

using termin::CameraComponent;
using termin::CameraProjection;
using termin::EditorCameraComponent;
using termin::Mat44;

namespace {
    void register_editor_camera() {
        static const bool registered = [] { EditorCameraComponent::register_type(); return true; }();
        (void)registered;
    }

    void check_focus_plane(const Mat44& actual, const Mat44& expected, double distance) {
        const double point[4] = {1.3, distance, -0.7, 1.0};
        double a[4] = {}, b[4] = {};
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                a[row] += actual(col, row) * point[col];
                b[row] += expected(col, row) * point[col];
            }
        }
        CHECK(std::abs(a[0] / a[3] - b[0] / b[3]) < 1e-10);
        CHECK(std::abs(a[1] / a[3] - b[1] / b[3]) < 1e-10);
    }
}

TEST_CASE("Editor camera projection lerp fixes target plane at every aspect and FOV mode") {
    register_editor_camera();
    for (auto mode : {termin::FovMode::FixHorizontal, termin::FovMode::FixVertical, termin::FovMode::FixBoth}) {
        EditorCameraComponent camera;
        CameraComponent reference;
        camera.fov_mode = reference.fov_mode = mode;
        camera.aspect = 1.7;
        int requests = 0;
        camera.request_render_callback = [&] { ++requests; };
        camera.enter_axis_view(12.0);
        for (int step = 0; step < 6; ++step) {
            for (double aspect : {0.5, 1.7, 2.5}) {
                check_focus_plane(camera.compute_projection_matrix(aspect),
                                  reference.compute_projection_matrix(aspect), 12.0);
            }
            camera.update(0.05f);
        }
        CHECK(!camera.transitioning());
        CHECK(camera.axis_view());
        CHECK(camera.get_projection_matrix()(1, 3) == 0.0);
        const int finished_requests = requests;
        camera.update(1.0f);
        CHECK(requests == finished_requests);
        CHECK(requests > 1);
    }
}

TEST_CASE("Editor camera interrupted projection reversal is continuous and restores perspective") {
    register_editor_camera();
    EditorCameraComponent camera;
    const Mat44 original = camera.get_projection_matrix();
    camera.enter_axis_view(9.0);
    camera.update(0.08f);
    const Mat44 before = camera.get_projection_matrix();
    camera.leave_axis_view();
    const Mat44 after = camera.get_projection_matrix();
    for (int i = 0; i < 16; ++i) CHECK(before.data[i] == after.data[i]);
    camera.update(1.0f);
    const Mat44 restored = camera.get_projection_matrix();
    for (int i = 0; i < 16; ++i) CHECK(original.data[i] == restored.data[i]);
    CHECK(!camera.axis_view());
    CHECK(!camera.transitioning());
}

TEST_CASE("Editor camera explicit projection overrides axis transition and preserves original ortho mode") {
    register_editor_camera();
    EditorCameraComponent camera;
    camera.enter_axis_view(9.0);
    CameraComponent& base = camera;
    base.set_projection_type_str("orthographic");
    CHECK(!camera.transitioning());
    CHECK(!camera.axis_view());
    camera.enter_axis_view(9.0);
    camera.leave_axis_view();
    CHECK(camera.projection_type == CameraProjection::Orthographic);
}

TEST_CASE("Editor camera axis zoom transfers to orbit radius when rotation resumes") {
    register_editor_camera();
    auto entity = termin::Entity::create(termin::Entity::standalone_pool_handle(), "editor-camera");
    auto* camera = new EditorCameraComponent();
    auto* orbit = new termin::OrbitCameraController();
    entity.add_component(camera);
    entity.add_component(orbit);
    orbit->radius = 10.0;
    orbit->_update_pose();
    camera->enter_axis_view(10.0);
    camera->finish_projection_transition();
    camera->ortho_size *= 0.5;
    orbit->orbit(10.0, 0.0);
    camera->update(0.01f);
    CHECK(!camera->axis_view());
    CHECK(std::abs(orbit->radius - 5.0) < 1e-10);
    camera->update(1.0f);
    CHECK(!camera->transitioning());
    tc_entity_free(entity.handle());
}

TEST_CASE("Editor camera axis restoration preserves fly roll with and without zoom") {
    register_editor_camera();
    for (double zoom : {1.0, 0.5}) {
        auto entity = termin::Entity::create(termin::Entity::standalone_pool_handle(), "editor-fly-camera");
        auto* camera = new EditorCameraComponent();
        auto* orbit = new termin::OrbitCameraController();
        entity.add_component(camera);
        entity.add_component(orbit);
        orbit->horizon_lock = false;
        orbit->radius = 10.0;
        orbit->_update_pose();
        camera->enter_axis_view(10.0);
        camera->finish_projection_transition();
        camera->ortho_size *= zoom;
        orbit->fly_rotate(0.0, 0.0, 15.0);
        const auto before = entity.transform().global_rotation();
        const auto target_before = orbit->target();
        camera->update(0.01f);
        const auto after = entity.transform().global_rotation();
        CHECK(std::abs(before.x - after.x) < 1e-12);
        CHECK(std::abs(before.y - after.y) < 1e-12);
        CHECK(std::abs(before.z - after.z) < 1e-12);
        CHECK(std::abs(before.w - after.w) < 1e-12);
        CHECK((target_before - orbit->target()).norm() < 1e-10);
        CHECK(!camera->axis_view());
        tc_entity_free(entity.handle());
    }
}

TEST_CASE("Editor camera capability and picking use interpolated projection") {
    register_editor_camera();
    auto entity = termin::Entity::create(termin::Entity::standalone_pool_handle(), "editor-picking-camera");
    auto* camera = new EditorCameraComponent();
    entity.add_component(camera);
    const auto* capability = tc_camera_capability_get(camera->c_component());
    REQUIRE(capability != nullptr);
    const termin::Vec3 point{1.3, 10.0, -0.7};
    const termin::Rect2 viewport{0.0, 0.0, 800.0, 600.0};
    const auto original_screen = camera->try_project_world_point(point, viewport);
    REQUIRE(original_screen.has_value());
    camera->enter_axis_view(10.0);
    for (int step = 0; step < 5; ++step) {
        tc_camera_data data{};
        REQUIRE(capability->vtable->get_camera_data(camera->c_component(), 4.0 / 3.0, &data));
        const auto expected = camera->compute_projection_matrix(4.0 / 3.0);
        for (int i = 0; i < 16; ++i) CHECK(data.projection[i] == expected.data[i]);
        const auto ray = camera->try_screen_point_to_ray(original_screen->screen, viewport);
        REQUIRE(ray.has_value());
        termin::Vec3 hit;
        REQUIRE(termin::try_intersect_ray_plane(*ray, point, termin::Vec3::unit_y(), hit, true));
        CHECK((hit - point).norm() < 1e-8);
        camera->update(0.05f);
    }
    tc_entity_free(entity.handle());
}

TEST_CASE("Editor camera work plane uses arbitrary pose and preserves it while panning and zooming") {
    register_editor_camera();
    auto entity = termin::Entity::create(termin::Entity::standalone_pool_handle(), "planar-camera");
    auto* camera = new EditorCameraComponent();
    auto* orbit = new termin::OrbitCameraController();
    entity.add_component(camera);
    entity.add_component(orbit);
    orbit->radius = 10.0;
    orbit->_update_pose();

    const auto rotation = termin::Quat::from_axis_angle(termin::Vec3::unit_x(), -0.8) *
                          termin::Quat::from_axis_angle(termin::Vec3::unit_y(), 0.3);
    const termin::Pose3 plane{rotation, {4.0, 2.0, -3.0}};
    const auto normal = rotation.rotate(termin::Vec3::unit_y());
    REQUIRE(camera->set_work_plane(plane));
    CHECK(camera->projection_type == CameraProjection::Orthographic);
    CHECK(std::abs((orbit->target() - plane.lin).dot(normal)) < 1e-10);

    const auto previous_target = orbit->target();
    const double previous_zoom = camera->ortho_size;
    orbit->translate_target({1.0, 2.0});
    orbit->zoom(-1.0);
    orbit->orbit(20.0, 10.0);
    orbit->fly_rotate(30.0, 20.0, 10.0);
    CHECK(camera->ortho_size < previous_zoom);
    CHECK((orbit->target() - previous_target - rotation.rotate({1.0, 0.0, 2.0})).norm() < 1e-10);
    const auto camera_rotation = entity.transform().global_rotation();
    CHECK((camera_rotation.rotate(termin::Vec3::unit_x()) - rotation.rotate(termin::Vec3::unit_x())).norm() < 1e-10);

    const termin::Vec3 point = orbit->target() + rotation.rotate({0.1, 0.0, 0.3});
    for (const auto viewport : {termin::Rect2{20, 40, 800, 600}, termin::Rect2{5, 15, 320, 640}}) {
        const auto projected = camera->try_project_world_point(point, viewport);
        REQUIRE(projected.has_value());
        const auto ray = camera->try_screen_point_to_ray(projected->screen, viewport);
        REQUIRE(ray.has_value());
        termin::Vec3 hit;
        REQUIRE(termin::try_intersect_ray_plane(*ray, plane.lin, normal, hit, true));
        CHECK((point - hit).norm() < 1e-8);
    }

    camera->clear_work_plane();
    camera->finish_projection_transition();
    CHECK(!camera->work_plane());
    CHECK(camera->projection_type == CameraProjection::Perspective);
    orbit->orbit(20.0, 0.0);
    CHECK((entity.transform().global_rotation().rotate(termin::Vec3::unit_x()) -
           rotation.rotate(termin::Vec3::unit_x())).norm() > 0.1);
    tc_entity_free(entity.handle());
}

TEST_CASE("Pixel-perfect camera fits viewports at integer scale and aligns logical pixel edges") {
    const auto scene = tc_scene_new_named("pixel-camera-test");
    REQUIRE(tc_scene_alive(scene));
    auto entity = termin::Entity::create(termin::Entity::standalone_pool_handle(), "pixel-camera");
    auto* camera = new CameraComponent();
    entity.add_component(camera);
    camera->projection_type = CameraProjection::Orthographic;
    camera->logical_width = 319;
    camera->logical_height = 180;
    camera->pixels_per_unit = 16.0;
    camera->pixel_perfect = true;
    entity.transform().set_global_position({0.024, -5.0, 0.02});

    const auto target = tc_render_target_new("pixel-target");
    REQUIRE(tc_render_target_handle_valid(target));
    tc_render_target_set_scene(target, scene);
    tc_render_target_set_camera(target, camera->tc_component_ptr());
    REQUIRE(tc_render_target_get_camera(target) == camera->tc_component_ptr());
    const auto viewport = tc_viewport_new("pixel-viewport", TC_SCENE_HANDLE_INVALID);
    REQUIRE(tc_viewport_handle_valid(viewport));
    tc_viewport_set_render_target(viewport, target);
    tc_viewport_set_rect(viewport, 0.25f, 0.0f, 0.75f, 1.0f);

    const auto dimensions = [&](int width, int height) {
        std::array<int, 4> result{};
        tc_viewport_update_pixel_rect(viewport, width, height);
        tc_viewport_get_pixel_rect(viewport, &result[0], &result[1], &result[2], &result[3]);
        return result;
    };
    const auto fit = dimensions(1200, 600);
    CHECK((fit == std::array{431, 120, 638, 360}));
    CHECK((dimensions(1600, 850) == std::array{521, 155, 957, 540}));
    CHECK((dimensions(320, 100) == std::array{111, 0, 177, 100}));

    const termin::Rect2 rect{double(fit[0]), double(fit[1]), double(fit[2]), double(fit[3])};
    const auto origin = camera->try_project_world_point({0, 0, 0}, rect);
    const auto pixel = camera->try_project_world_point({1.0 / 16.0, 0, 1.0 / 16.0}, rect);
    REQUIRE(origin);
    REQUIRE(pixel);
    CHECK(std::abs(origin->screen.x - std::round(origin->screen.x)) < 1e-8);
    CHECK(std::abs(origin->screen.y - std::round(origin->screen.y)) < 1e-8);
    CHECK(std::abs(pixel->screen.x - origin->screen.x - 2.0) < 1e-8);
    CHECK(std::abs(pixel->screen.y - origin->screen.y + 2.0) < 1e-8);
    entity.transform().set_global_position({0.027, -5.0, 0.025});
    const auto moved = camera->try_project_world_point({0, 0, 0}, rect);
    REQUIRE(moved);
    CHECK((moved->screen - origin->screen).norm() < 1e-8);

    camera->pixel_perfect = false;
    CHECK((dimensions(1200, 600) == std::array{300, 0, 900, 600}));
    tc_viewport_free(viewport);
    tc_render_target_free(target);
    tc_entity_free(entity.handle());
    tc_scene_free(scene);
}
