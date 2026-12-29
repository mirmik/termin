import pytest

from termin.editor_core.editor_camera_ui_controller import EditorCameraUIController
from termin.editor_native.camera_overlay import NativeEditorCameraOverlayProjection
from termin.gui_native import EventResult, KeyCode, KeyEvent, KeyEventType, Rect
from termin.render import DebugGeometryTypeRegistration, scene_render_mount
from termin.scene import TcScene


@pytest.fixture
def overlay(editor_viewport):
    editor_viewport.root.layout(Rect(0, 0, 800, 600))
    return editor_viewport._camera_overlay


def _activate_debug_command(projection, document, stable_id):
    index = next(
        index for index, command in enumerate(projection._debug_commands.commands)
        if command.data.stable_id == stable_id
    )
    key = KeyEvent()
    key.type = KeyEventType.Down
    key.key = KeyCode.Down
    for _ in range(projection._debug_commands.command_count):
        if projection._debug_menu.current_index == index:
            break
        assert document.dispatch_key_event(key) == EventResult.Handled
    assert projection._debug_menu.current_index == index
    key.key = KeyCode.Enter
    assert document.dispatch_key_event(key) == EventResult.Handled


def test_native_camera_overlay_controls_work_plane_and_closes(editor_viewport, overlay, click_widget):
    viewport = editor_viewport
    controller = viewport.camera.entity.get_component(EditorCameraUIController)
    assert controller.camera is viewport.camera
    named = overlay._loaded.named
    for mode in ("xz", "xy", "3d"):
        button = named(f"view_{mode}_btn")
        click_widget(button.widget)
        assert controller.view_mode == mode.upper()
        assert button.active
        for control in ("ortho_btn", "gizmo_orientation_btn"):
            assert named(control).widget.enabled == (mode == "3d")
        assert viewport._orientation_cube.root.visible == (mode == "3d")

    viewport.unbind_camera_overlay()
    assert controller.camera is None
    overlay.close()
    assert "editor-camera" not in viewport.overlay_names
    assert not button.widget.alive


def test_native_camera_overlay_rebinds_actions_to_new_scene_controller(editor_viewport, overlay, click_widget):
    viewport = editor_viewport
    first = viewport.camera.entity.get_component(EditorCameraUIController)
    first_mount = scene_render_mount(viewport.attachment.scene)
    stable_id = "test.overlay.rebind"
    kind = DebugGeometryTypeRegistration(stable_id, "Probe", "Tests", False)
    assert kind
    button = overlay._loaded.named("debug_geometry_btn").widget
    click_widget(button)
    assert overlay._debug_menu.open

    second_scene = TcScene.create("second")
    try:
        viewport.attachment.attach(second_scene)
        viewport.rebind_input_manager()
        assert not overlay._debug_menu.open
        assert first.camera is None
        second = viewport.camera.entity.get_component(EditorCameraUIController)
        assert second.camera is viewport.camera
        click_widget(button)
        _activate_debug_command(overlay, viewport.document, stable_id)
        assert not first_mount.debug_geometry_enabled(stable_id)
        assert scene_render_mount(second_scene).debug_geometry_enabled(stable_id)

        overlay.close()
        assert second.camera is None
        recreated = NativeEditorCameraOverlayProjection.create(viewport)
        assert second.camera is viewport.camera
        recreated.close()
    finally:
        viewport.close()
        second_scene.destroy()


def test_native_debug_menu_updates_registration_and_shared_scene_flags(editor_viewport, overlay, click_widget):
    mount = scene_render_mount(editor_viewport.attachment.scene)
    button = overlay._loaded.named("debug_geometry_btn").widget
    click_widget(button)
    stable_id = "test.overlay.live-type"

    def commands():
        return {entry.data.stable_id: entry.data for entry in overlay._debug_commands.commands}

    assert stable_id not in commands()
    kind = DebugGeometryTypeRegistration(stable_id, "Live Probe", "Tests", False)
    assert kind
    overlay.refresh_debug_geometry_menu()
    assert commands()[stable_id].checkable
    assert not commands()[stable_id].checked

    mount.set_debug_geometry_enabled(stable_id, True)
    overlay.refresh_debug_geometry_menu()
    assert commands()[stable_id].checked
    _activate_debug_command(overlay, editor_viewport.document, stable_id)
    assert not mount.debug_geometry_enabled(stable_id)

    click_widget(button)
    assert stable_id in commands()
    del kind
    overlay.refresh_debug_geometry_menu()
    assert stable_id not in commands()
