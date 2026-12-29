"""Integration with SDK field commands and the native authoring scene."""

import json

import pytest

from termin.editor_core.editor_commands import AddComponentCommand, AddEntityCommand, ScenePropertyEditCommand
from termin.editor_core.entity_inspector_model import EntityInspectorController
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides


LIGHT = FieldAddress("lamp", "LightComponent", "intensity")


@pytest.fixture
def night(tmp_path, scene):
    base = tmp_path / "Base.scene"
    base.write_text(json.dumps({"scene": {"uuid": "base", "entities": [{
        "name": "Lamp", "uuid": "lamp", "components": [
            {"type": "LightComponent", "source_id": "light", "data": {"intensity": 10}},
        ],
    }]}}), encoding="utf-8")
    root, = read_scene_chain(tmp_path, base)
    city = new_derived_document(tmp_path, "City.scene", root)
    layer = SceneOverrides("City").set(LIGHT, 20, kind="double", source_id="light")
    write_scene_document(city.with_overrides(layer.local))
    night = new_derived_document(tmp_path, "Night.scene", city)
    write_scene_document(night)
    session = SceneEditingSession(read_scene_chain(tmp_path, night.path))
    scene.uuid = night.uuid
    scene.load_from_data(session.project())
    session.attach(scene)
    return session


def inspector_for(session, stack, uid="lamp"):
    def push(command, merge=False):
        stack.push(session.wrap(command), merge=merge)

    inspector = EntityInspectorController(undo_handler=push)
    inspector.set_scene_override_handlers(session.query, lambda *args: push(session.field_action(*args)))
    inspector.set_scene(session.scene)
    inspector.set_target(session.scene.get_entity(uid))
    return inspector


@pytest.fixture
def lamp(night):
    stack = UndoStack()
    inspector = inspector_for(night, stack)
    inspector.select_component(0)
    return night, stack, inspector


def test_inspector_component_reset_and_pin_persist_only_top_layer(lamp):
    night, stack, inspector = lamp
    light = night.scene.get_entity("lamp").get_tc_component("LightComponent")
    path = night.document.path
    city = night.ancestors[-1]
    before = city.read_bytes()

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
    assert city.read_bytes() == before


def test_settings_edit_and_inspector_change_do_not_overwrite_each_other(lamp):
    night, stack, inspector = lamp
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


def test_failed_merge_leaves_old_undo_and_redo_intact(lamp, monkeypatch):
    night, stack, inspector = lamp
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


def test_local_child_edits_and_inherited_reset(lamp, tmp_path, open_scene_session):
    night, stack, inspector = lamp
    child = night.scene.get_entity("lamp").create_child("balcony")
    uid = child.uuid
    stack.push(night.wrap(AddEntityCommand(night.scene, child)))
    inspector.set_target(child)
    inspector.set_transform((1, 2, 3), (0, 0, 0), (1, 1, 1))
    inspector.add_component("LightComponent")
    inspector.select_component(0)
    inspector.fields.apply_value("intensity", 14.0, merge=True)
    assert night.query(uid, None, "transform.position") is None
    assert night.query(uid, "LightComponent", "intensity") is None
    patch = night.layer.local
    assert set(patch) == {"added_entities"}
    item, = patch["added_entities"]
    assert item["parent"] == "lamp"
    assert item["entity"]["pose"]["position"] == [1, 2, 3]
    assert item["entity"]["components"][0]["data"]["intensity"] == 14.0
    night.check_projection()
    for _ in range(4):
        stack.undo()
        night.check_projection()
    assert night.scene.get_entity(uid) is None and not night.dirty
    for _ in range(4):
        stack.redo()
        night.check_projection()
    assert night.layer.local == patch
    night.save(night.document.path)

    upper = new_derived_document(tmp_path, "Upper.scene", night.document)
    write_scene_document(upper)
    with open_scene_session(upper.path) as (session, stack):
        assert session.query(uid, None, "transform.position") == (False, [1, 2, 3], "Night.scene")
        assert session.query(uid, "LightComponent", "intensity") == (False, 14.0, "Night.scene")
        inspector = inspector_for(session, stack, uid)
        inspector.set_transform((4, 5, 6), (0, 0, 0), (1, 1, 1))
        assert session.layer.local == {"entities": {uid: {"fields": {"transform.position": [4, 5, 6]}}}}
        stack.push(session.field_action(uid, None, "transform.position", reset=True))
        assert tuple(session.scene.get_entity(uid).transform.local_pose().lin) == (1, 2, 3)
        assert not session.dirty


