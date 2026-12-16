from copy import deepcopy
from itertools import product
import json

import pytest

from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import (
    FieldAddress, ResolvedSceneDocument, SceneOverrides, resolve_scene_chain,
)

POS = FieldAddress("lamp", None, "transform.position")
HIDE = FieldAddress("lamp", None, "suppressed")
PARENT = FieldAddress("house", None, "suppressed")
LIGHT = FieldAddress("lamp", "LightComponent", "intensity")


def city():
    return {"uuid": "city", "entities": [{"uuid": "house", "name": "House", "children": [
        {"uuid": "lamp", "name": "Lamp", "pose": {"position": [1, 0, 0]},
         "enabled": False, "components": [
             {"type": "LightComponent", "source_id": "light", "data": {"intensity": 10}}]},
    ]}]}


def test_grouping_preserves_editor_boundary():
    data = city()
    before = deepcopy(data)
    a = ResolvedSceneDocument(data, "A")
    b = SceneOverrides("B").set(POS, [2, 0, 0])
    c = SceneOverrides("C").set(POS, [3, 0, 0])
    assert SceneOverrides("empty").apply(a).data == a.data
    for op, base in ((c, b.apply(a)), (c * b, a)):
        assert op.contains(POS)
        assert op.local == c.local
        assert op.apply(base).value(POS) == [3, 0, 0]
        reset = op.reset(POS)
        assert reset.local == {}
        assert not reset.contains(POS)
        assert reset.apply(base).origin(POS) == "B"
        assert reset.apply(base).value(POS) == [2, 0, 0]
        assert reset.set(POS, [2, 0, 0]).apply(base).origin(POS) == "C"
        assert op.apply(base).value(POS) == [3, 0, 0]
    assert data == before == a.data


def test_with_source_after_save_as_preserves_inherited_diagnostics_and_undo_snapshots():
    base = ResolvedSceneDocument({}, "Base.scene")
    city_layer = SceneOverrides("City.scene").set(POS, [1, 2, 3])
    night = SceneOverrides("Night.scene").set(LIGHT, 20, kind="double", source_id="light") * city_layer
    fork = night.with_source("Fork.scene")
    assert fork.local == night.local and fork.with_source("Fork.scene") is fork
    for layer, source in ((night, "Night.scene"), (fork, "Fork.scene")):
        issues = layer.apply(base).diagnostics
        assert [(issue.source, issue.address) for issue in issues] == [("City.scene", POS), (source, LIGHT)]
        resolved = layer.apply(ResolvedSceneDocument(city(), "Base.scene"), lambda *_: "double")
        assert resolved.origin(POS) == "City.scene" and resolved.origin(LIGHT) == source
    assert fork.reset(LIGHT).local == {} and night.contains(LIGHT)


def test_compose_all_groupings_including_hidden_fields():
    base = ResolvedSceneDocument(city(), "A")
    for flags in product((None, False, True), repeat=4):
        layers = []
        sequential = base
        for i, flag in enumerate(flags):
            patch = SceneOverrides(str(i))
            if i == 1:
                patch = patch.set(POS, [4, 5, 6])
            if flag is not None:
                patch = patch.set(HIDE, flag)
            layers.append(patch)
            sequential = patch.apply(sequential)
            sequential.to_scene_data("preview")
        d, c, b, a = reversed(layers)
        for group in (d*(c*(b*a)), d*((c*b)*a), (d*c)*(b*a), (d*(c*b))*a, ((d*c)*b)*a):
            result = group.apply(base)
            assert result.data == sequential.data
            assert result.origins == sequential.origins
            assert result.suppressed == sequential.suppressed
            assert result.to_scene_data("out") == sequential.to_scene_data("out")


def test_suppression_keeps_children_components_and_enabled_independent():
    hidden_component = FieldAddress("lamp", "LightComponent", "suppressed")
    base = ResolvedSceneDocument(city(), "A")
    b = SceneOverrides("B").set(PARENT, True).set(HIDE, True)
    c = SceneOverrides("C").set(HIDE, False).set(hidden_component, True, source_id="light")
    assert (c * b).apply(base).to_scene_data("C")["entities"] == []
    d = SceneOverrides("D").set(PARENT, False)
    projected = (d * c * b).apply(base).to_scene_data("D")
    lamp = projected["entities"][0]["children"][0]
    assert lamp["enabled"] is False
    assert lamp["components"] == []
    assert (d * c.reset(HIDE) * b).apply(base).to_scene_data("D")["entities"][0]["children"] == []
    assert c.reset(hidden_component).reset(HIDE).local == {}


@pytest.mark.parametrize(("change", "reason"), [
    ("absent", "missing entity"),
    ("component", "missing component (expected source_id 'light')"),
    ("source", "changed source_id (expected 'light', actual 'new')"),
    ("unstable", "missing source_id (expected 'light')"),
    ("type", "incompatible kind (expected 'double', actual 'float')"),
    ("unknown", "unknown component field (expected kind 'double')"),
    ("unavailable", "field kind unavailable (expected 'double')"),
    ("data", "missing serialized component field"),
])
def test_component_identity_and_kind_are_checked_even_when_hidden(change, reason):
    patch = SceneOverrides("B").set(LIGHT, 20, kind="double", source_id="light")
    hidden = SceneOverrides("C").set(PARENT, True)
    data = city()
    children = data["entities"][0]["children"]
    components = children[0]["components"]
    if change == "absent":
        children.clear()
    elif change == "component":
        components.clear()
    elif change == "source":
        components[0]["source_id"] = "new"
    elif change == "unstable":
        del components[0]["source_id"]
    elif change == "data":
        components[0]["data"].clear()

    def kind_of(name, field):
        return {"type": "float", "unknown": None}.get(change, "double")

    result = (hidden * patch).apply(ResolvedSceneDocument(data, "A"), None if change == "unavailable" else kind_of)
    issue, = result.diagnostics
    assert (issue.address, issue.source, issue.reason) == (LIGHT, "B", reason)
    assert result.data == data and result.to_scene_data("C")["entities"] == []
    restored = patch.apply(ResolvedSceneDocument(city(), "A"), lambda *_: "double")
    assert not restored.diagnostics and restored.value(LIGHT) == 20
    assert patch.reset(LIGHT).local == {}


