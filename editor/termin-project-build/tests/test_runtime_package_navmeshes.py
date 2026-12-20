import json
from pathlib import Path

import pytest

from termin.project_build import export_runtime_package
from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
from termin.project_build.runtime_package_validator import validate_runtime_package


_FLOOR = Path(__file__).resolve().parents[3] / "engine/termin-runtime/tests/fixtures/floor.navmesh"


def _scene(navmesh: object) -> dict:
    return {"uuid": "level", "entities": [{"uuid": "ground", "components": [
        {"type": owner, "data": {"navmesh": navmesh}}
        for owner in ("NavMeshKeeperComponent", "DetourPathfindingWorldComponent")
    ]}]}


def _export(root: Path, compiler: Path, payload: bytes | None):
    project = root / "game"
    project.mkdir()
    scene = _scene({"type": "uuid", "uuid": "floor-id", "name": "Ground"})
    (project / "Level.scene").write_text(json.dumps(scene), encoding="utf-8")
    (project / "Ground.navmesh.meta").write_text('{"uuid":"floor-id"}', encoding="utf-8")
    if payload is not None:
        (project / "Ground.navmesh").write_bytes(payload)
    return export_runtime_package(project, "Level.scene", root / "dist", shader_compiler=compiler)


@pytest.mark.parametrize("version", [2, 3])
def test_export_preserves_one_baked_navmesh_for_both_components(tmp_path, fake_shader_compiler, version):
    payload = _FLOOR.read_bytes()
    if version == 2:
        document = json.loads(payload)
        del document["surface_graph"]
        document["version"] = 2
        payload = json.dumps(document).encode()
    result = _export(tmp_path, fake_shader_compiler, payload)
    assert not [d for d in result.diagnostics if d.level == "error"]
    assert not [d for d in validate_runtime_package(result.package_dir) if d.level == "error"]
    manifest = json.loads(result.manifest_path.read_text())
    [entry] = [r for r in manifest["resources"] if r["type"] == "navmesh"]
    assert entry["uuid"] == "floor-id"
    assert (result.package_dir / entry["path"]).read_bytes() == payload
    entry["type"] = "audio_clip"
    result.manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    errors = validate_runtime_package(result.package_dir)
    assert len([d for d in errors if d.path.endswith(".data.navmesh") and "navmesh" in d.message]) == 2


@pytest.mark.parametrize("problem", ["missing", "tile", "graph"])
def test_export_rejects_missing_or_invalid_baked_data(tmp_path, fake_shader_compiler, problem):
    document = json.loads(_FLOOR.read_bytes())
    if problem == "tile":
        document["tiles"][0].update(data_size=3, data="AAAA")
    if problem == "graph":
        document["surface_graph"].update(data_size=3, data="AAAA")
    payload = None if problem == "missing" else json.dumps(document).encode()
    result = _export(tmp_path, fake_shader_compiler, payload)
    assert any(d.level == "error" and "floor-id" in d.message and "navmesh" in d.message
               for d in result.diagnostics)
    assert not any(r["type"] == "navmesh" for r in json.loads(result.manifest_path.read_text())["resources"])
    errors = validate_runtime_package(result.package_dir)
    assert len([d for d in errors if d.path.endswith(".data.navmesh") and "missing navmesh" in d.message]) == 2


def test_navmesh_refs_are_component_specific_nullable_and_require_a_valid_uuid():
    for value in (None, {}, {"type": "none"}):
        scene = _scene(value)
        scene["metadata"] = {"navmesh": {"uuid": "untyped"}}
        diagnostics = []
        assert not collect_runtime_refs(scene, diagnostics).navmeshes
        assert not diagnostics
    diagnostics = []
    assert not collect_runtime_refs(_scene({"uuid": "../unsafe"}), diagnostics).navmeshes
    assert len(diagnostics) == 2
    assert all(d.level == "error" and d.path.endswith(".data.navmesh") for d in diagnostics)
