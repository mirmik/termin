"""Suppressing an inherited prefab member changes only the projected bindings."""

from contextlib import contextmanager
import json

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core import scene_structure_command
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.prefab import PrefabAsset, PrefabInstanceState, PrefabOverrideValue
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def city(tmp_path):
    source = TcScene.create("Source")
    base = TcScene.create("Base", "base")
    try:
        house = source.create_entity("House")
        door = house.create_child("Door")
        handle = door.create_child("Handle")
        lamp = house.create_child("Lamp")
        for owner in (handle, lamp):
            owner.add_component_by_name("LightComponent")
        asset = PrefabAsset.from_entity(house)
        first = asset.instantiate(scene=base)
        asset.instantiate(scene=base)
        state = first.get_component(PrefabInstanceState)
        light = state.entity_for_source(lamp.uuid).get_tc_component("LightComponent")
        light.set_field_checked("intensity", 15.0)
        state.set_property_override(
            lamp.uuid, light.source_id, "intensity", "double", PrefabOverrideValue.from_python(15.0, "double"),
        )
        (tmp_path / "Base.scene").write_text(json.dumps({"scene": base.serialize()}))
        parent, = read_scene_chain(tmp_path, "Base.scene")
        for name in ("City", "Night"):
            parent = new_derived_document(tmp_path, f"{name}.scene", parent)
            write_scene_document(parent)

        @contextmanager
        def open_layer(name):
            session = SceneEditingSession(read_scene_chain(tmp_path, f"{name}.scene"))
            scene = TcScene.create(name, session.document.uuid)
            try:
                scene.load_from_data(session.project())
                session.attach(scene)
                yield session, UndoStack()
                session.check_projection()
            finally:
                scene.destroy()

        yield open_layer, door, handle, lamp
    finally:
        base.destroy()
        source.destroy()


def _payload(root):
    return root.get_tc_component("PrefabInstanceState").serialize_data()


def test_suppressed_mappings_are_instance_local_and_reversible_across_layers(city):
    open_layer, door, handle, lamp = city
    handle_sid = handle.get_tc_component("LightComponent").source_id
    lamp_sid = lamp.get_tc_component("LightComponent").source_id
    with open_layer("City") as (session, stack):
        first, second = session.scene.root_entities
        original, other = _payload(first), _payload(second)
        state = first.get_component(PrefabInstanceState)
        door_uid = state.entity_for_source(door.uuid).uuid
        handle_uid = state.entity_for_source(handle.uuid).uuid
        lamp_uid = state.entity_for_source(lamp.uuid).uuid
        stack.push(session.suppression_action(door_uid, None, True))
        assert state.mapping_valid and not state.entity_for_source(door.uuid).valid()
        assert not state.entity_for_source(handle.uuid).valid()
        assert not state.component_owner_for_source(handle_sid).valid()
        assert state.component_owner_for_source(lamp_sid).uuid == lamp_uid
        stack.undo()
        assert state.entity_for_source(handle.uuid).uuid == handle_uid
        assert _payload(first) == original
        stack.redo()
        stack.push(session.suppression_action(lamp_uid, "LightComponent", True))
        assert state.entity_for_source(lamp.uuid).uuid == lamp_uid
        assert not state.component_owner_for_source(lamp_sid).valid()
        assert state.property_override_count == 1
        stack.undo()
        assert state.component_owner_for_source(lamp_sid).uuid == lamp_uid
        stack.redo()
        assert _payload(second) == other
        assert session.view.document.components[first.uuid, "PrefabInstanceState"]["data"] == original
        session.save(session.document.path)

    with open_layer("Night") as (session, stack):
        first, second = session.scene.root_entities
        state = first.get_component(PrefabInstanceState)
        assert state.mapping_valid and state.property_override_count == 1
        assert not state.entity_for_source(door.uuid).valid()
        assert not state.component_owner_for_source(lamp_sid).valid()
        stack.push(session.suppression_action(lamp_uid, "LightComponent", False))
        stack.push(session.suppression_action(door_uid, None, False))
        assert state.entity_for_source(handle.uuid).uuid == handle_uid
        assert state.component_owner_for_source(handle_sid).uuid == handle_uid
        light = state.component_owner_for_source(lamp_sid).get_tc_component("LightComponent")
        assert light.require_field("intensity") == 15
        assert _payload(first) == original and _payload(second) == other
        stack.undo()
        assert not state.entity_for_source(door.uuid).valid()
        stack.redo()
        assert _payload(first) == original


def test_binding_rollback_does_not_accept_unrelated_state_changes(city, monkeypatch):
    open_layer, door, _, _ = city
    with open_layer("City") as (session, stack):
        first, _ = session.scene.root_entities
        state = first.get_component(PrefabInstanceState)
        door_uid = state.entity_for_source(door.uuid).uuid
        original = _payload(first)
        remove = scene_structure_command._remove

        def remove_and_edit(scene, address):
            remove(scene, address)
            state.discard_all_property_overrides()

        monkeypatch.setattr(scene_structure_command, "_remove", remove_and_edit)
        with pytest.raises(ValueError, match="Unexpected structural change"):
            stack.push(session.suppression_action(door_uid, None, True))
        assert not stack.can_undo and not session.dirty
        assert state.entity_for_source(door.uuid).uuid == door_uid
        assert state.property_override_count == 0
        with pytest.raises(ValueError, match="Unrecorded"):
            session.check_projection()
        first.get_tc_component("PrefabInstanceState").deserialize_data(original, session.scene)


def test_suppression_uses_bindings_after_moving_a_member_to_another_house(city):
    open_layer, door, handle, _ = city
    with open_layer("City") as (session, stack):
        first, second = session.scene.root_entities
        original, other = _payload(first), _payload(second)
        first_state = first.get_component(PrefabInstanceState)
        door_uid = first_state.entity_for_source(door.uuid).uuid
        second_uid = second.uuid
        stack.push(session.move_entity_action(door_uid, second_uid))
        stack.push(session.suppression_action(second_uid, None, True))
        assert not first_state.entity_for_source(door.uuid).valid()
        assert not first_state.entity_for_source(handle.uuid).valid()
        stack.undo()
        restored = session.scene.get_entity(second_uid)
        assert restored.get_component(PrefabInstanceState).mapping_valid
        assert _payload(restored) == other and _payload(first) == original
        assert first_state.entity_for_source(door.uuid).parent.uuid == second_uid


@pytest.mark.parametrize(("component", "reason"), [
    ({"type": "Constraint", "data": {"targets": [{"uuid": "hidden"}]}}, "missing referenced entity 'hidden'"),
    ({"type": "PrefabInstanceState", "data": {
        "source_entity_ids": ["one", "two"], "runtime_entities": [{"uuid": "root"}, {"uuid": "missing"}],
    }}, "missing referenced entity 'missing'"),
    ({"type": "PrefabInstanceState", "data": {
        "source_entity_ids": ["one"], "runtime_entities": [{"uuid": "root"}, {"uuid": "hidden"}],
    }}, "inconsistent source_entity_ids and runtime_entities"),
])
def test_suppression_still_rejects_broken_references_and_mappings(component, reason):
    data = {"entities": [{"uuid": "root", "components": [component]}, {"uuid": "hidden"}]}
    layer = SceneOverrides("City").set(FieldAddress("hidden", None, "suppressed"), True)
    resolved = layer.apply(ResolvedSceneDocument(data, "Base"))
    kinds = {"targets": "list[entity]", "runtime_entities": "list[entity]"}
    with pytest.raises(ValueError, match=reason):
        resolved.to_scene_data("City", kind_of=lambda name, field: kinds.get(field))
