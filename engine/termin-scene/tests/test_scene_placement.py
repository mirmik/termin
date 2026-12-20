"""Placement uses the complete document, including suppressed branches and components."""

from copy import deepcopy
import json

import pytest

from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides, resolve_scene_chain

PARENT = FieldAddress("lamp", None, "parent")
AFTER = FieldAddress.after("lamp")
HOUSE = FieldAddress("house", None, "suppressed")
SHADE = FieldAddress("shade", None, "suppressed")
ORDER = FieldAddress.after("lamp", "Glow")


def component(name):
    return {"type": name, "source_id": name.lower(), "data": {"after": 1}}


def city():
    return ResolvedSceneDocument({"uuid": "city", "entities": [
        {"uuid": "park"},
        {"uuid": "house", "children": [
            {"uuid": "door"},
            {"uuid": "lamp", "children": [{"uuid": "shade"}],
             "components": [component(name) for name in ("Stand", "Bulb", "Glow")]},
            {"uuid": "roof"},
        ]},
        {"uuid": "road"},
    ]}, "A")


def ids(records):
    return [node["uuid"] for node in records]


def names(doc):
    return [item["type"] for item in doc.entities["lamp"]["components"]]


def test_placement_is_explicit_and_independently_resettable():
    base = city()
    b = SceneOverrides("B").set(AFTER, None)
    assert b.local == {"entities": {"lamp": {"placement": {"after": None}}}}
    assert not b.contains(PARENT)
    assert b.apply(base).value(PARENT) == "house"
    assert ids(b.apply(base).entities["house"]["children"]) == ["lamp", "door", "roof"]
    c = SceneOverrides("C").set(PARENT, None).set(AFTER, "house")
    moved = (c * b).apply(base)
    assert moved.value(PARENT) is None and moved.value(AFTER) == "house"
    assert moved.origin(PARENT) == moved.origin(AFTER) == "C"
    assert ids(moved.data["entities"]) == ["park", "house", "lamp", "road"]
    assert ids(moved.entities["house"]["children"]) == ["door", "roof"]
    assert ids(c.reset(AFTER).apply(base).data["entities"]) == ["park", "house", "road", "lamp"]
    reset = (c * b).reset(AFTER).reset(PARENT)
    assert reset.local == {}
    assert reset.apply(base).data == b.apply(base).data
    assert reset.apply(base).origin(AFTER) == "B"
    assert SceneOverrides("C").set(PARENT, "house").apply(base).data == base.data


def test_local_parent_and_anchor_chains_are_resolved_together():
    layer = SceneOverrides("B").add_entity({"uuid": "seat2"}, "balcony").add_entity({"uuid": "seat1"}, None)
    layer = layer.add_entity({"uuid": "balcony"}, "house").set(FieldAddress("seat1", None, "parent"), "balcony")
    layer = layer.set(FieldAddress.after("seat2"), "seat1").set(FieldAddress.after("seat1"), "lamp")
    layer = layer.set(FieldAddress.after("balcony"), None).set(PARENT, "balcony").set(AFTER, None)
    doc = layer.apply(city())
    assert ids(doc.entities["house"]["children"]) == ["balcony", "door", "roof"]
    assert ids(doc.entities["balcony"]["children"]) == ["lamp", "seat1", "seat2"]
    assert layer.local["added_entities"][1] == {"parent": "balcony", "entity": {"uuid": "seat1"}, "after": "lamp"}
    assert "after" not in doc.entities["seat1"]
    assert set(layer.local["entities"]) == {"lamp"}
    assert not layer.reset(FieldAddress.after("seat1")).contains(FieldAddress.after("seat1"))
    with pytest.raises(ValueError, match="requires parent"):
        layer.reset(FieldAddress("seat1", None, "parent"))
    returned = SceneOverrides("C").set(PARENT, "house").apply(doc)
    assert ids(returned.entities["house"]["children"]) == ["balcony", "door", "roof", "lamp"]
    assert ids(returned.entities["balcony"]["children"]) == ["seat1", "seat2"]


def test_cycle_check_sees_final_parents_not_transient_tree():
    b = SceneOverrides("B").set(FieldAddress("house", None, "parent"), "lamp").set(PARENT, None)
    result = b.apply(city())
    assert result.parents["house"] == "lamp" and result.parents["lamp"] is None
    assert ids(result.entities["lamp"]["children"]) == ["shade", "house"]


