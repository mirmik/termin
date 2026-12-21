"""Export an explicit set of roots, then open the package away from its sources."""

import json
import shutil
from pathlib import Path

import pytest

from termin.default_assets.builtin_uuids import BUILTIN_UUIDS
from termin.engine import deserialize_scene
from termin.project_build import export_runtime_package
from termin.project_build.runtime_package_validator import validate_runtime_package
from termin.render_components import MeshRenderer
from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides

BASE = "Scenes/City.generated.scene"
ENTRY = "Scenes/Night.scene"


def _material(uid):
    return {"type": "uuid", "kind": "tc_material", "uuid": uid}


def _model(uid, mesh, material):
    return {"uuid": uid, "name": uid, "components": [
        {"type": "MeshComponent", "source_id": f"{uid}-mesh", "data": {
            "mesh": {"type": "uuid", "kind": "tc_mesh", "uuid": BUILTIN_UUIDS[mesh], "name": mesh},
        }},
        {"type": "MeshRenderer", "source_id": f"{uid}-renderer", "data": {"material": _material(material)}},
    ]}


def _create_city(project: Path):
    (project / "Scenes").mkdir(parents=True)
    (project / "City.terminproj").write_text("{}", encoding="utf-8")
    (project / "generate.py").write_text("raise AssertionError('Do not regenerate')", encoding="utf-8")
    for uid in ("lamp-day", "lamp-night", "hidden-leaves", "dynamic-highlight"):
        (project / f"{uid}.material").write_text(
            json.dumps({"uuid": uid, "shader": "CookTorrancePBR"}), encoding="utf-8",
        )
    base_path = project / BASE
    base_path.write_text(json.dumps({"scene": {"uuid": "generated", "entities": [
        _model("lamp", "Cube", "lamp-day"), _model("tree", "Sphere", "hidden-leaves"),
        {"uuid": "park", "name": "Park"},
    ]}}), encoding="utf-8")
    city = new_derived_document(project, "Scenes/City.scene", read_scene_document(base_path))
    edits = SceneOverrides("City").set(FieldAddress("tree", None, "suppressed"), True)
    edits = edits.set(FieldAddress("lamp", None, "transform.position"), [2, 3, 4])
    city = city.with_overrides(edits.local)
    write_scene_document(city)
    night = new_derived_document(project, ENTRY, city)
    edits = SceneOverrides("Night").set(FieldAddress.after("park"), None)
    edits = edits.set(FieldAddress("gone", None, "suppressed"), True)
    edits = edits.set(
        FieldAddress("lamp", "MeshRenderer", "material"), _material("lamp-night"),
        source_id="lamp-renderer", kind="tc_material",
    )
    write_scene_document(night.with_overrides(edits.local))
    return night.uuid


@pytest.mark.parametrize("include_base", [False, True], ids=["night", "night-and-base"])
def test_relocated_package_contains_only_selected_scene_graphs(tmp_path: Path, fake_shader_compiler, include_base):
    project = tmp_path / "City"
    night_uuid = _create_city(project)
    original = {path: path.read_bytes() for path in project.rglob("*.scene")}

    roots = [ENTRY, BASE] if include_base else [ENTRY]
    result = export_runtime_package(
        project, ENTRY, tmp_path / "package", scenes=roots, shader_compiler=fake_shader_compiler,
        shader_targets=("vulkan",),
    )
    assert not [d for d in result.diagnostics if d.level == "error"]
    assert {path: path.read_bytes() for path in project.rglob("*.scene")} == original
    package = result.package_dir.rename(tmp_path / "relocated")
    shutil.rmtree(project)
    assert not [d for d in validate_runtime_package(package) if d.level == "error"]
    manifest = json.loads((package / "manifest.json").read_text(encoding="utf-8"))
    assert manifest["entry_scene"] == ENTRY
    assert manifest["scenes"] == [
        {"identity": name, "path": f"scenes/{name}.json"} for name in sorted(roots)
    ]
    assert {p.relative_to(package).as_posix() for p in (package / "scenes").rglob("*") if p.is_file()} == {
        f"scenes/{name}.json" for name in roots
    }
    assert not list(package.rglob("*.py")) and not list(package.rglob("*.scene"))
    resources = {(r["type"], r["uuid"]) for r in manifest["resources"]}
    assert ("material", "lamp-night") in resources and ("material", "dynamic-highlight") in resources
    assert ("mesh", BUILTIN_UUIDS["Cube"]) in resources
    for kind, uid, suffix in (
        ("material", "lamp-day", "tmat.json"), ("material", "hidden-leaves", "tmat.json"),
        ("mesh", BUILTIN_UUIDS["Sphere"], "tmesh"),
    ):
        assert ((kind, uid) in resources) == include_base
        assert any(package.rglob(f"{uid}.{suffix}")) == include_base

    data = json.loads((package / f"scenes/{ENTRY}.json").read_text(encoding="utf-8"))
    assert data["uuid"] == night_uuid and "derived_scene" not in data
    park, lamp = data["entities"]
    assert [park["uuid"], lamp["uuid"]] == ["park", "lamp"]
    assert lamp["components"][1]["data"]["material"] == _material("lamp-night")
    scene = deserialize_scene(data, ENTRY)
    try:
        assert scene.uuid == night_uuid and scene.get_entity("tree") is None
        assert [node["uuid"] for node in scene.serialize()["entities"]] == ["park", "lamp"]
        live_lamp = scene.get_entity("lamp")
        assert live_lamp.serialize()["pose"]["position"] == [2, 3, 4]
        assert live_lamp.get_component(MeshRenderer).material.uuid == "lamp-night"
    finally:
        scene.destroy()


