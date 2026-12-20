from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy
import gc
import weakref

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.scene_settings_model import (
    EntityClassificationController,
    ScenePropertiesController,
    ShadowSettingsController,
)
from termin.editor_core.undo_stack import UndoStack
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.scene_settings_dialogs import (
    build_native_entity_classification_dialog,
    build_native_scene_properties_dialog,
    build_native_shadow_settings_dialog,
)
from termin.gui_native import EventResult, PointerEvent, PointerEventType, Rect
from termin.render import DebugGeometryTypeRegistration
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.project.settings import ProjectSettingsManager

@pytest.fixture(scope="module", autouse=True)
def _bootstrap():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def scene():
    value = TcScene.create("native-scene-settings-test")
    yield value
    value.destroy()


def _host():
    document = tc_ui_document_create()
    renders = []
    viewport = lambda: Rect(0.0, 0.0, 1000.0, 700.0)
    render = lambda: renders.append(True)
    return document, renders, viewport, render
    tc_ui_document_destroy(document)


def test_native_entity_classification_dialog_saves_reopens_and_releases(tmp_path):
    document, renders, viewport, render = _host()
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    saved = []
    dialog = build_native_entity_classification_dialog(
        document,
        EntityClassificationController(manager),
        viewport=viewport,
        request_render=render,
        on_saved=saved.append,
    )

    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].children[0].bounds.height == EDITOR_UI_METRICS.section_row
    assert len(dialog.layers) == 64
    assert len(dialog.flags) == 64
    assert dialog.layer_scroll.vertical_scroll_enabled
    assert not dialog.layer_scroll.horizontal_scroll_enabled
    layer_rows = root.children[0].children[1].children[0].children
    flag_rows = root.children[1].children[1].children[0].children
    assert [row.children[0].debug_name for row in layer_rows] == [
        f"entity-classification-layers-index-{index}" for index in range(64)
    ]
    assert [row.children[0].debug_name for row in flag_rows] == [
        f"entity-classification-flags-index-{index}" for index in range(64)
    ]
    dialog.layers[5].text = "Effects"
    dialog.flags[7].text = "Selected"
    assert dialog.dialog.activate("ok")
    assert EntityClassificationController(manager).load().layers[5] == "Effects"
    assert EntityClassificationController(manager).load().flags[7] == "Selected"
    assert saved[-1].layers[5] == "Effects"
    assert saved[-1].flags[7] == "Selected"
    assert dialog.show()
    assert dialog.layers[5].text == "Effects"
    assert dialog.flags[7].text == "Selected"

    dialog.close()
    assert not document.is_alive(dialog.dialog.handle)
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None
    assert renders


def test_native_shadow_settings_dialog_applies_live_and_releases(scene):
    document, _renders, viewport, render = _host()
    controller = ShadowSettingsController(scene)
    dialog = build_native_shadow_settings_dialog(
        document,
        controller,
        viewport=viewport,
        request_render=render,
    )

    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].bounds.height == EDITOR_UI_METRICS.field_row
    assert root.children[0].children[0].bounds.width == EDITOR_UI_METRICS.form_label
    dialog.method.selected_index = 1
    dialog.softness.value = 2.5
    dialog.bias.value = 0.004
    dialog.apply_controls()
    assert controller.load().softness == pytest.approx(2.5)

    dialog.close()
    assert not document.is_alive(dialog.dialog.handle)


