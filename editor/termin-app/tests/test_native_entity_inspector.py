from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy
import pytest

from termin.base import MouseButton
from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.entity_inspector_model import (
    EntityInspectorComponentType,
    EntityInspectorController,
)
from termin.editor_core.undo_stack import UndoStack
from termin.editor_native.entity_inspector import build_native_entity_inspector
from termin.editor_native.ui_host import resolve_native_ui_font
from termin.gui_native import (
    DrawList,
    DrawListRenderer,
    EventResult,
    KeyCode,
    KeyEvent,
    KeyEventType,
    PaintContext,
    PointerEvent,
    PointerEventType,
    Rect,
)
from termin.inspect import InspectField
from termin.scene import ComponentRegistry, PythonComponent, TcScene, publish_python_component


@pytest.fixture(scope="module", autouse=True)
def player_runtime():
    bootstrap_player()
    yield
    shutdown_player()


def test_native_entity_inspector_selection_edit_undo_and_paint():
    class NativeInspectorAddProbeComponent(PythonComponent):
        component_category = "Editor/Internal"

    publish_python_component(NativeInspectorAddProbeComponent, owner="termin-app-tests")

    probe_type = "NativeInspectorAddProbeComponent"
    scene = TcScene.create("native-entity-inspector-test")
    try:
        entity = scene.create_entity("source")
        entity.add_component(PythonComponent())
        stack = UndoStack()

        def set_enabled(component, value):
            component.enabled = bool(value)

        layer_names = [""] * 64
        flag_names = [""] * 64
        controller = EntityInspectorController(
            undo_handler=stack.push,
            field_collector=lambda _component: {
                "enabled": InspectField(
                    path="enabled",
                    label="Enabled",
                    kind="bool",
                    getter=lambda component: component.enabled,
                    setter=set_enabled,
                )
            },
            metadata_collector=lambda _component: {},
            component_type_collector=lambda: (
                EntityInspectorComponentType(
                    probe_type,
                    "Native Inspector Probe",
                    "Editor/Internal",
                ),
            ),
            soa_component_type_collector=lambda: ("NativeInspectorSoAProbe",),
            classification_names=lambda: (layer_names, flag_names),
        )
        controller.set_scene(scene)
        document = tc_ui_document_create()
        renderer = DrawListRenderer()
        assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
        renderer.bind_text_measurer(document)
        renders = []
        inspector = build_native_entity_inspector(
            document,
            controller,
            request_render=lambda: renders.append(True),
            viewport=lambda: Rect(0.0, 0.0, 420.0, 640.0),
        )
        assert document.add_root(inspector.root.handle)
        inspector.set_target(entity)
        document.layout_roots(Rect(0.0, 0.0, 420.0, 640.0))

        assert not inspector.scroll.horizontal_scroll_enabled
        assert inspector.scroll.content_size.width == pytest.approx(inspector.scroll.widget.bounds.width)
        transform_right = (
            inspector.transform_boxes[0][-1].widget.bounds.x
            + inspector.transform_boxes[0][-1].widget.bounds.width
        )
        scroll_right = inspector.scroll.widget.bounds.x + inspector.scroll.widget.bounds.width
        assert transform_right <= scroll_right + 0.5
        assert inspector.name_input.text == "source"
        assert inspector.uuid_value.text == entity.uuid
        assert inspector.layer_combo.item_text(4) == "Layer 4"
        layer_names[4] = "Gameplay"
        flag_names[7] = "Selected"
        controller.refresh()
        assert inspector.layer_combo.item_text(4) == "Gameplay"
        assert controller.snapshot.flag_names[7] == "Selected"
        assert inspector.component_model.item_count == 1
        assert inspector.component_model.items[0].subtitle == ""
        assert inspector.component_list.select(0)
        assert "enabled" in inspector.fields.field_widgets
        pointer = PointerEvent()
        pointer.type = PointerEventType.Down
        pointer.button = MouseButton.RIGHT.value
        pointer.x = inspector.component_list.widget.bounds.x + 8.0
        pointer.y = inspector.component_list.widget.bounds.y + 8.0
        assert document.dispatch_pointer_event(pointer)
        assert document.overlay_count == 1
        assert inspector.component_context_model.command_count == 4
        assert inspector.component_context_model.command_at(0).data.stable_id == "remove-component"
        inspector.component_context_menu.dismiss()
        assert inspector.component_model.items[0].text == "PythonComponent"
        inspector.show_add_soa_component_menu()
        assert document.overlay_count == 1
        assert inspector.add_soa_component_model.command_count == 1
        assert inspector.add_soa_component_model.command_at(0).data.stable_id == "soa:0"
        inspector.add_soa_component_menu.dismiss()
        assert len(inspector.transform_boxes) == 3
        inspector.transform_boxes[0][0].value = 2.5
        assert tuple(entity.transform.local_pose().lin) == pytest.approx((2.5, 0.0, 0.0))
        stack.undo()
        controller.refresh()
        assert inspector.transform_boxes[0][0].value == pytest.approx(0.0)

        inspector.fields.field_widgets["enabled"].checked = False
        assert not entity.tc_components[0].enabled
        stack.undo()
        assert entity.tc_components[0].enabled

        inspector.layer_combo.selected_index = 4
        assert entity.layer == 4
        stack.undo()
        assert entity.layer == 0

        inspector.show_add_component_menu()
        assert document.overlay_count == 1
        key = KeyEvent()
        key.type = KeyEventType.Down
        key.key = KeyCode.Down
        assert document.dispatch_key_event(key)
        key.key = KeyCode.Right
        assert document.dispatch_key_event(key)
        key.key = KeyCode.Enter
        assert document.dispatch_key_event(key)
        assert inspector.component_model.item_count == 2
        assert document.overlay_count == 0
        inspector.show_add_component_menu()
        assert inspector.add_component_model.command_at(0).data.stable_id == "empty"
        inspector.add_component_menu.dismiss()
        stack.undo()
        controller.refresh()
        assert inspector.component_model.item_count == 1

        draw_list = DrawList()
        document.paint(PaintContext(draw_list))
        assert draw_list.command_count > 20
        extension_panel = document.create_vstack("test-native-extension-panel")
        extension_label = document.create_label("Extension tools")
        extension_panel.add_fixed_child(extension_label, 28.0)
        inspector.set_extension_panel(extension_panel)
        assert inspector.extension_host.visible
        assert document.is_alive(extension_panel.handle)
        inspector.clear_extension_panel()
        assert not inspector.extension_host.visible
        assert not document.is_alive(extension_panel.handle)
        controller.clear()
        assert controller.snapshot.entity is None
        assert controller.snapshot.selected_component == -1
        assert renders
        renderer.release_gpu()
    finally:
        scene.destroy()
        ComponentRegistry.instance().unregister_python(probe_type)
    tc_ui_document_destroy(document)