def _write_layers(project, changes, top_changes=None, *, components=()):
    base_path = project / "Base.scene"
    base_path.write_text(json.dumps({"uuid": "base", "entities": [
        {"uuid": "house", "children": [{"uuid": "door", "components": list(components)}]},
        {"uuid": "park"},
    ]}), encoding="utf-8")
    city = new_derived_document(project, "City.scene", read_scene_document(base_path)).with_overrides(changes)
    write_scene_document(city)
    night = new_derived_document(project, "Night.scene", city).with_overrides(top_changes or {})
    write_scene_document(night)
    return night


@pytest.mark.parametrize(("changes", "address", "reason"), [
    ({"entities": {"lost": {"fields": {"name": "new"}}}}, "entities/lost/fields/name", "missing entity"),
    ({"entities": {"gone": {"suppressed": False}}}, "entities/gone/suppressed", "missing entity"),
    ({"entities": {"door": {"components": {"LightComponent": {"source_id": "previous", "suppressed": True}}}}},
     "entities/door/components/LightComponent/suppressed", "changed source_id"),
    ({"added_entities": [{"parent": "lost", "entity": {"uuid": "balcony"}}]},
     "entities/balcony/placement/parent", "missing parent 'lost'"),
    ({"entities": {"door": {"placement": {"after": "lost"}}}},
     "entities/door/placement/after", "missing after anchor 'lost'"),
])
def test_export_rejects_lost_active_edit_before_replacing_package(tmp_path, changes, address, reason):
    night = _write_layers(tmp_path, changes, components=[{"type": "LightComponent", "source_id": "lamp"}])
    previous = tmp_path / "package" / "manifest.json"
    previous.parent.mkdir()
    previous.write_text("previous package", encoding="utf-8")
    with pytest.raises(ValueError) as failure:
        export_runtime_package(tmp_path, night.path, previous.parent, resource_policy="dev_smoke")
    assert all(part in str(failure.value) for part in ("Night.scene", "City.scene", address, reason))
    assert previous.read_text(encoding="utf-8") == "previous package"


@pytest.mark.parametrize(("component", "reason"), [
    ({"type": "SkeletonController", "source_id": "bones", "data": {"skeleton_root": {"uuid": "park"}}},
     "door / SkeletonController / skeleton_root: missing referenced entity 'park'"),
    ({"type": "MeshRenderer", "source_id": "renderer", "data": {}},
     "door / MeshRenderer: missing required component MeshComponent"),
])
def test_export_checks_required_links_in_final_projection(tmp_path, component, reason):
    night = _write_layers(tmp_path, {}, {"entities": {"park": {"suppressed": True}}}, components=[component])
    with pytest.raises(ValueError) as failure:
        export_runtime_package(tmp_path, night.path, tmp_path / "package")
    assert all(part in str(failure.value) for part in ("Night.scene", "Base.scene", reason))