def test_native_scene_properties_dialog_mutates_reopens_and_releases(scene):
    registration = DebugGeometryTypeRegistration(
        "tests.native-scene-settings.debug-geometry",
        "Native Dialog Probe",
        "Tests",
        True,
    )
    assert registration
    document, renders, viewport, render = _host()
    controller = ScenePropertiesController(scene)
    service = NativeDialogService(document, viewport=viewport, request_render=render)
    dialog = build_native_scene_properties_dialog(
        document,
        controller,
        dialog_service=service,
        viewport=viewport,
        request_render=render,
    )

    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].children[0].bounds.width == EDITOR_UI_METRICS.form_label
    for label, button in dialog.time_overrides.values():
        assert not label.visible and not button.widget.visible
    assert dialog.debug_geometry_rows.bounds.height >= EDITOR_UI_METRICS.field_row
    debug_row = next(
        row
        for row in dialog.debug_geometry_rows.children
        if row.debug_name == "debug-geometry-tests-native-scene-settings-debug-geometry"
    )
    assert debug_row.bounds.height >= EDITOR_UI_METRICS.field_row
    checkbox = dialog.debug_geometry_checkboxes[
        "tests.native-scene-settings.debug-geometry"
    ]
    assert checkbox.checked is True
    checkbox.checked = False
    setting = next(
        item
        for item in controller.load().debug_geometry
        if item.stable_id == "tests.native-scene-settings.debug-geometry"
    )
    assert setting.enabled is False
    dialog.fixed_update_frequency.value = 250.0
    dialog.set_fixed_update_frequency(250.0)
    dialog.time_scale.value = 0.25
    dialog.set_time_scale(0.25)
    dialog.set_intensity(0.875)
    dialog.set_skybox_type(1)
    dialog.set_skybox_top_exponent(2.0)
    dialog.set_skybox_bottom_exponent(3.0)
    assert controller.load().ambient_intensity == pytest.approx(0.875)
    assert controller.load().skybox_top_exponent == pytest.approx(2.0)
    assert controller.load().skybox_bottom_exponent == pytest.approx(3.0)
    assert scene.fixed_timestep == pytest.approx(0.004)
    assert scene.time_scale == pytest.approx(0.25)
    assert dialog.dialog.activate("close")
    assert dialog.show()

    dialog.close()
    assert not document.is_alive(dialog.dialog.handle)
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None
    assert renders


def test_native_scene_properties_pin_reset_and_undo_time_settings(scene, tmp_path):
    base = tmp_path / "City.scene"
    base.write_text(
        '{"scene":{"uuid":"city","entities":[],"time_scale":0.5,"fixed_timestep":0.01}}',
        encoding="utf-8",
    )
    source, = read_scene_chain(tmp_path, base)
    derived = new_derived_document(tmp_path, "Night.scene", source)
    write_scene_document(derived)
    session = SceneEditingSession(read_scene_chain(tmp_path, derived.path))
    scene.uuid = derived.uuid
    scene.load_from_data(session.project())
    session.attach(scene)
    stack = UndoStack()

    def push(command, merge=False):
        stack.push(session.wrap(command), merge=merge)

    def toggle(uid, component, name, reset):
        push(session.field_action(uid, component, name, reset))

    def click(button):
        widget = button.widget
        pointer = PointerEvent()
        pointer.x = widget.bounds.x + widget.bounds.width * 0.5
        pointer.y = widget.bounds.y + widget.bounds.height * 0.5
        pointer.type = PointerEventType.Down
        assert widget.dispatch_pointer_event(pointer) == EventResult.Handled
        pointer.type = PointerEventType.Up
        assert widget.dispatch_pointer_event(pointer) == EventResult.Handled

    document, _renders, viewport, render = _host()
    dialog = build_native_scene_properties_dialog(
        document, ScenePropertiesController(scene, push_undo_command=push),
        dialog_service=NativeDialogService(document, viewport=viewport, request_render=render),
        viewport=viewport, request_render=render,
    )
    try:
        dialog.set_scene_override_handlers(session.query, toggle)
        assert dialog.show()
        frequency, frequency_button = dialog.time_overrides["fixed_timestep"]
        scale, scale_button = dialog.time_overrides["time_scale"]
        assert frequency.text == "Base 100 Hz · City.scene"
        assert scale.text == "Base 0.5 · City.scene"
        assert frequency_button.widget.bounds.width > 0
        assert not session.dirty and not stack.can_undo
        click(scale_button)
        assert scale.text.startswith("• ")
        assert session.layer.local["settings"] == {"time_scale": 0.5}
        dialog.set_fixed_update_frequency(250.0)
        assert frequency.text == "• Base 100 Hz · City.scene"
        assert scene.fixed_timestep == pytest.approx(0.004)
        click(frequency_button)
        assert dialog.fixed_update_frequency.value == pytest.approx(100.0)
        assert frequency.text == "Base 100 Hz · City.scene"
        stack.undo()
        dialog.refresh()
        assert dialog.fixed_update_frequency.value == pytest.approx(250.0)
        assert frequency.text.startswith("• ")
        stack.redo()
        dialog.refresh()
        assert dialog.fixed_update_frequency.value == pytest.approx(100.0)
        click(scale_button)
        assert dialog.time_scale.value == pytest.approx(0.5)
        assert not session.dirty
    finally:
        dialog.close()
        tc_ui_document_destroy(document)
