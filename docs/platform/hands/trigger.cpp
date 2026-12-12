#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

#include <termin/engine/engine_core.hpp>
#include <termin/gui_native/draw_list_renderer.hpp>
#include <termin/input/xr_input.hpp>
#include <termin/runtime/runtime_package.hpp>
#include <termin/scene/tc_scene_render_ext.hpp>
#include <termin/ui/ui_component.hpp>
#include <termin/xr/xr_interaction_components.hpp>

using namespace termin;

struct Session {
    xr::XrRigInputState input;
    runtime::RuntimePackageLoadResult package;

    Session() { xr::XrInput::register_state(input.id, &input); }
    ~Session() {
        package.destroy();
        xr::XrInput::unregister_state(input.id);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};

template<class T>
T& component(TcSceneRef scene, const char* name) {
    Entity entity = scene.find_entity_by_name(name);
    if (!entity.valid()) throw std::runtime_error(std::string("missing entity: ") + name);
    T* value = entity.get_component<T>();
    if (!value) throw std::runtime_error(std::string("missing component on ") + name);
    return *value;
}

void run(const char* root) {
    // The font must outlive the UI document that borrows its text measurer.
    gui_native::UiDrawListRenderer renderer;
    const auto font = std::filesystem::path(root) / "fonts" / "DroidSans.ttf";
    if (!renderer.set_default_font_path(font.string()))
        throw std::runtime_error("cannot load " + font.string());
    Session session;
    runtime::RuntimePackageLoadOptions options;
    options.scene_extensions = default_scene_extension_ids();
    session.package = runtime::RuntimePackageLoader().load(root, options);
    if (!session.package.ok || !session.package.scene.valid())
        throw std::runtime_error(session.package.message);
    auto scene = session.package.scene;
    auto& tracker = component<XrTrackedPoseComponent>(scene, "Right Controller");
    auto& grab = component<XrDirectGrabInteractorComponent>(scene, "Right Controller");
    auto& ray = component<XrRayInteractorComponent>(scene, "Right UI Ray");
    auto& block = component<XrGrabInteractableComponent>(scene, "Grab Green Cube");
    tc_scene_set_mode(scene.handle(), TC_SCENE_MODE_PLAY);
    constexpr double dt = 1.0 / 90.0;
    scene.update(dt);

    // A renderer normally publishes these metrics when drawing the UI target.
    auto panel = component<UIComponent>(scene, "VR Panel Document").document();
    if (!panel.valid() || !panel.set_presentation_metrics(
            tc_ui_presentation_metrics{1, 1, tc_ui_size{768, 512}, tc_ui_insets{}}))
        throw std::runtime_error("cannot set panel metrics");
    renderer.bind_text_measurer(panel.handle());
    panel.layout_roots({0, 0, 768, 512});

    // Aim the local +Y axis at pixel (174, 197) of the panel.
    auto& hand = session.input.right;
    hand.grip_pose.active = true;
    hand.select.active = true;
    auto& pose = hand.grip_pose.pose;
    pose.lin = {0.10, 0.55, 0.88};
    Vec3 button{(174.0 / 768 - 0.5) * 1.35, 2.15, 1.55 + (0.5 - 197.0 / 512) * 0.9};
    const Vec3 v = button - pose.lin;
    pose.ang = Quat::from_axis_angle({0, 0, 1}, -std::atan2(v.x, v.y)) *
               Quat::from_axis_angle({1, 0, 0}, std::atan2(v.z, std::hypot(v.x, v.y)));

    auto step = [&](const char* name, double value, bool held, bool captured) {
        hand.select.value = value;
        scene.update(dt);
        double z = block.entity().transform().global_position().z;
        auto doc = panel.handle();
        auto* pressed = tc_ui_document_resolve_widget(doc, tc_ui_document_pressed_widget(doc));
        const std::string widget = pressed ? tc_widget_name(pressed) : "-";
        std::printf("%-8s %6.4f  tracked=%d  held=%d  captured=%d  z=%.5f  %s\n",
                    name, value, tracker.tracking_active(), grab.holding_object(),
                    ray.captured(), z, widget.c_str());
        if (widget != (captured ? "launch_button" : "-"))
            throw std::runtime_error(std::string("unexpected widget at ") + name);
        if (tracker.tracking_active() != hand.grip_pose.active ||
            grab.holding_object() != held || block.grabbed() != held || ray.captured() != captured)
            throw std::runtime_error(std::string("unexpected state at ") + name);
        return z;
    };
    step("hover", 0.0, false, false);
    step("below", 0.5499, false, false);
    const double z0 = step("press", 0.55, true, true);
    pose.lin.z += 0.20;
    const double z1 = step("lift", 0.60, true, true);
    if (std::abs(z1 - z0 - 0.20) > 1e-5) throw std::runtime_error("lost grip offset");
    for (int i = 0; i < 8; ++i) scene.update(dt);
    hand.grip_pose.active = false;
    step("lost", 0.60, false, false);
    scene.update(dt);
    hand.grip_pose.active = true;
    step("back", 0.60, true, false);
    step("release", 0.0, false, false);
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: trigger <QuestOpenXRShowcase assets directory>\n";
        return 2;
    }
    try {
        bootstrap::bootstrap_runtime();
        run(argv[1]);
    } catch (const std::exception& e) {
        std::cerr << "trigger: " << e.what() << '\n';
        bootstrap::shutdown_runtime();
        return 1;
    }
    bootstrap::shutdown_runtime();
}