@pytest.mark.parametrize("component", [None, "LightComponent"])
def test_missing_suppression_is_inert_but_lost_restoration_needs_a_decision(component):
    address = FieldAddress("lamp", component, "suppressed")
    hide = SceneOverrides("B").set(address, True, source_id="light")
    show = SceneOverrides("C").set(address, False, source_id="light")
    data = city()
    children = data["entities"][0]["children"]
    if component:
        children[0]["components"].clear()
    else:
        children.clear()
    missing = ResolvedSceneDocument(data, "A")
    result = hide.apply(missing)
    assert not result.suppressed and not result.diagnostics and address not in result.origins
    assert hide.contains(address) and result.data == data
    issue, = (show * hide).apply(missing).diagnostics
    assert issue.source == "C" and issue.address == address
    original = ResolvedSceneDocument(city(), "A")
    assert hide.apply(original).value(address)
    restored = (show * hide).apply(original)
    assert not restored.diagnostics and not restored.value(address)
    assert restored.origin(address) == "C"


def test_missing_suppression_does_not_hide_other_lost_changes():
    patch = SceneOverrides("B").set(HIDE, True).set(POS, [3, 0, 0])
    issue, = patch.apply(ResolvedSceneDocument({}, "A")).diagnostics
    assert issue.address == POS and issue.reason == "missing entity"
    with pytest.raises(ValueError, match="boolean suppression"):
        patch.set(HIDE, 1).apply(ResolvedSceneDocument({}, "A"))


@pytest.mark.parametrize("value", [[1, 2], [1, 2, None], [True, 1, 1], [float("inf"), 0, 0]])
def test_bad_transform_fails_before_projection(value):
    with pytest.raises(ValueError, match="invalid transform"):
        SceneOverrides("B").set(POS, value).apply(ResolvedSceneDocument(city(), "A"))


def test_file_chain_to_native_scene(tmp_path):
    from termin.scene import TcScene
    root = tmp_path / "City.generated.scene"
    data = city()
    # The scene-only test suite has no render component registry.
    data["entities"][0]["children"][0]["components"] = []
    root.write_text(json.dumps({"scene": data}), encoding="utf-8")
    a, = read_scene_chain(tmp_path, root)
    b = new_derived_document(tmp_path, "City.scene", a)
    write_scene_document(b.with_overrides(SceneOverrides("B").set(HIDE, True).set(POS, [2, 0, 0]).local))
    c = new_derived_document(tmp_path, "CityNight.scene", b)
    write_scene_document(c.with_overrides(SceneOverrides("C").set(HIDE, False).local))
    for doc, hidden in ((b, True), (c, False)):
        result = resolve_scene_chain(read_scene_chain(tmp_path, doc.path))
        data = result.to_scene_data(doc.uuid)
        assert data["uuid"] == doc.uuid
        scene = TcScene.create("city", doc.uuid)
        try:
            scene.load_from_data(data)
            lamp = scene.get_entity("lamp")
            if hidden:
                assert lamp is None
            else:
                assert not lamp.enabled
                assert lamp.serialize()["pose"]["position"] == [2, 0, 0]
        finally:
            scene.destroy()


def test_selecting_edits_preserves_unselected_pins_and_overrides_on_transferred_objects():
    lower = SceneOverrides("Base").set(POS, [3, 0, 0])
    layer = SceneOverrides("City").set(POS, [3, 0, 0]).set(LIGHT, 2., kind="double", source_id="light")
    layer = layer.set(FieldAddress("lamp", None, "parent"), None).set(FieldAddress.after("lamp"), "house")
    layer = layer.set(FieldAddress.after("lamp", "LightComponent"), None, source_id="light")
    layer = layer.add_component("house", {"type": "Switch", "source_id": "switch", "data": {"on": True}})
    layer = layer.add_entity({"uuid": "deck", "children": [{"uuid": "rail"}]}, "house")
    layer = layer.set(FieldAddress("deck", None, "suppressed"), True)
    composite = layer * lower
    edits = {edit.path: edit for edit in composite.local_edits()}
    assert set(edits) == {
        "entities/lamp/fields/transform.position", "entities/lamp/components/LightComponent/fields/intensity",
        "entities/lamp/placement/parent", "entities/lamp/placement/after",
        "entities/lamp/components/LightComponent/after", "entities/house/added_components/Switch",
        "added_entities/deck", "added_entities/rail", "entities/deck/suppressed",
    }
    assert edits["added_entities/rail"].value["parent"] == "deck"
    kept = composite.without_edits(edit for edit in edits.values() if edit.addition or edit.address.placement_key)
    assert kept.contains(POS) and kept.contains(LIGHT)
    assert kept.local["entities"]["deck"] == {"suppressed": True}
    assert kept.local["entities"]["lamp"]["components"]["LightComponent"]["source_id"] == "light"
    assert composite.local == layer.local
    transferred = composite.without_edits(edits.values())
    assert transferred.local == {}
    assert transferred.apply(ResolvedSceneDocument(city(), "Generated")).origin(POS) == "Base"
