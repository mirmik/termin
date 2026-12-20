"""Prefab properties belong to the scene layer that placed the instance."""

import json

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.editor_commands import AddEntityCommand, EntityPropertyEditCommand
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.prefab import PrefabAsset, PrefabInstanceState, PrefabOverrideValue
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def city(tmp_path):
    source = TcScene.create("Source")
    scene = TcScene.create("City")
    try:
        house = source.create_entity("House")
        window = house.create_child("Window")
        window.add_component_by_name("LightComponent")
        window.get_tc_component("LightComponent").set_field_checked("intensity", 10.)
        asset = PrefabAsset.from_entity(house)
        (tmp_path / "Base.scene").write_text(json.dumps({"scene": {"uuid": "base", "entities": []}}))
        base, = read_scene_chain(tmp_path, "Base.scene")
        doc = new_derived_document(tmp_path, "City.scene", base)
        write_scene_document(doc)
        session = SceneEditingSession((base, doc))
        scene.load_from_data(session.project())
        session.attach(scene)
        stack = UndoStack()
        instances = []
        for _ in range(2):
            root = asset.instantiate(scene=scene)
            stack.push(session.wrap(AddEntityCommand(scene, root)))
            instances.append(root.get_component(PrefabInstanceState))
        stack.clear()
        yield session, stack, window.uuid, *instances
    finally:
        scene.destroy()
        source.destroy()


def test_local_property_is_saved_in_instance_and_upper_field_does_not_change_it(city, tmp_path):
    session, stack, source, first, second = city
    window = first.entity_for_source(source)
    light = window.get_tc_component("LightComponent")
    address = FieldAddress(window.uuid, "LightComponent", "intensity")
    for value in (14., 15.):
        stack.push(session.edit_fields({address: value}, "Light"), merge=True)
    assert len(stack) == 1
    assert first.get_property_override(source, light.source_id, "intensity").to_python() == 15
    assert second.property_override_count == 0
    stack.undo()
    assert first.property_override_count == 0 and light.require_field("intensity") == 10
    session.check_projection()
    stack.redo()
    assert first.get_property_override(source, light.source_id, "intensity").to_python() == 15
    stack.push(session.wrap(EntityPropertyEditCommand(window, "name", "Window", "Side")))
    assert first.get_property_override(source, "", "name").to_python() == "Side"
    assert first.mapping_valid and second.property_override_count == 0
    assert set(session.layer.local) == {"added_entities"}
    session.save(session.document.path)

    upper = new_derived_document(tmp_path, "Night.scene", session.document)
    write_scene_document(upper)
    night = SceneEditingSession(read_scene_chain(tmp_path, upper.path))
    scene = TcScene.create("Night")
    try:
        scene.load_from_data(night.project())
        night.attach(scene)
        inherited = scene.get_entity(first.entity.uuid).get_component(PrefabInstanceState)
        assert inherited.property_override_count == 2
        night.edit_fields({address: 50.}, "Light").do()
        assert inherited.get_property_override(source, light.source_id, "intensity").to_python() == 15
        assert set(night.layer.local["entities"]) == {window.uuid}
        night.check_projection()
    finally:
        scene.destroy()


def test_review_and_discard_preserve_instance_metadata(city):
    session, stack, source, first, second = city
    window = first.entity_for_source(source)
    light = window.get_tc_component("LightComponent")
    window.name = "West"
    light.set_field_checked("intensity", 15.)
    stack.push(session.record_action(session.review_projection()))
    assert first.property_override_count == 2 and second.property_override_count == 0
    session.check_projection()
    stack.undo()
    assert first.property_override_count == 0 and window.name == "Window"
    stack.redo()
    assert first.get_property_override(source, light.source_id, "intensity").to_python() == 15
    light.set_field_checked("intensity", 70.)
    session.discard_fields(session.review_projection())
    assert light.require_field("intensity") == 15 and first.property_override_count == 2
    session.check_projection()


def test_local_transform_and_flags_use_prefab_wire_kinds(city):
    session, stack, source, first, second = city
    window = first.entity_for_source(source)
    fields = {
        "flags": ("uint64", "0x0000000000000010"),
        "layer": ("uint64", 2),
        "visible": ("bool", False),
        "transform.position": ("vec3", [1., 2., 3.]),
        "transform.rotation": ("quat", [0., 0., 1., 0.]),
        "transform.scale": ("vec3", [2., 2., 2.]),
    }
    edits = {FieldAddress(window.uuid, None, key): value for key, (_, value) in fields.items()}
    stack.push(session.edit_fields(edits, "Window"))
    session.check_projection()
    for field, (kind, value) in fields.items():
        assert first.get_property_override_kind(source, "", field) == kind
        assert first.get_property_override(source, "", field).to_python() == (16 if field == "flags" else value)
    assert second.property_override_count == 0
    stack.undo()
    assert first.property_override_count == 0
    session.check_projection()


@pytest.mark.parametrize("hide_root", [True, False])
def test_hidden_local_field_uses_full_instance_bindings(city, hide_root):
    session, stack, source, first, _ = city
    root = first.entity.uuid
    window = first.entity_for_source(source).uuid
    hidden = root if hide_root else window
    stack.push(session.suppression_action(hidden, None, True))
    stack.push(session.edit_fields({FieldAddress(window, None, "name"): "Side"}, "Rename"))
    session.check_projection()
    stack.push(session.suppression_action(hidden, None, None))
    restored = session.scene.get_entity(root).get_component(PrefabInstanceState)
    assert restored.mapping_valid and restored.entity_for_source(source).name == "Side"
    assert restored.get_property_override(source, "", "name").to_python() == "Side"
    for _ in range(3):
        stack.undo()
        session.check_projection()
    assert session.scene.get_entity(root).get_component(PrefabInstanceState).property_override_count == 0


def test_unrecorded_instance_metadata_is_not_overwritten(city):
    session, stack, source, first, second = city
    windows = [state.entity_for_source(source) for state in (first, second)]
    previous = session.layer
    first.set_property_override(source, "", "name", "string", PrefabOverrideValue.from_python("Other", "string"))
    with pytest.raises(ValueError, match="Unrecorded prefab override"):
        stack.push(session.edit_fields({FieldAddress(w.uuid, None, "name"): "Change" for w in windows}, "Rename"))
    assert all(w.name == "Window" for w in windows)
    assert first.get_property_override(source, "", "name").to_python() == "Other"
    assert second.property_override_count == 0 and session.layer is previous and not stack.can_undo
