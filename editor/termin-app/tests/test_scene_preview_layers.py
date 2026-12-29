"""Preview applies each saved scene layer and validates only the final visible graph."""

from argparse import Namespace
import json

import pytest

from termin.player import open_authoring_project
from termin.player.scene_inspection import _inspect
from termin.player.scene_validation import _run_validation
from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides


def _save_layer(project, name, base, changes):
    layer = new_derived_document(project, f"Scenes/{name}.scene", base).with_overrides(changes.local)
    write_scene_document(layer)
    return layer


@pytest.fixture
def city(tmp_path):
    project = tmp_path / "City.terminproj"
    project.write_text('{"name":"City","version":1}', encoding="utf-8")
    (tmp_path / "Scenes").mkdir()
    (tmp_path / "generate.py").write_text("raise AssertionError('Do not regenerate')", encoding="utf-8")
    path = tmp_path / "Scenes/City.generated.scene"
    path.write_text(json.dumps({"scene": {"uuid": "generated", "time_scale": 1.0, "entities": [
        {"uuid": "house", "name": "House", "children": [
            {"uuid": "door", "name": "Door"},
            {"uuid": "lamp", "name": "Lamp", "components": [
                {"type": "LightComponent", "source_id": "light", "data": {"intensity": 10.}},
            ]},
        ]},
        {"uuid": "park", "name": "Park"},
    ]}}), encoding="utf-8")
    base = read_scene_document(path)
    light = FieldAddress("lamp", "LightComponent", "intensity")
    layer = SceneOverrides("City").add_entity({"uuid": "deck", "name": "Deck"}, "house")
    layer = layer.set(FieldAddress.after("deck"), None).set(FieldAddress("door", None, "suppressed"), True)
    layer = layer.set(light, 20., source_id="light", kind="double")
    city = _save_layer(tmp_path, "City", base, layer)
    layer = SceneOverrides("Night").set(FieldAddress("house", None, "suppressed"), True)
    layer = layer.set(FieldAddress("lamp", None, "parent"), None).set(FieldAddress.after("lamp"), "park")
    layer = layer.set(FieldAddress("lamp", None, "transform.position"), [1, 2, 3])
    layer = layer.set(light, 50., source_id="light", kind="double").set(FieldAddress("", None, "time_scale"), 0.5)
    night = _save_layer(tmp_path, "CityNight", city, layer)
    return project, (base, city, night)


def _paths(entities, parent=""):
    for entity in entities:
        path = parent + entity.uuid
        yield path
        yield from _paths(entity.children(), path + "/")


def test_preview_preserves_hierarchy_and_applies_each_layer(city, load_preview):
    project, documents = city
    original = {doc.path: doc.path.read_bytes() for doc in documents}
    expected = [
        (["house", "house/door", "house/lamp", "park"], 10, [0, 0, 0], 1),
        (["house", "house/deck", "house/lamp", "park"], 20, [0, 0, 0], 1),
        (["park", "lamp"], 50, [1, 2, 3], 0.5),
    ]
    with open_authoring_project(project) as services:
        for doc, (paths, intensity, position, time_scale) in zip(documents, expected, strict=True):
            with load_preview(services, doc.path) as scene:
                assert scene.uuid == doc.uuid and scene.time_scale == time_scale
                assert list(_paths(scene.root_entities)) == paths
                lamp = scene.get_entity("lamp")
                assert list(lamp.transform.local_pose().lin) == position
                assert lamp.get_tc_component("LightComponent").require_field("intensity") == intensity
    assert {path: path.read_bytes() for path in original} == original


def test_hidden_references_and_resources_are_checked_only_in_final_projection(city, load_preview):
    project, (base, city_doc, night) = city
    base.scene["entities"][0]["components"] = [
        {"type": "SkeletonController", "source_id": "bones", "data": {"skeleton_root": {"uuid": "door"}}},
        {"type": "MeshComponent", "source_id": "mesh", "data": {
            "mesh": {"type": "uuid", "kind": "tc_mesh", "uuid": "missing-mesh"},
        }},
    ]
    base.path.write_text(json.dumps(base.data), encoding="utf-8")
    before = base.path.read_bytes()
    report, status = _run_validation(city_doc.path, project)
    assert status == 1
    reference, resource = sorted(report["diagnostics"], key=lambda issue: issue["code"])
    assert reference["file"] == resource["file"] == str(base.path)
    assert reference["code"] == "missing_entity_reference"
    assert reference["field"] == "skeleton_root" and "door" in reference["message"]
    assert resource["code"] == "missing_resource" and resource["target_uuid"] == "missing-mesh"

    query = Namespace(
        file=city_doc.path, project=project, catalog=False, document=True, details=False, search="", limit=None,
    )
    document = _inspect(query)
    assert document["document"] == city_doc.data and document["diagnostics"] == [reference]
    query.document = False
    with pytest.raises(ValueError) as inspection:
        _inspect(query)

    report, status = _run_validation(night.path, project)
    assert status == 0 and not report["diagnostics"]
    assert report["chain"] == [{"file": str(doc.path), "uuid": doc.uuid} for doc in (base, city_doc, night)]
    with open_authoring_project(project) as services:
        with pytest.raises(ValueError) as failure, load_preview(services, city_doc.path):
            pass
        assert str(failure.value) == str(inspection.value)
        expected = (base.path.name, city_doc.path.name, reference["field"], reference["message"])
        assert all(term in str(failure.value) for term in expected)
        assert not services.scene_manager.scene_entries()
        with load_preview(services, night.path) as scene:
            assert scene.get_entity("house") is None
    assert base.path.read_bytes() == before


def test_preview_rejects_missing_base_before_creating_a_scene(city, load_preview):
    project, (base, city_doc, night) = city
    base.path.rename(base.path.with_suffix(".removed"))
    with open_authoring_project(project) as services:
        with pytest.raises(ValueError) as failure, load_preview(services, night.path):
            pass
        assert all(doc.path.name in str(failure.value) for doc in (base, city_doc, night))
        assert not services.scene_manager.scene_entries()
