"""Integration with SDK field commands and the native authoring scene."""

import json

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.editor_commands import ScenePropertyEditCommand
from termin.editor_core.entity_inspector_model import EntityInspectorController
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def night(tmp_path):
    base = tmp_path / "Base.scene"
    base.write_text(json.dumps({"scene": {"uuid": "base", "entities": [{
        "name": "Lamp", "uuid": "lamp", "components": [
            {"type": "LightComponent", "source_id": "light", "data": {"intensity": 10}},
        ],
    }]}}), encoding="utf-8")
    a, = read_scene_chain(tmp_path, base)
    b = new_derived_document(tmp_path, "City.scene", a)
    write_scene_document(b.with_overrides({"entities": {"lamp": {
        "components": {"LightComponent": {"source_id": "light", "fields": {
            "intensity": {"kind": "double", "value": 20},
        }}},
    }}}))
    c = new_derived_document(tmp_path, "Night.scene", b)
    write_scene_document(c)
    session = SceneEditingSession(read_scene_chain(tmp_path, c.path))
    scene = TcScene.create("night", c.uuid)
    try:
        scene.load_from_data(session.project())
        session.attach(scene)
        yield session
    finally:
        scene.destroy()


def inspector_for(session, stack):
    def push(command, merge=False):
        stack.push(session.wrap(command), merge=merge)

    def toggle(uid, component, field, reset):
        push(session.field_action(uid, component, field, reset))

    inspector = EntityInspectorController(undo_handler=push)
    inspector.set_scene_override_handlers(session.query, toggle)
    inspector.set_scene(session.scene)
    inspector.set_target(session.scene.get_entity("lamp"))
    inspector.select_component(0)
    return inspector


def test_inspector_component_reset_and_pin_persist_only_top_layer(night, tmp_path):
    stack = UndoStack()
    inspector = inspector_for(night, stack)
    light = night.scene.get_entity("lamp").get_tc_component("LightComponent")
    path = tmp_path / "Night.scene"
    before = (tmp_path / "City.scene").read_bytes()

    def intensity():
        return next(item for item in inspector.snapshot.overrides if item.field == "intensity")

    assert not intensity().local and intensity().base_value == 20
    assert intensity().base_source == "City.scene"
    inspector.toggle_scene_override(intensity())
    assert intensity().local and light.require_field("intensity") == 20
    inspector.fields.apply_value("intensity", 31.0, merge=True)
    inspector.fields.apply_value("intensity", 32.0, merge=True)
    assert len(stack) == 2
    stack.undo()
    assert light.require_field("intensity") == 20
    assert night.dirty
    stack.redo()
    night.save(path)
    record = json.loads(path.read_text())["derived_scene"]["overrides"]["entities"]["lamp"]
    assert record == {"components": {"LightComponent": {
        "source_id": "light", "fields": {"intensity": {"kind": "double", "value": 32}},
    }}}
    inspector.toggle_scene_override(intensity())
    assert light.require_field("intensity") == 20
    assert not intensity().local and night.layer.local == {}
    stack.undo()
    assert light.require_field("intensity") == 32
    assert not night.dirty
    assert (tmp_path / "City.scene").read_bytes() == before


def test_settings_edit_and_inspector_change_do_not_overwrite_each_other(night):
    stack = UndoStack()
    inspector = inspector_for(night, stack)
    stack.push(night.wrap(ScenePropertyEditCommand(night.scene, "time_scale", 1.0, 0.5)))
    assert night.query("", None, "time_scale") == (True, 1, "Base.scene")
    stack.push(night.field_action("", None, "time_scale", reset=True))
    assert night.scene.time_scale == 1
    assert not night.dirty
    stack.undo()
    assert night.scene.time_scale == 0.5
    inspector.set_transform((1, 2, 3), (0, 0, 0), (1, 1, 1))
    inspector.set_name("Blue lamp")
    assert night.layer.local == {
        "settings": {"time_scale": 0.5},
        "entities": {"lamp": {"fields": {"transform.position": [1, 2, 3], "name": "Blue lamp"}}},
    }
    night.check_projection()
    for _ in range(3):
        stack.undo()
    assert night.scene.time_scale == 1
    assert not night.dirty
    night.check_projection()


def test_failed_merge_leaves_old_undo_and_redo_intact(night, monkeypatch):
    stack = UndoStack()
    inspector = inspector_for(night, stack)
    inspector.set_transform((2, 0, 0), (0, 0, 0), (2, 2, 2))
    original = night._write_live

    def reject_scale(address, value):
        if address.field == "transform.scale" and value == [3, 3, 3]:
            raise RuntimeError("rejected value")
        original(address, value)

    monkeypatch.setattr(night, "_write_live", reject_scale)
    with pytest.raises(RuntimeError, match="rejected value"):
        inspector.set_transform((3, 0, 0), (0, 0, 0), (3, 3, 3))
    assert len(stack) == 1
    night.check_projection()
    stack.undo()
    stack.redo()
    assert night.scene.get_entity("lamp").transform.local_pose().lin.x == 2
    assert night.layer.local["entities"]["lamp"]["fields"]["transform.position"] == [2, 0, 0]