def test_hidden_branch_only_blocks_export_when_restored(tmp_path, fake_shader_compiler):
    edits = SceneOverrides("City").set(FieldAddress("house", None, "suppressed"), True)
    edits = edits.set(FieldAddress("door", "LightComponent", "lost_field"), 4., source_id="lamp", kind="float")
    night = _write_layers(tmp_path, edits.local, components=[{"type": "LightComponent", "source_id": "lamp"}])
    result = export_runtime_package(tmp_path, night.path, tmp_path / "package", shader_compiler=fake_shader_compiler)
    assert not [d for d in result.diagnostics if d.level == "error"]
    data = json.loads(result.scene_path.read_text(encoding="utf-8"))
    assert [e["uuid"] for e in data["entities"]] == ["park"]

    write_scene_document(night.with_overrides({"entities": {"house": {"suppressed": False}}}))
    with pytest.raises(ValueError, match=r"City.scene.*door/components/LightComponent/fields/lost_field"):
        export_runtime_package(tmp_path, night.path, result.package_dir)


def test_export_refreshes_prefab_in_memory_before_applying_layer(tmp_path, fake_shader_compiler):
    from termin.bootstrap import bootstrap_player
    from termin.prefab import PrefabAsset
    from termin.scene import TcScene

    bootstrap_player()
    template = TcScene.create("Template")
    base = TcScene.create("Lamps", "lamps")
    prefab = tmp_path / "Lamp.prefab"
    path = tmp_path / "Lamps.scene"
    try:
        lamp = template.create_entity("Lamp")
        lamp.add_component_by_name("LightComponent")
        lamp.get_tc_component("LightComponent").set_field_checked("intensity", 10.)
        assert PrefabAsset.from_entity(lamp).save_to_file(prefab)
        uid = PrefabAsset.from_file(prefab).instantiate(scene=base).uuid
        path.write_text(json.dumps({"scene": base.serialize()}), encoding="utf-8")
    finally:
        base.destroy()
        template.destroy()
    layer = new_derived_document(tmp_path, "Night.scene", read_scene_document(path))
    edits = SceneOverrides("Night").set(FieldAddress(uid, None, "name"), "Night Lamp")
    write_scene_document(layer.with_overrides(edits.local))
    updated = json.loads(prefab.read_text(encoding="utf-8"))
    updated["root"]["components"][0]["data"]["intensity"] = 35.
    prefab.write_text(json.dumps(updated), encoding="utf-8")
    original = {p: p.read_bytes() for p in (path, prefab, layer.path)}

    result = export_runtime_package(tmp_path, layer.path, tmp_path / "package", shader_compiler=fake_shader_compiler)
    assert not [d for d in result.diagnostics if d.level == "error"]
    lamp, = json.loads(result.scene_path.read_text(encoding="utf-8"))["entities"]
    assert lamp["uuid"] == uid and lamp["name"] == "Night Lamp"
    light = next(c for c in lamp["components"] if c["type"] == "LightComponent")
    assert light["data"]["intensity"] == 35.
    assert not list(result.package_dir.rglob("*.prefab"))
    assert {p: p.read_bytes() for p in original} == original


def test_last_successful_edit_supersedes_a_lost_override_only_in_lower_layers(tmp_path, fake_shader_compiler):
    def suppress(sid, value):
        return SceneOverrides("Layer").set(
            FieldAddress("door", "LightComponent", "suppressed"), value, source_id=sid,
        ).local

    light = {"type": "LightComponent", "source_id": "lamp", "data": {"intensity": 2.}}
    night = _write_layers(tmp_path, suppress("old", False), suppress("lamp", True), components=[light])
    result = export_runtime_package(tmp_path, night.path, tmp_path / "package", shader_compiler=fake_shader_compiler)
    assert not [d for d in result.diagnostics if d.level == "error"]
    data = json.loads(result.scene_path.read_text(encoding="utf-8"))
    assert not data["entities"][0]["children"][0]["components"]

    city = read_scene_document(tmp_path / "City.scene")
    write_scene_document(city.with_overrides(suppress("lamp", True)))
    write_scene_document(night.with_overrides(suppress("old", False)))
    with pytest.raises(ValueError, match=r"Night.scene.*door/components/LightComponent/suppressed.*changed source_id"):
        export_runtime_package(tmp_path, night.path, result.package_dir)