@pytest.mark.parametrize("existing", [False, True])
def test_added_component_undo_includes_only_its_new_dependencies(lamp, existing):
    night, stack, inspector = lamp
    if existing:
        inspector.add_component("MeshComponent")
    previous = night.layer.local
    inspector.add_component("MeshRenderer")
    records = night.layer.local["entities"]["lamp"]["added_components"]
    assert [it["type"] for it in records] == ["MeshComponent", "MeshRenderer"]
    stack.undo()
    assert night.layer.local == previous
    assert (night.scene.get_entity("lamp").get_tc_component("MeshComponent") is not None) == existing
    night.check_projection()
    stack.redo()
    night.check_projection()
    assert night.layer.local["entities"]["lamp"]["added_components"] == records
    night.save(night.document.path)


def test_addition_cannot_absorb_unrecorded_changes(night):
    lamp = night.scene.get_entity("lamp")
    lamp.name = "Unrecorded"
    with pytest.raises(ValueError, match="Unrecorded"):
        night.wrap(AddComponentCommand(lamp, "MeshRenderer")).do()
    assert [ref.source_type for ref in lamp.tc_components] == ["LightComponent"]
    assert not night.dirty
    with pytest.raises(ValueError, match="Unrecorded"):
        night.save(night.document.path)


def test_editor_refuses_auto_recreation_of_suppressed_dependency(lamp):
    night, _, inspector = lamp
    inspector.add_component("MeshRenderer")
    mesh = night.scene.get_entity("lamp").get_tc_component("MeshComponent")
    night.layer = night.layer.set(FieldAddress("lamp", "MeshComponent", "suppressed"), True,
                                  source_id=mesh.source_id)
    with pytest.raises(ValueError, match="missing required component MeshComponent"):
        night.project()


def test_undo_cannot_capture_unrecorded_changes_inside_added_branch(night):
    stack = UndoStack()
    child = night.scene.get_entity("lamp").create_child("local")
    stack.push(night.wrap(AddEntityCommand(night.scene, child)))
    child.name = "unrecorded"
    with pytest.raises(ValueError, match="Unrecorded"):
        stack.undo()
    assert child.valid() and child.name == "unrecorded" and stack.can_undo
    child.name = "local"
    stack.undo()
    assert not night.dirty


def test_review_records_explicit_fields_as_one_undoable_change(night, tmp_path):
    originals = [path.read_bytes() for path in night.ancestors]
    stack = UndoStack()
    stack.push(night.field_action("lamp", None, "transform.scale", reset=False))
    pinned = night.layer
    lamp = night.scene.get_entity("lamp")
    light = lamp.get_tc_component("LightComponent")
    light.set_field_checked("intensity", 42.5)
    lamp.name = "Night lamp"
    night.scene.time_scale = 0.5
    review = night.review_projection()
    assert not review.unsupported
    assert review.edits == {
        LIGHT: 42.5,
        FieldAddress("lamp", None, "name"): "Night lamp",
        FieldAddress("", None, "time_scale"): 0.5,
    }
    assert "lamp/LightComponent.intensity" in review.details
    assert night.layer is pinned
    stack.push(night.record_action(review))
    night.check_projection()
    assert len(stack) == 2
    stack.undo()
    assert night.layer is pinned
    assert lamp.name == "Lamp" and light.require_field("intensity") == 20
    assert night.scene.time_scale == 1
    night.check_projection()
    stack.redo()
    night.check_projection()
    night.save(night.document.path)
    saved = night.document.path.read_bytes()
    night.save(night.document.path)
    assert night.document.path.read_bytes() == saved
    assert [path.read_bytes() for path in night.ancestors] == originals
    reopened = SceneEditingSession(read_scene_chain(tmp_path, night.document.path))
    data = reopened.project()
    assert data["time_scale"] == 0.5
    assert data["entities"][0]["name"] == "Night lamp"
    assert data["entities"][0]["components"][0]["data"]["intensity"] == 42.5
    assert reopened.layer.local["entities"]["lamp"]["fields"]["transform.scale"] == [1, 1, 1]


