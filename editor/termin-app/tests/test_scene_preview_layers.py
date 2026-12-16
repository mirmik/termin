"""Cross-check the installed CLI and the actual preview scene on the same saved project."""

from contextlib import ExitStack
from copy import deepcopy
import json
from pathlib import Path
import subprocess

import pytest

from termin.engine import SceneKey, SceneRole
from termin.player.project_authoring import open_authoring_project
from termin.prefab import PrefabAsset
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides
from termin.scene_preview import _worker
from termin.shader_tools import resolve_sdk_tool


def _cli(project, command, path, *options, status=0):
    cli = resolve_sdk_tool("termin", Path(__file__))
    assert cli is not None
    run = subprocess.run(
        [cli, command, path, *options], cwd=project, capture_output=True, text=True, timeout=60,
    )
    assert run.returncode == status, run.stdout + run.stderr
    return json.loads(run.stdout)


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


def _walk(nodes):
    for node in nodes:
        yield node
        yield from _walk(node.get("children", []))


def test_reports_match_the_graph_passed_to_native_preview(city, monkeypatch):
    project, documents = city
    original = {doc.path: doc.path.read_bytes() for doc in documents}
    inputs = []
    repair = _worker.repair_glb_animation_player_clip_refs

    def capture(data, resources):
        repair(data, resources)
        inputs.append(deepcopy(data))

    monkeypatch.setattr(_worker, "repair_glb_animation_player_clip_refs", capture)
    expected = [
        (["house", "door", "lamp", "park"], 10.),
        (["house", "deck", "lamp", "park"], 20.),
        (["park", "lamp"], 50.),
    ]
    with open_authoring_project(project) as services:
        for index, (doc, (ids, intensity)) in enumerate(zip(documents, expected, strict=True)):
            identity = doc.path.relative_to(project.parent).as_posix()
            report = _cli(project.parent, "inspect", identity, "--details", "--catalog")
            validation = _cli(project.parent, "validate", identity)
            assert not validation["diagnostics"] and not report["diagnostics"]
            if index:
                assert validation["chain"] == report["chain"]
            with ExitStack() as cleanup:
                scene = _worker._load_scene(services, project.parent, identity, services.resource_manager, cleanup)
                assert scene.uuid == report["uuid"] == doc.uuid
                key = SceneKey(identity, SceneRole.AUTHORING)
                assert services.scene_manager.get_scene_path(key) == str(doc.path)
                nodes = list(_walk(inputs[-1]["entities"]))
                assert [n["uuid"] for n in nodes] == [n["uuid"] for n in report["entities"]] == ids
                assert [n["uuid"] for n in _walk(scene.serialize()["entities"])] == ids
                for node, row in zip(nodes, report["entities"], strict=True):
                    assert node.get("components", []) == row["components"]
                    assert node.get("pose") == row.get("pose")
                lamp = scene.get_entity("lamp")
                assert lamp.get_tc_component("LightComponent").require_field("intensity") == intensity
                assert scene.time_scale == report["time_scale"]
                if index == 2:
                    assert list(lamp.transform.local_pose().lin) == [1, 2, 3]
            assert not services.scene_manager.has_scene(key)
    assert {path: path.read_bytes() for path in original} == original


