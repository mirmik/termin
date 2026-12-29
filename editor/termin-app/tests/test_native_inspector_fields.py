from operator import itemgetter
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.editor_core.entity_inspector_model import EntityInspectorController
from termin.editor_core.inspector_fields_model import InspectorFieldsController
from termin.editor_core.inspector_resources import InspectorResourceCatalog
from termin.editor_core.inspector_special_choices import InspectorSpecialChoices
from termin.editor_core.undo_stack import UndoStack
from termin.editor_native.inspector_fields import build_native_inspector_fields
from termin.gui_native import (
    DrawCommandType,
    DrawList,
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


def _field(key, kind, **options):
    def write(target, value):
        target[key] = value

    return InspectField(key, key.title(), kind, getter=itemgetter(key), setter=write, **options)


def _panel(document, targets, *fields, layout=None, request_render=lambda: None, **options):
    controller = InspectorFieldsController(
        field_collector=lambda _: {field.path: field for field in fields},
        metadata_collector=lambda _: {"layout": layout or []},
    )
    panel = build_native_inspector_fields(document, controller, request_render=request_render, **options)
    assert document.add_root(panel.root.handle)
    panel.set_targets(targets)
    return panel


@pytest.fixture
def press(text_document, click_widget):
    def press_button(button):
        text_document.layout_roots(Rect(0, 0, 420, 600))
        click_widget(button.widget)

    return press_button


def test_native_inspector_fields_typed_edits_color_action_and_rebuild_lifetime(document, press, request_ui_render):
    first = dict(enabled=True, gain=0.25, mode="a", tint=(1, 0.5, 0.25, 1), mask="0x5")
    second = dict(first, gain=0.75, mode="b")
    layers = tuple(f"Layer {index}" for index in range(64))
    tint = (0.1, 0.2, 0.3, 0.4)
    resets = []
    show_color, show_mask = Mock(), Mock()
    panel = _panel(
        document, [first, second],
        _field("enabled", "bool"),
        _field("gain", "float", min=0, max=2, step=0.05),
        _field("mode", "enum", choices=[("a", "A"), ("b", "B")]),
        _field("tint", "color"),
        _field("mask", "layer_mask"),
        InspectField("reset", "Reset", "button", action=resets.append, is_serializable=False),
        layout=[
            {"kind": "section", "label": "General"},
            {"kind": "field", "path": "enabled"},
            {"kind": "field", "path": "gain", "visible_if": "enabled"},
            {"kind": "separator"},
        ],
        request_render=request_ui_render,
        show_color_dialog=show_color,
        show_layer_mask_dialog=show_mask,
        layer_names=lambda: layers,
    )
    live_count = document.live_widget_count
    assert panel.field_widgets["enabled"].checked
    assert panel.field_widgets["gain"].value == 0
    assert panel.field_widgets["mode"].selected_index == -1

    request_ui_render.reset_mock()
    panel.field_widgets["gain"].value = 1.5
    request_ui_render.assert_called()
    assert first["gain"] == second["gain"] == 1.5
    panel.field_widgets["mode"].selected_index = 1
    assert first["mode"] == second["mode"] == "b"
    panel.field_widgets["enabled"].checked = False
    assert not first["enabled"] and not second["enabled"]
    assert "gain" not in panel.field_widgets
    assert document.live_widget_count < live_count

    reset = panel.controller.snapshot.field_row("reset")
    assert reset.value is None and not reset.field.is_serializable
    press(panel.field_widgets["reset"])
    assert len(resets) == 2 and resets[0] is first and resets[1] is second
    press(panel.field_widgets["tint"])
    show_color.assert_called_once()
    initial, apply_color = show_color.call_args.args
    assert initial == (1, 0.5, 0.25, 1)
    apply_color(tint)
    assert first["tint"] == second["tint"] == pytest.approx(tint)
    press(panel.field_widgets["mask"])
    show_mask.assert_called_once()
    initial, layer_names, apply_mask = show_mask.call_args.args
    assert (initial, layer_names) == (0b101, layers)
    apply_mask(0b110)
    assert int(first["mask"], 0) == int(second["mask"], 0) == 0b110

    panel.field_widgets["enabled"].checked = True
    assert panel.field_widgets["gain"].value == 1.5
    assert document.live_widget_count == live_count
    document.layout_roots(Rect(0, 0, 420, 600))
    draw_list = DrawList()
    document.paint(PaintContext(draw_list))
    labels = {command.text for command in draw_list.commands if command.type == DrawCommandType.Text}
    assert {"General", "Gain", "Reset"} <= labels


def test_native_inspector_uint32_preserves_values_above_signed_int_range(document):
    target = {"stable_id": 4_000_000_000}
    panel = _panel(document, [target], _field("stable_id", "uint32", min=0, max=4_294_967_295, step=1))
    editor = panel.field_widgets["stable_id"]
    assert editor.text == "4000000000"
    assert document.set_focus(editor.handle)
    editor.text = "4294967295"
    key = KeyEvent()
    key.type = KeyEventType.Down
    key.key = KeyCode.Enter
    assert document.dispatch_key_event(key) == EventResult.Handled
    assert target["stable_id"] == 4_294_967_295


def test_native_inspector_resource_selection_and_creation(document, press, resource_manager, tmp_path):
    resource_manager.external_assets.set_project_root(tmp_path)
    target = {"hud": None}
    panel = _panel(
        document, [target], _field("hud", "ui_document"),
        resource_catalog=InspectorResourceCatalog(resource_manager),
    )
    assert panel.field_widgets["hud"].combo.selected_text == "(None)"
    press(panel.field_widgets["hud"].create_button)
    created, = resource_manager.iter_runtime_assets("ui")
    assert target["hud"] == {"uuid": created.uuid, "name": created.name}
    assert panel.field_widgets["hud"].combo.selected_text == created.name
    panel.field_widgets["hud"].combo.selected_index = 0
    assert target["hud"] is None
    panel.field_widgets["hud"].combo.selected_index = 1
    assert target["hud"] == {"uuid": created.uuid, "name": created.name}


@pytest.fixture
def audio_engine(player_runtime):
    from termin.audio import AudioEngine

    engine = AudioEngine()
    assert engine.initialize(no_device=True)
    yield engine
    engine.shutdown()


def _inspect_component(document, entity, **options):
    stack = UndoStack()
    inspector = EntityInspectorController(undo_handler=stack.push)
    inspector.set_scene(entity.scene)
    inspector.set_target(entity)
    panel = build_native_inspector_fields(document, inspector.fields, request_render=lambda: None, **options)
    assert document.add_root(panel.root.handle)
    panel.rebuild(inspector.select_component(0).fields)
    return panel, stack


def test_audio_source_preview_and_live_clip_selection(audio_engine, scene, document, press, resource_manager):
    from termin.audio import AudioSource
    from termin.default_assets.audio.asset import AudioClipAsset
    from termin.engine import SceneMode

    path = Path(__file__).resolve().parents[3] / "engine/termin-audio/tests/fixtures/tone.ogg"
    first, second = (AudioClipAsset.from_file(path, name) for name in ("first", "second"))
    for asset in (first, second):
        resource_manager.register_audio_clip_asset(asset.name, asset)
    entity = scene.create_entity("speaker")
    source = AudioSource(clip=first.clip, loop=True)
    entity.add_component(source)
    scene.set_mode(SceneMode.STOP)
    panel, stack = _inspect_component(document, entity, resource_catalog=InspectorResourceCatalog(resource_manager))

    def click(key):
        press(panel.field_widgets[key])

    def playing_channels():
        return [i for i in range(audio_engine.num_channels) if audio_engine.is_channel_playing(i)]

    saved = source.serialize_data()
    assert "play" not in saved and "stop" not in saved
    click("play")
    assert source.is_playing and not scene.is_playing
    assert source.serialize_data() == saved
    panel.field_widgets["volume"].value = 0.5
    scene.editor_update(0.01)
    slot, = playing_channels()
    assert audio_engine.get_channel_volume(slot) == pytest.approx(0.5)
    click("stop")
    assert not source.is_playing and not source.active_in_editor
    click("play")
    scene.set_mode(SceneMode.INACTIVE)
    assert not source.is_playing and not source.is_paused

    scene.set_mode(SceneMode.PLAY)
    scene.update(0.01)
    assert not source.is_playing
    click("play")
    panel.field_widgets["clip"].combo.selected_index = 2
    assert source.is_playing and source.clip.uuid == second.uuid and second.is_loaded
    assert len(playing_channels()) == 1
    stack.undo()
    assert source.is_playing and source.clip.uuid == first.uuid
    panel.refresh()
    panel.field_widgets["clip"].combo.selected_index = 0
    assert source.clip is None and not source.is_playing
    panel.field_widgets["clip"].combo.selected_index = 1
    assert source.clip.uuid == first.uuid and not source.is_playing
    click("play")
    assert source.is_playing
    click("stop")
    assert not source.is_playing


def test_native_inspector_list_reorder_remove_and_undo(scene, document, press):
    from termin.scene import PythonComponent, publish_python_component

    class InspectorListProbe(PythonComponent):
        inspect_fields = {"items": InspectField("items", "Items", "list[string]")}

    publish_python_component(InspectorListProbe, owner="termin-app-tests")
    entity = scene.create_entity("list")
    target = InspectorListProbe()
    target.items = ["a", "b", "c"]
    entity.add_component(target)
    panel, stack = _inspect_component(document, entity)

    for action, expected in (("up", ["b", "a", "c"]), ("remove", ["a", "c"])):
        controls = panel.field_widgets["items"]
        assert controls.list_widget.select(1)
        press(controls.move_up_button if action == "up" else controls.remove_button)
        assert target.items == expected
        stack.undo()
        assert target.items == ["a", "b", "c"]
        panel.refresh()


def test_native_inspector_specialized_choice_presenters(document):
    from termin.navmesh.settings import AgentType, NavigationSettingsManager

    navigation = NavigationSettingsManager()
    navigation.settings.agent_types = [AgentType("Human"), AgentType("Vehicle")]
    clips = ({"name": "Walk"}, SimpleNamespace(name=lambda: "Run"), {"name": "Walk"}, {"name": ""})
    choices = InspectorSpecialChoices(
        navigation_settings=lambda: navigation,
        target_clips=lambda _: clips,
    )
    assert choices.choices("unknown", ()) is None
    target = dict(agent="Human", area=63, clip="Run")
    panel = _panel(
        document, [target],
        _field("agent", "agent_type"),
        _field("area", "navmesh_area"),
        _field("clip", "clip_selector"),
        special_choices=choices,
    )
    agents = panel.field_widgets["agent"]
    assert [agents.item_text(i) for i in range(agents.item_count)] == ["Human", "Vehicle"]
    areas = panel.field_widgets["area"]
    assert areas.item_count == 64
    assert areas.item_text(0) == "0: Walkable"
    assert areas.selected_text == "63: Area 63"
    clip_combo = panel.field_widgets["clip"]
    assert [clip_combo.item_text(i) for i in range(clip_combo.item_count)] == ["(none)", "Run", "Walk"]
    for key, initial, new in (("agent", 0, 1), ("area", 63, 0), ("clip", 1, 0)):
        combo = panel.field_widgets[key]
        assert combo.selected_index == initial
        combo.selected_index = new
    assert target == dict(agent="Vehicle", area=0, clip="")


def test_native_inspector_slider_and_interval_slider_edits(text_document):
    document = text_document
    target = dict(fill_percent=25, coordinate=[2, -5, 10])
    panel = _panel(
        document, [target],
        _field("fill_percent", "slider", min=0, max=100),
        _field("coordinate", "interval_slider", step=0.1),
    )
    document.layout_roots(Rect(0, 0, 420, 180))
    panel.field_widgets["fill_percent"].value = 42.4
    assert target["fill_percent"] == 42

    interval = panel.field_widgets["coordinate"]
    bounds = interval.value.widget.bounds
    assert bounds.height == pytest.approx(52)
    assert interval.minimum.widget.bounds.y >= bounds.y + bounds.height + 3

    pointer = PointerEvent()
    pointer.y = bounds.y + 35

    def drag(event_type, offset):
        pointer.type = event_type
        pointer.x = bounds.x + offset
        assert document.dispatch_pointer_event(pointer) == EventResult.Handled
        assert panel.field_widgets["coordinate"] is interval

    drag(PointerEventType.Down, 60)
    after_down = target["coordinate"][0]
    drag(PointerEventType.Move, 260)
    assert target["coordinate"][0] > after_down
    drag(PointerEventType.Up, 260)

    interval.value.value = 7
    assert target["coordinate"] == [7, -5, 10]
    interval.minimum.value = 8
    assert target["coordinate"] == [8, 8, 10]
    interval.maximum.value = 6
    assert target["coordinate"] == [8, 8, 8]


def test_native_inspector_vec3_list_add_edit_reorder_and_remove(scene, document, press):
    entity = scene.create_entity("line")
    line = entity.add_component_by_name("LineRenderer")
    original = [[1, 2, 3], [4, 5, 6]]
    line.set_field("points", original)
    panel, stack = _inspect_component(document, entity)

    controls = panel.field_widgets["points"]
    assert controls.list_widget.select(0)
    controls.coordinate_boxes[1].value = 7.5
    edited = [[1, 7.5, 3], [4, 5, 6]]
    assert line.get_field("points") == edited

    added = [*edited, [0, 0, 0]]
    moved = [edited[0], added[-1], edited[1]]
    press(controls.add_button)
    assert line.get_field("points") == added
    controls = panel.field_widgets["points"]
    assert controls.list_widget.select(2)
    press(controls.move_up_button)
    assert line.get_field("points") == moved
    controls = panel.field_widgets["points"]
    assert controls.list_widget.select(1)
    press(controls.remove_button)
    assert line.get_field("points") == edited

    for previous in (moved, added, edited, original):
        assert stack.undo() is not None
        assert line.get_field("points") == previous