def test_siblings_moved_together_keep_order_from_immediate_base():
    base = SceneOverrides("B").set(AFTER, None).apply(city())
    move = SceneOverrides("C").set(FieldAddress("door", None, "parent"), None).set(PARENT, None)
    result = move.add_entity({"uuid": "bench"}, None).apply(base)
    assert ids(result.data["entities"]) == ["park", "house", "road", "lamp", "door", "bench"]


def test_all_groupings_preserve_placement_visibility_and_editor_boundary():
    base = city()
    a = SceneOverrides("B").set(HOUSE, True).set(SHADE, True).add_entity({"uuid": "balcony"}, "house")
    b = SceneOverrides("C").set(PARENT, "balcony").set(ORDER, None, source_id="glow")
    c = SceneOverrides("D").set(PARENT, None).set(AFTER, "house")
    d = SceneOverrides("E").set(HOUSE, False).set(FieldAddress.after("road"), "park")
    hidden = (b * a).apply(base)
    assert ids(hidden.to_scene_data("C")["entities"]) == ["park", "road"]
    outside = c.apply(hidden)
    assert ids(outside.data["entities"]) == ["park", "house", "lamp", "road"]
    assert ids(outside.to_scene_data("D")["entities"]) == ["park", "lamp", "road"]
    expected = d.apply(outside)
    assert ids(expected.data["entities"]) == ["park", "road", "house", "lamp"]
    assert expected.to_scene_data("E")["entities"][-1]["children"] == []
    assert expected.suppressed == {("shade", None)}
    assert names(expected) == ["Glow", "Stand", "Bulb"]
    for group in (d*(c*(b*a)), d*((c*b)*a), (d*c)*(b*a), (d*(c*b))*a, ((d*c)*b)*a):
        result = group.apply(base)
        assert group.local == d.local
        assert result.data == expected.data and result.parents == expected.parents
        assert result.origins == expected.origins and result.owners == expected.owners
        assert result.suppressed == expected.suppressed and not result.diagnostics
        assert result.to_scene_data("E") == expected.to_scene_data("E")
        assert group.reset(HOUSE).apply(base).value(HOUSE)


def test_component_order_is_independent_of_payload_and_suppression():
    data_field = FieldAddress("lamp", "Glow", "after")
    b = SceneOverrides("B").set(ORDER, None, source_id="glow")
    assert b.reset(ORDER).local == {}
    b = b.set(data_field, 5, source_id="glow", kind="int")
    b = b.set(FieldAddress("lamp", "Stand", "suppressed"), True, source_id="stand")
    added = FieldAddress.after("lamp", "Lens")
    b = b.add_component("lamp", component("Lens")).set(added, "stand", source_id="lens")
    result = b.apply(city(), lambda *_: "int")
    assert names(result) == ["Glow", "Stand", "Lens", "Bulb"]
    assert result.value(ORDER) is None and result.value(added) == "stand"
    assert result.value(data_field) == 5 and not result.diagnostics
    assert b.local["entities"]["lamp"]["added_components"][0]["after"] == "stand"
    assert "after" not in result.components["lamp", "Lens"]
    visible = result.to_scene_data("B")["entities"][1]["children"][1]["components"]
    assert [r["type"] for r in visible] == ["Glow", "Lens", "Bulb"]
    assert names(b.reset(added).apply(city())) == ["Glow", "Stand", "Bulb", "Lens"]
    local = SceneOverrides("B").add_entity({"uuid": "lamp", "components": [component("Stand"), component("Glow")]}, None)
    local = local.set(ORDER, None, source_id="glow")
    assert names(local.apply(ResolvedSceneDocument({}, "A"))) == ["Glow", "Stand"]
    assert local.reset(ORDER).local.keys() == {"added_entities"}


def test_missing_anchor_keeps_intent_and_never_uses_another_list():
    b = SceneOverrides("B").set(AFTER, "roof").set(ORDER, "stand", source_id="glow")
    changed = city().data
    changed["entities"].append(changed["entities"][1]["children"].pop())
    changed["entities"][1]["children"][1]["components"][0]["source_id"] = "new-stand"
    result = b.apply(ResolvedSceneDocument(changed, "new"))
    assert result.data == changed
    assert {issue.address for issue in result.diagnostics} == {AFTER, ORDER}
    assert all(issue.source == "B" and "anchor" in issue.reason for issue in result.diagnostics)
    restored = b.apply(city())
    assert not restored.diagnostics
    assert ids(restored.entities["house"]["children"]) == ["door", "roof", "lamp"]
    assert names(restored) == ["Stand", "Glow", "Bulb"]
    stale = SceneOverrides("B").set(ORDER, None, source_id="old").apply(city())
    assert stale.data == city().data and "source_id" in stale.diagnostics[0].reason
    orphan = SceneOverrides("B").set(PARENT, "missing").set(AFTER, None).apply(city())
    assert orphan.data == city().data and orphan.diagnostics[0].address == PARENT
    moved = SceneOverrides("B").set(PARENT, None).set(AFTER, "roof").apply(city())
    assert ids(moved.data["entities"]) == ["park", "house", "road", "lamp"]
    assert moved.diagnostics[0].address == AFTER