def test_native_camera_grading_fields_roundtrip_and_undo():
    from termin.render_components import CameraComponent
    from termin.render_passes import ColorGradingComponent, TONEMAP_ACES, TONEMAP_NONE

    scene = TcScene.create("camera-grading-inspector")
    document = tc_ui_document_create()
    try:
        camera = scene.create_entity("Camera")
        camera.add_component(CameraComponent())
        stack = UndoStack()
        controller = EntityInspectorController(undo_handler=stack.push)
        controller.set_scene(scene)
        inspector = build_native_entity_inspector(
            document, controller, request_render=lambda: None,
            viewport=lambda: Rect(0.0, 0.0, 460.0, 800.0),
        )
        inspector.set_target(camera)
        assert any(t.type_name == "ColorGradingComponent" and t.category == "Rendering"
                   for t in controller.available_component_types())
        controller.add_component("ColorGradingComponent")
        grade = camera.get_component(ColorGradingComponent)
        assert grade.pass_name == "ColorGrading" and grade.target_name == ""
        fields = inspector.fields.field_widgets
        assert fields["method"].selected_index == TONEMAP_ACES
        assert fields["method"].item_text(TONEMAP_NONE) == "None"
        fields["method"].selected_index = TONEMAP_NONE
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
    finally:
        tc_ui_document_destroy(document)
        scene.destroy()


def test_native_scene_override_actions_show_local_and_base_values():
    scene = TcScene.create("native-derived-scene-inspector")
    document = tc_ui_document_create()
    renderer = DrawListRenderer()
    assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
    renderer.bind_text_measurer(document)
    try:
        entity = scene.create_entity("lamp")
        entity.add_component(PythonComponent())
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
            return None

        def action(uuid, component, field, reset):
            called.append((uuid, component, field, reset))
            if reset:
                local.remove(field)
            else:
                local.add(field)

        def click(widget):
            pointer = PointerEvent()
            pointer.x = widget.bounds.x + widget.bounds.width * 0.5
            pointer.y = widget.bounds.y + widget.bounds.height * 0.5
            pointer.type = PointerEventType.Down
            assert widget.dispatch_pointer_event(pointer) == EventResult.Handled
            pointer.type = PointerEventType.Up
            assert widget.dispatch_pointer_event(pointer) == EventResult.Handled

        controller = EntityInspectorController(
            field_collector=lambda _: {
                "enabled": InspectField(path="enabled", label="Enabled", kind="bool",
                                        getter=lambda target: target.enabled)
            },
            metadata_collector=lambda _: {},
        )
        viewport = Rect(0.0, 0.0, 360.0, 900.0)
        inspector = build_native_entity_inspector(
            document, controller, request_render=lambda: None, viewport=lambda: viewport,
        )
        assert document.add_root(inspector.root.handle)
        inspector.set_target(entity)
        assert not inspector.transform_overrides.root.visible
        assert not inspector.component_overrides.root.visible
        controller.set_scene_override_handlers(query, action)
        controller.select_component(0)
        document.layout_roots(viewport)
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
        click(position.button.widget)
        assert called[-1] == (entity.uuid, None, "transform.position", True)
        assert position.label.text == "Position"
        click(enabled.button.widget)
        assert called[-1] == (entity.uuid, "PythonComponent", "enabled", False)
        assert enabled.label.text == "• Enabled"
        local.clear()
        controller.refresh()
        assert enabled.label.text == "Enabled"
        controller.clear()
        assert not inspector.transform_overrides.root.visible
        assert not inspector.component_overrides.root.visible
    finally:
        renderer.release_gpu()
        tc_ui_document_destroy(document)
        scene.destroy()