def test_hidden_references_and_resources_are_checked_only_in_final_projection(city):
    project, (base, city_doc, night) = city
    house = base.scene["entities"][0]
    house["components"] = [
        {"type": "SkeletonController", "source_id": "bones", "data": {"skeleton_root": {"uuid": "door"}}},
        {"type": "MeshComponent", "source_id": "mesh", "data": {
            "mesh": {"type": "uuid", "kind": "tc_mesh", "uuid": "missing-mesh"},
        }},
    ]
    base.path.write_text(json.dumps(base.data), encoding="utf-8")
    before = base.path.read_bytes()
    report = _cli(project.parent, "validate", city_doc.path, status=1)
    reference, resource = report["diagnostics"]
    assert reference["code"] == "missing_entity_reference" and reference["field"] == "skeleton_root"
    assert reference["file"] == resource["file"] == str(base.path)
    assert resource["code"] == "missing_resource" and resource["target_uuid"] == "missing-mesh"
    assert _cli(project.parent, "validate", night.path)["ok"]
    report = _cli(project.parent, "inspect", city_doc.path, "--document")
    assert report["document"] == city_doc.data and report["diagnostics"] == [reference]
    assert report["suppressed"] == [{"entity_uuid": "door", "component_type": None, "file": str(city_doc.path)}]
    error = _cli(project.parent, "inspect", city_doc.path, status=1)["error"]
    assert all(term in error for term in (base.path.name, city_doc.path.name, "skeleton_root", "door"))
    with open_authoring_project(project) as services, ExitStack() as cleanup:
        with pytest.raises(ValueError, match="missing referenced entity 'door'") as failure:
            _worker._load_scene(services, project.parent, "Scenes/City.scene", services.resource_manager, cleanup)
        assert str(failure.value) == error
        assert not services.scene_manager.scene_entries()
        scene = _worker._load_scene(services, project.parent, "Scenes/CityNight.scene", services.resource_manager, cleanup)
        assert scene.get_entity("house") is None
    assert base.path.read_bytes() == before


def test_catalog_and_preview_refresh_prefabs_without_rewriting_the_placement(city):
    project, _ = city
    root = project.parent
    prefab = root / "Lamp.prefab"
    path = root / "Scenes" / "Lamps.scene"
    with open_authoring_project(project), ExitStack() as cleanup:
        template = TcScene.create("Template")
        cleanup.callback(template.destroy)
        placed = TcScene.create("Lamps", "lamps")
        cleanup.callback(placed.destroy)
        lamp = template.create_entity("Lamp")
        lamp.add_component_by_name("LightComponent")
        lamp.get_tc_component("LightComponent").set_field_checked("intensity", 10.)
        assert PrefabAsset.from_entity(lamp).save_to_file(prefab)
        uid = PrefabAsset.from_file(prefab).instantiate(scene=placed).uuid
        path.write_text(json.dumps({"scene": placed.serialize()}), encoding="utf-8")
    layer = _save_layer(root, "Bright", read_scene_document(path), SceneOverrides("Bright"))
    updated = json.loads(prefab.read_text(encoding="utf-8"))
    updated["root"]["components"][0]["data"]["intensity"] = 35.
    prefab.write_text(json.dumps(updated), encoding="utf-8")
    original = {p: p.read_bytes() for p in (path, prefab, layer.path)}

    def intensity(*options):
        report = _cli(root, "inspect", layer.path, "--details", *options)
        row, = report["entities"]
        assert row["uuid"] == uid
        return next(c for c in row["components"] if c["type"] == "LightComponent")["data"]["intensity"]

    assert intensity() == 10.
    assert intensity("--catalog") == 35.
    assert _cli(root, "validate", layer.path)["ok"]
    with open_authoring_project(project) as services, ExitStack() as cleanup:
        scene = _worker._load_scene(services, root, "Scenes/Bright.scene", services.resource_manager, cleanup)
        assert scene.get_entity(uid).get_tc_component("LightComponent").require_field("intensity") == 35.
    assert {p: p.read_bytes() for p in original} == original


def test_preview_rejects_missing_base_before_creating_a_scene(city):
    project, (base, city_doc, night) = city
    base.path.rename(base.path.with_suffix(".removed"))
    with open_authoring_project(project) as services, ExitStack() as cleanup:
        with pytest.raises(ValueError) as failure:
            _worker._load_scene(services, project.parent, "Scenes/CityNight.scene", services.resource_manager, cleanup)
        assert all(doc.path.name in str(failure.value) for doc in (base, city_doc, night))
        assert not services.scene_manager.scene_entries()
