from unittest.mock import Mock

import pytest

from termin.base import MouseButton
from termin.editor_core.entity_inspector_model import (
    EntityInspectorComponentType,
    EntityInspectorController,
)
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.editor_native.entity_inspector import build_native_entity_inspector
from termin.gui_native import (
    DrawCommandType,
    DrawList,
    KeyCode,
    KeyEvent,
    KeyEventType,
    PaintContext,
    PointerEvent,
    PointerEventType,
    Rect,
)
from termin.scene import PythonComponent
from termin.scene.scene_document import SceneDocument, new_derived_document


def _inspect(document, entity, undo_handler, size=(420, 640), **options):
    controller = EntityInspectorController(undo_handler=undo_handler, **options)
    controller.set_scene(entity.scene)
    bounds = Rect(0, 0, *size)
    inspector = build_native_entity_inspector(
        document, controller, request_render=Mock(), viewport=lambda: bounds,
    )
    assert document.add_root(inspector.root.handle)
    inspector.set_target(entity)
    document.layout_roots(bounds)
    return inspector


def _check_component_menus(inspector, stack):
    document = inspector.document
    bounds = inspector.component_list.widget.bounds
    pointer = PointerEvent()
    pointer.type = PointerEventType.Down
    pointer.button = MouseButton.RIGHT.value
    pointer.x, pointer.y = bounds.x + 8, bounds.y + 8
    assert document.dispatch_pointer_event(pointer)
    assert document.overlay_count == 1
    menu = inspector.component_context_model
    assert menu.command_at(0).data.stable_id == "remove-component"
    assert {"add-component", "add-soa-component"} <= {
        menu.command_at(i).data.stable_id for i in range(menu.command_count)
    }
    inspector.component_context_menu.dismiss()

    inspector.show_add_soa_component_menu()
    assert document.overlay_count == 1
    assert inspector.add_soa_component_model.command_count == 1
    assert inspector.add_soa_component_model.command_at(0).data.label == "NativeInspectorSoAProbe"
    inspector.add_soa_component_menu.dismiss()

    inspector.show_add_component_menu()
    assert document.overlay_count == 1
    key = KeyEvent()
    key.type = KeyEventType.Down
    for code in (KeyCode.Down, KeyCode.Right, KeyCode.Enter):
        key.key = code
        assert document.dispatch_key_event(key)
    assert document.overlay_count == 0
    assert [item.text for item in inspector.component_model.items] == ["PythonComponent", "InputComponent"]
    inspector.show_add_component_menu()
    assert inspector.add_component_model.command_at(0).data.stable_id == "empty"
    inspector.add_component_menu.dismiss()
    stack.undo()
    inspector.controller.refresh()
    assert [item.text for item in inspector.component_model.items] == ["PythonComponent"]


def test_native_entity_inspector_selection_edit_undo_and_paint(scene, text_document):
    entity = scene.create_entity("source")
    entity.add_component(PythonComponent())
    layers, flags = [""] * 64, [""] * 64
    stack = UndoStack()
    inspector = _inspect(
        text_document, entity, stack.push,
        component_type_collector=lambda: (EntityInspectorComponentType("InputComponent", "Input", "Input"),),
        soa_component_type_collector=lambda: ("NativeInspectorSoAProbe",),
        classification_names=lambda: (layers, flags),
    )
    controller = inspector.controller
    scroll = inspector.scroll
    assert not scroll.horizontal_scroll_enabled
    assert scroll.content_size.width == pytest.approx(scroll.widget.bounds.width)
    assert len(inspector.transform_boxes) == 3
    for row in inspector.transform_boxes:
        right = row[-1].widget.bounds
        assert right.x + right.width <= scroll.widget.bounds.x + scroll.widget.bounds.width + 0.5
    assert inspector.name_input.text == "source"
    assert inspector.uuid_value.text == entity.uuid
    assert inspector.layer_combo.item_text(4) == "Layer 4"
    layers[4], flags[7] = "Gameplay", "Selected"
    controller.refresh()
    assert inspector.layer_combo.item_text(4) == "Gameplay"
    assert controller.snapshot.flag_names[7] == "Selected"
    assert inspector.component_model.item_count == 1
    assert inspector.component_model.items[0].subtitle == ""
    assert inspector.component_list.select(0)

    inspector.transform_boxes[0][0].value = 2.5
    assert tuple(entity.transform.local_pose().lin) == pytest.approx((2.5, 0, 0))
    stack.undo()
    controller.refresh()
    assert inspector.transform_boxes[0][0].value == pytest.approx(0)

    inspector.fields.field_widgets["enabled"].checked = False
    assert not entity.tc_components[0].enabled
    stack.undo()
    assert entity.tc_components[0].enabled

    inspector.layer_combo.selected_index = 4
    assert entity.layer == 4
    stack.undo()
    assert entity.layer == 0

    _check_component_menus(inspector, stack)
    draw_list = DrawList()
    text_document.paint(PaintContext(draw_list))
    assert "PythonComponent" in [cmd.text for cmd in draw_list.commands if cmd.type == DrawCommandType.Text]
    panel = text_document.create_vstack("test-native-extension-panel")
    label = text_document.create_label("Extension tools")
    panel.add_fixed_child(label, 28)
    inspector.request_render.reset_mock()
    inspector.set_extension_panel(panel)
    assert inspector.extension_host.visible and text_document.is_alive(panel.handle)
    inspector.request_render.assert_called()
    inspector.clear_extension_panel()
    assert not inspector.extension_host.visible
    assert not text_document.is_alive(panel.handle) and not text_document.is_alive(label.handle)
    cleared = controller.clear()
    assert cleared.entity is None and cleared.selected_component == -1
    assert not inspector.component_model.item_count


