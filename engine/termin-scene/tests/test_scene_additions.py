"""Composition and projection of local scene objects."""

from copy import deepcopy
import json

import pytest

from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides, resolve_scene_chain

POSITION = FieldAddress("balcony", None, "transform.position")
HIDE = FieldAddress("balcony", None, "suppressed")
INTENSITY = FieldAddress("house", "Lamp", "intensity")


def house():
    return ResolvedSceneDocument({"entities": [{"uuid": "house"}]}, "A")


def lamp():
    return {"type": "Lamp", "source_id": "stable", "data": {"intensity": 2}}


def balcony():
    return SceneOverrides("B").add_entity({
        "uuid": "balcony", "name": "Balcony", "children": [{"uuid": "rail", "name": "Rail"}],
    }, "house")


def test_grouping_keeps_ownership_and_changes_of_hidden_addition():
    b = balcony().set(POSITION, [1, 0, 0])
    c = SceneOverrides("C").set(POSITION, [2, 0, 0])
    d = SceneOverrides("D").set(HIDE, True)
    assert b.owns(POSITION) and not b.contains(POSITION)
    assert not (c * b).owns(POSITION) and (c * b).contains(POSITION)
    assert set(b.local) == {"added_entities"}
    assert b.apply(house()).value(POSITION) == [1, 0, 0]
    for group, base in ((d * (c * b), house()), ((d * c) * b, house()), (d, c.apply(b.apply(house())))):
        result = group.apply(base)
        assert result.origin(POSITION) == "C"
        assert result.origin(HIDE) == "D"
        assert result.owners["balcony", None] == "B"
        assert result.value(POSITION) == [2, 0, 0]
        assert result.entities["balcony"]["children"][0] is result.entities["rail"]
        assert result.to_scene_data("D")["entities"][0]["children"] == []
        restored = group.reset(HIDE).apply(base).to_scene_data("D")
        assert restored["entities"][0]["children"][0]["pose"]["position"] == [2, 0, 0]
    assert (c * b).reset(POSITION).apply(house()).origin(POSITION) == "B"


def test_regenerating_city_detaches_and_restores_subtree_without_changing_sources(tmp_path):
    path = tmp_path / "Base.scene"

    def generate(mint):
        entities = [{"uuid": "house", "name": "House"}] if mint else []
        path.write_text(json.dumps({"scene": {"uuid": "A", "entities": entities}}))

    generate(True)
    a, = read_scene_chain(tmp_path, path)
    b = new_derived_document(tmp_path, "City.scene", a)
    patch = balcony().local
    patch["added_entities"].reverse()  # A child may precede its local parent in the file.
    write_scene_document(b.with_overrides(patch))
    c = new_derived_document(tmp_path, "Night.scene", b)
    write_scene_document(c.with_overrides(SceneOverrides("C").set(POSITION, [3, 0, 0]).local))
    original = b.path.read_bytes(), c.path.read_bytes()
    for mint in (True, False, True):
        generate(mint)
        result = resolve_scene_chain(read_scene_chain(tmp_path, c.path))
        assert result.value(POSITION) == [3, 0, 0]
        assert result.entities["balcony"]["children"][0] is result.entities["rail"]
        scene = TcScene.create("city", c.uuid)
        try:
            scene.load_from_data(result.to_scene_data(c.uuid))
            if mint:
                assert not result.diagnostics
                assert scene.get_entity("rail").parent.uuid == "balcony"
                node = scene.get_entity("balcony")
                assert node.parent.uuid == "house"
                assert node.serialize()["pose"]["position"] == [3, 0, 0]
            else:
                assert result.data["entities"] == []
                assert scene.get_entity("rail") is None and scene.get_entity("balcony") is None
                issue, = result.diagnostics
                assert issue.address == FieldAddress("balcony", None, "parent")
                assert "house" in issue.reason and issue.source == str(b.path)
        finally:
            scene.destroy()
    assert original == (b.path.read_bytes(), c.path.read_bytes())


