import gc
import weakref
from unittest.mock import Mock

import pytest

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
from termin.gui_native import Rect
from termin.render import DebugGeometryTypeRegistration
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.project.settings import ProjectSettingsManager


@pytest.fixture
def ui(text_document):
    render = Mock()
    yield {"viewport": lambda: Rect(0.0, 0.0, 1000.0, 700.0), "request_render": render}
    render.assert_called()
    assert text_document.live_widget_count == 0


def _properties(document, controller, ui):
    return build_native_scene_properties_dialog(
        document, controller, dialog_service=NativeDialogService(document, **ui), **ui,
    )


def test_native_entity_classification_dialog_saves_reopens_and_releases(document, ui, tmp_path):
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    saved = []
    dialog = build_native_entity_classification_dialog(
        document, EntityClassificationController(manager), on_saved=saved.append, **ui,
    )

    assert dialog.show()
    assert len(dialog.layers) == len(dialog.flags) == 64
    for kind, scroll in (("layers", dialog.layer_scroll), ("flags", dialog.flag_scroll)):
        assert scroll.vertical_scroll_enabled and not scroll.horizontal_scroll_enabled
        rows = scroll.widget.children[0].children
        assert [row.children[0].debug_name for row in rows] == [
            f"entity-classification-{kind}-index-{index}" for index in range(64)
        ]
    root = dialog.dialog.widget.children[0]
    assert root.children[0].children[0].bounds.height == EDITOR_UI_METRICS.section_row

    dialog.layers[5].text = "Effects"
    dialog.flags[7].text = "Selected"
    assert dialog.dialog.activate("ok")
    snapshot = EntityClassificationController(manager).load()
    assert (snapshot.layers[5], snapshot.flags[7]) == ("Effects", "Selected")
    assert saved == [snapshot]
    assert dialog.show()
    assert (dialog.layers[5].text, dialog.flags[7].text) == ("Effects", "Selected")

    dialog.close()
    assert not document.is_alive(dialog.dialog.handle)
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None


def test_native_shadow_settings_dialog_applies_live_and_releases(scene, document, ui):
    controller = ShadowSettingsController(scene)
    dialog = build_native_shadow_settings_dialog(document, controller, **ui)

    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].bounds.height == EDITOR_UI_METRICS.field_row
    assert root.children[0].children[0].bounds.width == EDITOR_UI_METRICS.form_label
    dialog.method.selected_index = 1
    dialog.softness.value = 2.5
    dialog.bias.value = 0.004
    settings = controller.load()
    assert (settings.method, settings.softness, settings.bias) == pytest.approx((1, 2.5, 0.004))
    dialog.close()


def test_native_scene_properties_dialog_mutates_reopens_and_releases(scene, document, ui):
    debug_id = "tests.native-scene-settings.debug-geometry"
    registration = DebugGeometryTypeRegistration(debug_id, "Native Dialog Probe", "Tests", True)
    assert registration
    controller = ScenePropertiesController(scene)
    dialog = _properties(document, controller, ui)

    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].children[0].bounds.width == EDITOR_UI_METRICS.form_label
    for label, button in dialog.time_overrides.values():
        assert not label.visible and not button.widget.visible
    assert dialog.debug_geometry_rows.bounds.height >= EDITOR_UI_METRICS.field_row
    checkbox = dialog.debug_geometry_checkboxes[debug_id]
    assert checkbox.checked
    assert checkbox.widget.bounds.height >= EDITOR_UI_METRICS.field_row
    checkbox.checked = False
    dialog.fixed_update_frequency.value = 250.0
    dialog.time_scale.value = 0.25
    dialog.intensity.value = 0.875
    dialog.skybox_type.selected_index = 1
    dialog.skybox_top_exponent.value = 2.0
    dialog.skybox_bottom_exponent.value = 3.0
    settings = controller.load()
    assert not next(item for item in settings.debug_geometry if item.stable_id == debug_id).enabled
    assert settings.skybox_type == "solid"
    assert settings.ambient_intensity == pytest.approx(0.875)
    assert settings.skybox_top_exponent == pytest.approx(2.0)
    assert settings.skybox_bottom_exponent == pytest.approx(3.0)
    assert scene.fixed_timestep == pytest.approx(0.004)
    assert scene.time_scale == pytest.approx(0.25)
    assert dialog.dialog.activate("close")
    assert dialog.show()
    assert not dialog.debug_geometry_checkboxes[debug_id].checked
    assert dialog.snapshot == settings

    dialog.close()
    assert not document.is_alive(dialog.dialog.handle)
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None


def test_native_scene_properties_pin_reset_and_undo_time_settings(scene, document, ui, click_widget, tmp_path):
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

    dialog = _properties(document, ScenePropertiesController(scene, push_undo_command=push), ui)
    dialog.set_scene_override_handlers(session.query, toggle)
    assert dialog.show()
    frequency, frequency_button = dialog.time_overrides["fixed_timestep"]
    scale, scale_button = dialog.time_overrides["time_scale"]
    assert frequency.text == "Base 100 Hz · City.scene"
    assert scale.text == "Base 0.5 · City.scene"
    assert frequency_button.widget.bounds.width > 0
    assert not session.dirty and not stack.can_undo
    click_widget(scale_button.widget)
    assert scale.text.startswith("• ")
    assert session.layer.local["settings"] == {"time_scale": 0.5}
    dialog.fixed_update_frequency.value = 250.0
    assert frequency.text == "• Base 100 Hz · City.scene"
    assert scene.fixed_timestep == pytest.approx(0.004)
    click_widget(frequency_button.widget)
    assert dialog.fixed_update_frequency.value == pytest.approx(100.0)
    assert frequency.text == "Base 100 Hz · City.scene"
    stack.undo()
    dialog.refresh()
    assert dialog.fixed_update_frequency.value == pytest.approx(250.0)
    assert frequency.text.startswith("• ")
    stack.redo()
    dialog.refresh()
    assert dialog.fixed_update_frequency.value == pytest.approx(100.0)
    click_widget(scale_button.widget)
    assert dialog.time_scale.value == pytest.approx(0.5)
    assert not session.dirty
    dialog.close()