def test_native_camera_grading_fields_roundtrip_and_undo(scene, text_document):
    from termin.render_components import CameraComponent
    from termin.render_passes import ColorGradingComponent, TONEMAP_ACES, TONEMAP_NONE

    camera = scene.create_entity("Camera")
    camera.add_component(CameraComponent())
    stack = UndoStack()
    inspector = _inspect(text_document, camera, stack.push, size=(460, 800))
    controller = inspector.controller
    assert any(t.type_name == "ColorGradingComponent" and t.category == "Rendering"
               for t in controller.available_component_types())
    controller.add_component("ColorGradingComponent")
    grade = camera.get_component(ColorGradingComponent)
    assert grade.pass_name == "ColorGrading" and grade.target_name == ""
    method = inspector.fields.field_widgets["method"]
    assert method.selected_index == TONEMAP_ACES
    assert method.item_text(TONEMAP_NONE) == "None"
    method.selected_index = TONEMAP_NONE
    assert grade.method == TONEMAP_NONE
    stack.undo()
    controller.refresh()
    assert grade.method == TONEMAP_ACES
    inspector.fields.field_widgets["exposure_ev"].value = -1.5
    inspector.fields.field_widgets["gain"][2].value = 1.25
    assert grade.exposure_ev == -1.5 and grade.gain.z == 1.25
    data = grade.serialize_data()
    assert data["gain"] == [1, 1, 1.25]
    assert data["exposure_ev"] == -1.5
    other = ColorGradingComponent()
    other.deserialize_data(data)
    assert other.serialize_data() == data


def test_native_scene_override_actions_show_local_and_base_values(scene, text_document, click_widget, tmp_path):
    data = {"uuid": "city", "entities": [{
        "name": "Lamp", "uuid": "lamp", "pose": {"position": [2, 0, 0]},
        "components": [{"type": "LightComponent", "source_id": "light", "data": {"intensity": 10}}],
    }]}
    base = SceneDocument(tmp_path / "City.scene", {"scene": data}, data)
    derived = new_derived_document(tmp_path, "Night.scene", base)
    session = SceneEditingSession((base, derived))
    scene.uuid = derived.uuid
    scene.load_from_data(session.project())
    session.attach(scene)
    stack = UndoStack()

    def push(command, merge=False):
        stack.push(session.wrap(command), merge=merge)

    entity = scene.get_entity("lamp")
    inspector = _inspect(text_document, entity, push, size=(360, 900))
    controller = inspector.controller
    assert not inspector.transform_overrides.root.visible
    assert not inspector.component_overrides.root.visible
    controller.set_scene_override_handlers(session.query, lambda *args: push(session.field_action(*args)))
    controller.select_component(0)
    assert not stack.can_undo and not session.dirty
    inspector.transform_boxes[0][0].value = 4
    text_document.layout_roots(inspector.viewport())

    pose = inspector.transform_overrides.widgets
    position = pose["transform.position"]
    intensity = inspector.component_overrides.widgets["intensity"]
    assert position.value.text == "2, 0, 0"
    assert position.label.text == "• Position"
    assert pose["transform.rotation"].value.text == "0.000, 0.000, 0.000"
    assert inspector.component_overrides.root.visible
    assert intensity.value.text == "10"
    assert position.button.widget.bounds.width > 0
    assert position.button.widget.bounds.y > inspector.transform_boxes[-1][-1].widget.bounds.y
    assert intensity.button.widget.bounds.y > position.button.widget.bounds.y

    click_widget(position.button.widget)
    assert position.label.text == "Position"
    assert tuple(entity.transform.local_pose().lin) == (2, 0, 0)
    scale = pose["transform.scale"]
    click_widget(scale.button.widget)
    assert scale.label.text == "• Scale"
    click_widget(scale.button.widget)
    assert scale.label.text == "Scale" and not session.dirty

    click_widget(intensity.button.widget)
    assert intensity.label.text == "• Intensity"
    stack.undo()
    controller.refresh()
    assert intensity.label.text == "Intensity"

    inspector.fields.field_widgets["intensity"].value = 30
    assert intensity.label.text == "• Intensity"
    click_widget(intensity.button.widget)
    assert inspector.fields.field_widgets["intensity"].value == 10
    assert intensity.label.text == "Intensity"
    stack.undo()
    controller.refresh()
    assert inspector.fields.field_widgets["intensity"].value == 30
    assert intensity.label.text == "• Intensity"
    changed = next(item for item in controller.snapshot.overrides if item.field == "intensity")
    empty = controller.set_target(scene.create_entity("local"))
    assert not empty.components and not empty.fields.rows and not empty.overrides
    assert not inspector.transform_overrides.root.visible
    assert not inspector.component_overrides.root.visible
    with pytest.raises(ValueError, match="stale"):
        controller.toggle_scene_override(changed)
    assert not controller.select_component(0).fields.rows
