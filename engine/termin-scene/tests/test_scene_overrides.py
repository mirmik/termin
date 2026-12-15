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


def test_component_identity_and_kind_are_checked_even_when_hidden():
    patch = SceneOverrides("B").set(LIGHT, 20, kind="double", source_id="light")
    assert patch.reset(LIGHT).local == {}
    data = city()
    for change in ("type", "source", "absent", "original"):
        modified = deepcopy(data)
        if change == "absent":
            modified["entities"] = []
        elif change == "source":
            modified["entities"][0]["children"][0]["components"][0]["source_id"] = "new"
        result = patch.apply(ResolvedSceneDocument(modified, "A"), lambda *_, case=change: "float" if case == "type" else "double")
        if change == "original":
            assert not result.diagnostics
            assert result.value(LIGHT) == 20
        else:
            assert result.diagnostics[0].address == LIGHT
            assert result.data == modified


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