def test_replacement_does_not_inherit_the_old_order_or_suppression():
    hide = FieldAddress("lamp", "Glow", "suppressed")
    layer = SceneOverrides("B").set(ORDER, None, source_id="old").set(hide, True, source_id="old")
    result = layer.apply(city())
    assert {issue.address for issue in result.diagnostics} == {ORDER, hide}
    assert {issue.reason for issue in result.diagnostics} == {"changed source_id (expected 'old', actual 'glow')"}
    assert not result.suppressed and result.data == city().data
    missing = layer.apply(ResolvedSceneDocument({}, "A"))
    issue, = missing.diagnostics
    assert issue.address == ORDER and issue.reason == "missing entity"


@pytest.mark.parametrize(("layer", "reason"), [
    (SceneOverrides("B").set(PARENT, "shade"), "cycle"),
    (SceneOverrides("B").set(PARENT, "new").add_entity({"uuid": "new"}, "lamp"), "cycle"),
    (SceneOverrides("B").set(AFTER, "lamp"), "cycle"),
    (SceneOverrides("B").set(AFTER, "door").set(FieldAddress.after("door"), "lamp"), "cycle"),
    (SceneOverrides("B").set(AFTER, None).set(FieldAddress.after("door"), None), "ambiguous"),
    (SceneOverrides("B").set(AFTER, "roof").set(FieldAddress.after("door"), "roof"), "ambiguous"),
    (SceneOverrides("B").set(AFTER, "lost").set(FieldAddress.after("door"), "lost"), "ambiguous"),
    (SceneOverrides("B").set(ORDER, "bulb", source_id="glow")
     .set(FieldAddress.after("lamp", "Bulb"), "glow", source_id="bulb"), "cycle"),
    (SceneOverrides("B").set(ORDER, None, source_id="glow")
     .set(FieldAddress.after("lamp", "Bulb"), None, source_id="bulb"), "ambiguous"),
    (SceneOverrides("B").set(ORDER, None, source_id="glow")
     .add_component("lamp", {"type": "Copy", "source_id": "stand", "data": {}}), "ambiguous"),
    (SceneOverrides("B", {"entities": {"lamp": {"placement": {"before": "road"}}}}), "unsupported"),
    (SceneOverrides("B").set(PARENT, False), "identifier"),
    (SceneOverrides("B").set(AFTER, ""), "identifier"),
    (SceneOverrides("B").set(FieldAddress.after("missing"), []), "identifier"),
    (SceneOverrides("B").add_entity({"uuid": "bench", "after": "lamp"}, None), "beside"),
])
def test_bad_structure_never_publishes_partial_graph(layer, reason):
    base = city()
    before = deepcopy(base.data)
    with pytest.raises(ValueError, match=reason):
        layer.set(HOUSE, True).apply(base)
    assert base.data == before and not base.suppressed and not base.origins


def test_file_chain_moves_branch_out_of_suppressed_house(tmp_path):
    base = tmp_path / "A.scene"
    data = city().data
    data["entities"][1]["children"][1]["components"] = []
    base.write_text(json.dumps({"scene": data}))
    a, = read_scene_chain(tmp_path, base)
    b = new_derived_document(tmp_path, "B.scene", a)
    write_scene_document(b.with_overrides(SceneOverrides("B").set(HOUSE, True).local))
    c = new_derived_document(tmp_path, "C.scene", b)
    patch = SceneOverrides("C").set(PARENT, None).set(AFTER, "house")
    write_scene_document(c.with_overrides(patch.local))
    result = resolve_scene_chain(read_scene_chain(tmp_path, c.path))
    assert json.loads(c.path.read_text())["derived_scene"]["overrides"] == patch.local
    scene = TcScene.create("city", c.uuid)
    try:
        scene.load_from_data(result.to_scene_data(c.uuid))
        assert scene.get_entity("house") is None
        assert scene.get_entity("shade").parent.uuid == "lamp"
        assert ids(scene.serialize()["entities"]) == ["park", "lamp", "road"]
    finally:
        scene.destroy()