def test_component_on_inherited_entity_is_local_until_next_layer():
    record = lamp()
    b = SceneOverrides("B").add_component("house", record)
    edited = b.set(INTENSITY, 4, source_id="stable", kind="double")
    assert edited.owns(INTENSITY)
    assert record["data"]["intensity"] == 2
    assert b.apply(house()).value(INTENSITY) == 2
    payload = edited.local["entities"]["house"]
    assert set(payload) == {"added_components"}
    assert payload["added_components"][0]["data"]["intensity"] == 4
    c = SceneOverrides("C").set(INTENSITY, 7, source_id="stable", kind="double")
    result = (c * edited).apply(house(), lambda *_: "double")
    assert result.value(INTENSITY) == 7 and result.origin(INTENSITY) == "C"
    assert result.owners["house", "Lamp"] == "B"
    assert (c * edited).reset(INTENSITY).apply(house()).origin(INTENSITY) == "B"
    replacement = deepcopy(record)
    replacement["source_id"] = "replacement"
    changed = SceneOverrides("B").add_component("house", replacement)
    stale = (c * changed).apply(house(), lambda *_: "double")
    assert stale.value(INTENSITY) == 2 and "source_id" in stale.diagnostics[0].reason
    detached = edited.apply(ResolvedSceneDocument({}, "A"))
    assert detached.diagnostics[0].address == FieldAddress("house", "Lamp", "added_components")
    assert not detached.components


@pytest.mark.parametrize(("layer", "reason"), [
    (balcony().add_entity({"uuid": "house"}, None), "duplicate entity UUID"),
    (balcony().add_entity({"uuid": "rail"}, "balcony"), "duplicate entity UUID"),
    (SceneOverrides("B").add_entity({"uuid": "x"}, "y").add_entity({"uuid": "y"}, "x"), "cycle"),
    (balcony().add_component("house", lamp()).add_component("house", lamp()), "duplicate component"),
    (balcony().add_component("rail", {"type": "Lamp", "data": {}}), "source_id"),
    (SceneOverrides("B", {"added_entities": [{"entity": {"uuid": "x"}}]}), "requires parent"),
    (SceneOverrides("B", {"added_entities": [{"parent": None, "entity": {"children": []}}]}), "flat"),
])
def test_bad_structure_does_not_change_base(layer, reason):
    base = house()
    with pytest.raises(ValueError, match=reason):
        layer.apply(base)
    assert base.data == house().data


def test_suppression_does_not_free_a_component_slot():
    base = house()
    b = SceneOverrides("B").add_component("house", lamp())
    hidden = b.set(FieldAddress("house", "Lamp", "suppressed"), True, source_id="stable")
    with pytest.raises(ValueError, match="duplicate component"):
        (SceneOverrides("C").add_component("house", lamp()) * hidden).apply(base)


def test_validate_typed_references_only_on_final_visible_graph():
    record = lamp()
    record["data"].update({"targets": [{"uuid": "balcony"}, "rail"], "title": "not-a-uuid"})
    b = balcony().add_component("house", record)
    c = SceneOverrides("C").set(HIDE, True)
    d = SceneOverrides("D").set(HIDE, False)

    def kind_of(name, field):
        return "list[entity]" if field == "targets" else "string"

    with pytest.raises(ValueError, match="missing referenced entity 'balcony'"):
        (c * b).apply(house()).to_scene_data("C", kind_of=kind_of)
    data = (d * c * b).apply(house()).to_scene_data("D", kind_of=kind_of)
    assert data["entities"][0]["components"][0] == record


def test_local_fields_have_one_writable_location():
    local = balcony().add_component("house", lamp())
    with pytest.raises(ValueError, match="invalid transform"):
        local.set(POSITION, [1, 2])
    with pytest.raises(ValueError, match="unknown entity field"):
        local.set(FieldAddress("balcony", None, "uuid"), "replacement")
    for address, value in ((INTENSITY, 4), (POSITION, [1, 0, 0])):
        patch = local.local
        changes = SceneOverrides("B").set(address, value, kind="double", source_id="stable")
        patch["entities"].setdefault(address.entity, {}).update(changes.local["entities"][address.entity])
        with pytest.raises(ValueError, match="edit local data directly"):
            SceneOverrides("B", patch).apply(house())
