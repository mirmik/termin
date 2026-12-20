#include "guard_main.h"

#include <core/tc_debug_geometry.h>
#include <core/tc_scene_render_mount.h>
#include <numbers>
#include <tc_inspect_cpp.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/lighting/light_probe_volume.hpp>
#include <termin/tc_scene.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>

TEST_CASE("Light probe debug geometry shows the world box and its exterior transition on demand") {
    using namespace termin;
    tc::init_cpp_inspect_vtable();
    tc_scene_ext_registry_init();
    tc_scene_render_mount_extension_init();
    register_builtin_scene_component_types();
    LightProbeVolume::register_type();
    const auto type = tc_debug_geometry_type_find("lighting.probe_volumes");
    REQUIRE(type != TC_DEBUG_GEOMETRY_TYPE_INVALID);

    auto scene = TcSceneRef::create("Local lighting");
    const auto handle = scene.handle();
    auto room = scene.create_entity("Room");
    room.transform().set_local_position({2, -3, 5});
    room.transform().set_local_rotation(Quat::from_axis_angle({0, 0, 1}, std::numbers::pi / 2));
    room.transform().set_local_scale({4, 6, 2});
    auto* volume = new LightProbeVolume();
    volume->blend_distance = 0.75;
    room.add_component(volume);

    REQUIRE(tc_scene_render_mount_ensure(handle));
    int storage = 0;
    const auto* attachment = reinterpret_cast<const tc_render_attachment_context*>(&storage);
    tc_scene_render_mount_notify_attach(handle, attachment);
    const RenderPrepareContext context(handle);
    const auto draw = [&]() {
        tc_scene_render_mount_prepare(handle, reinterpret_cast<const tc_render_prepare_context*>(&context));
        return tc_scene_debug_geometry_primitive_count(handle);
    };
    CHECK(draw() == 0U);
    REQUIRE(tc_scene_debug_geometry_set_enabled(handle, type, true));
    REQUIRE(draw() == 2U);
    for (size_t i = 0; i < 2; ++i) {
        const auto* item = tc_scene_debug_geometry_primitive_at(handle, i);
        REQUIRE(item && item->type_id == type && item->kind == TC_DEBUG_GEOMETRY_WIRE_BOX);
        const auto& box = item->data.box;
        CHECK(box.center[0] == guard::Approx(2));
        CHECK(box.center[1] == guard::Approx(-3));
        CHECK(box.center[2] == guard::Approx(5));
        CHECK(box.half_axis_x[0] == guard::Approx(3 + 0.75 * i));
        CHECK(box.half_axis_y[1] == guard::Approx(2 + 0.75 * i));
        CHECK(box.half_axis_z[2] == guard::Approx(1 + 0.75 * i));
    }
    volume->set_enabled(false);
    CHECK(draw() == 0U);
    tc_scene_render_mount_notify_detach(handle, attachment);
    scene.destroy();
}