def test_review_ignores_only_editor_state_and_suppressed_objects(night):
    night.scene.set_metadata({"termin": {"editor": {
        "entities_data": {"camera": "free"}, "viewport_camera_name": "Camera",
    }}})
    night.scene.name = "Editor window"
    assert night.review_projection() is None
    night.save(night.document.path)
    assert night.document.overrides == {}
    night.suppression_action("lamp", None, True).do()
    night.scene.set_metadata({})
    assert night.scene.get_entity("lamp") is None
    night.check_projection()
    night.scene.set_metadata({"termin": {"editor": {"custom": 9}}})
    review = night.review_projection()
    assert review.unsupported and not review.edits
    assert "scene.metadata.termin.editor.custom" in review.details
    with pytest.raises(ValueError, match="Unrecorded"):
        night.save(night.document.path)


def test_discard_restores_values_and_retains_pins_and_history(night):
    stack = UndoStack()
    stack.push(night.field_action("lamp", "LightComponent", "intensity", reset=False))
    pinned = night.layer
    lamp = night.scene.get_entity("lamp")
    light = lamp.get_tc_component("LightComponent")
    light.set_field_checked("intensity", 31.0)
    lamp.visible = False
    review = night.review_projection()
    night.discard_fields(review)
    assert night.layer is pinned
    assert lamp.visible and light.require_field("intensity") == 20
    night.check_projection()
    stack.undo()
    night.check_projection()
    assert not night.dirty


def test_review_rejects_stale_values_and_does_not_absorb_added_objects(night):
    lamp = night.scene.get_entity("lamp")
    lamp.name = "Direct"
    review = night.review_projection()
    command = night.record_action(review)
    extra = night.scene.create_entity("Unrecorded")
    with pytest.raises(ValueError, match="changed during review"):
        command.do()
    with pytest.raises(ValueError, match="changed during review"):
        night.discard_fields(review)
    assert not night.dirty
    review = night.review_projection()
    assert review.unsupported
    assert len(review.changes) == 2 and "lamp.name" in review.details and extra.uuid in review.details
    with pytest.raises(ValueError, match="Unsupported"):
        night.record_action(review)
    assert night.scene.get_entity(extra.uuid) is not None
    assert not night.dirty


def test_review_does_not_infer_structure_or_misattribute_reordered_fields(night):
    child = night.scene.create_entity("Child")
    night.wrap(AddEntityCommand(night.scene, child)).do()
    child.sibling_index = 0
    child.name = "Renamed"
    lamp = night.scene.get_entity("lamp")
    lamp.remove_component_ref(lamp.get_tc_component("LightComponent"))
    review = night.review_projection()
    assert review.unsupported
    assert review.edits == {FieldAddress(child.uuid, None, "name"): "Renamed"}
    assert f"{child.uuid}.after" in review.details
    assert "lamp/LightComponent" in review.details and "removed component" in review.details
    staged = night.reproject(review, keep_fields=True)
    lamp_record, child_record = staged.project()["entities"]
    assert lamp_record["components"][0]["source_id"] == "light"
    assert child_record["name"] == "Renamed"


def test_failed_discard_does_not_make_unrecorded_fields_look_clean(night, monkeypatch):
    lamp = night.scene.get_entity("lamp")
    lamp.name = "Before discard"
    lamp.visible = False
    original = night._write_live

    def reject_visible(address, value):
        if address.field == "visible" and value:
            raise RuntimeError("rejected visible")
        original(address, value)

    monkeypatch.setattr(night, "_write_live", reject_visible)
    review = night.review_projection()
    with pytest.raises(RuntimeError, match="rejected visible"):
        night.discard_fields(review)
    assert lamp.name == "Before discard" and not lamp.visible
    assert night.review_projection().changes == review.changes
    assert not night.dirty
