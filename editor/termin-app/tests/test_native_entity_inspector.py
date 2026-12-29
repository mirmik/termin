from unittest.mock import Mock

import pytest

from termin.base import MouseButton
from termin.editor_core.entity_inspector_model import (
    EntityInspectorComponentType,
    EntityInspectorController,
)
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


def _inspect(document, entity, size=(420, 640), **options):
    stack = UndoStack()
    controller = EntityInspectorController(undo_handler=stack.push, **options)
    controller.set_scene(entity.scene)
    bounds = Rect(0, 0, *size)
    inspector = build_native_entity_inspector(
        document, controller, request_render=Mock(), viewport=lambda: bounds,
    )
    assert document.add_root(inspector.root.handle)
    inspector.set_target(entity)
    document.layout_roots(bounds)
    return inspector, stack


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
    inspector, stack = _inspect(
        text_document, entity,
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
    controller.clear()
    assert controller.snapshot.entity is None and controller.snapshot.selected_component == -1


def test_native_camera_grading_fields_roundtrip_and_undo(scene, text_document):
    from termin.render_components import CameraComponent
    from termin.render_passes import ColorGradingComponent, TONEMAP_ACES, TONEMAP_NONE

    camera = scene.create_entity("Camera")
    camera.add_component(CameraComponent())
    inspector, stack = _inspect(text_document, camera, size=(460, 800))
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


def test_native_scene_override_actions_show_local_and_base_values(scene, text_document, click_widget):
    entity = scene.create_entity("lamp")
    entity.add_component(PythonComponent())
    inspector, _ = _inspect(text_document, entity, size=(360, 900))
    controller = inspector.controller
    local = {"transform.position"}
    called = []
    base = {
        "transform.position": [2, 0, 0],
        "transform.rotation": [0, 0, 0, 1],
        "transform.scale": [1, 1, 1],
        "enabled": True,
    }

    def query(uuid, component, field):
        if uuid == entity.uuid and field in base:
            return field in local, base[field], "City.scene"

    def action(uuid, component, field, reset):
        called.append((uuid, component, field, reset))
        if reset:
            local.remove(field)
        else:
            local.add(field)

    assert not inspector.transform_overrides.root.visible
    assert not inspector.component_overrides.root.visible
    controller.set_scene_override_handlers(query, action)
    controller.select_component(0)
    text_document.layout_roots(inspector.viewport())
    pose = inspector.transform_overrides.widgets
    position = pose["transform.position"]
    assert position.value.text == "2, 0, 0"
    assert position.label.text == "• Position"
    assert pose["transform.rotation"].value.text == "0.000, 0.000, 0.000"
    assert inspector.component_overrides.root.visible
    enabled = inspector.component_overrides.widgets["enabled"]
    assert enabled.value.text == "True"
    assert position.button.widget.bounds.width > 0
    assert position.button.widget.bounds.y > inspector.transform_boxes[-1][-1].widget.bounds.y
    assert enabled.button.widget.bounds.y > position.button.widget.bounds.y
    assert not called
    click_widget(position.button.widget)
    assert position.label.text == "Position"
    click_widget(enabled.button.widget)
    assert called == [
        (entity.uuid, None, "transform.position", True),
        (entity.uuid, "PythonComponent", "enabled", False),
    ]
    assert enabled.label.text == "• Enabled"
    local.clear()
    controller.refresh()
    assert enabled.label.text == "Enabled"
    controller.clear()
    assert not inspector.transform_overrides.root.visible
    assert not inspector.component_overrides.root.visible
