from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess

import pytest


_REPO = Path(__file__).resolve().parents[3]
_SOURCE_PROJECT = _REPO / "test-projects" / "kinematic-point-tracking"
_TERMIN = _REPO / "sdk" / "bin" / ("termin.exe" if os.name == "nt" else "termin")
_CUBE_UUID = "00000000-0000-0000-0003-000000000001"


def _validate(cwd: Path, *args: str | Path):
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    result = subprocess.run(
        [str(_TERMIN), "validate", *map(str, args)],
        cwd=cwd,
        env=env,
        check=False,
        capture_output=True,
        text=True,
        timeout=60,
    )
    return result, json.loads(result.stdout)


def _mesh_ref(uuid: str) -> dict:
    return {"type": "uuid", "kind": "tc_mesh", "uuid": uuid}


@pytest.mark.parametrize("layout", ["scene", "scenes[0]", "root"])
def test_installed_validate_reports_duplicate_entity_uuid_with_both_paths(tmp_path, layout):
    (tmp_path / "Bridge.terminproj").write_text('{"name":"Bridge","version":1}', encoding="utf-8")
    path = tmp_path / "Bridge.scene"
    graph = {"entities": [
        {"uuid": "shared", "name": "Section"},
        {"uuid": "other", "name": "Section", "children": [{"uuid": "shared", "name": "Deck"}]},
    ]}
    documents = {"scene": {"scene": graph}, "scenes[0]": {"scenes": [graph]}, "root": graph}
    path.write_text(json.dumps(documents[layout]), encoding="utf-8")

    completed, report = _validate(tmp_path, path)
    assert completed.returncode == 1, completed.stderr
    assert report["ok"] is False
    diagnostic, = report["diagnostics"]
    assert diagnostic["code"] == "duplicate_entity_uuid"
    assert diagnostic["entity_uuid"] == "shared"
    assert diagnostic["first_entity_path"] == f"{layout}.entities[0]"
    assert diagnostic["entity_path"] == f"{layout}.entities[1].children[0]"


def test_installed_validate_reports_all_scene_findings_without_changing_source(tmp_path):
    project = tmp_path / "source project"
    project.mkdir()
    (project / "Bridge.terminproj").write_text('{"name":"Bridge","version":1}', encoding="utf-8")
    scene_path = project / "Bridge.scene"
    deck = {
        "name": "Deck",
        "uuid": "deck-id",
        "components": [
            {"type": "MeshComponent", "data": {"mesh": _mesh_ref(_CUBE_UUID)}},
            {
                "type": "MeshRenderer",
                "data": {
                    "material": {
                        "type": "uuid", "kind": "tc_material",
                        "uuid": "00000000-0001-0000-0001-000000000003",
                    },
                },
            },
        ],
    }
    document = {"version": "1.0", "scene": {"entities": [{"name": "Section", "children": [deck]}]}}
    scene_path.write_text(json.dumps(document), encoding="utf-8")
    original = scene_path.read_bytes()

    completed, report = _validate(project, "Bridge.scene")
    assert completed.returncode == 0, completed.stderr
    assert report == {"ok": True, "file": str(scene_path), "diagnostics": []}
    assert scene_path.read_bytes() == original

    deck["components"][0]["data"]["mesh"] = _mesh_ref("missing-mesh")
    deck["components"].append({"type": "MeshRendrer", "data": {}})
    scene_path.write_text(json.dumps(document), encoding="utf-8")
    original = scene_path.read_bytes()

    completed, report = _validate(tmp_path, "Bridge.scene", "--project", project)
    assert completed.returncode == 1, completed.stderr
    assert report["ok"] is False
    missing, unknown = report["diagnostics"]
    assert missing["code"] == "missing_resource"
    assert missing["component_type"] == "MeshComponent"
    assert missing["field"] == "mesh"
    assert missing["resource_type"] == "mesh"
    assert missing["target_uuid"] == "missing-mesh"
    assert unknown["code"] == "unknown_component"
    assert unknown["component_type"] == "MeshRendrer"
    assert "MeshRenderer" in unknown["suggestions"]
    for diagnostic in (missing, unknown):
        assert diagnostic["file"] == str(scene_path)
        assert diagnostic["entity_path"] == "Section/Deck"
        assert diagnostic["entity_uuid"] == "deck-id"
    assert scene_path.read_bytes() == original


def test_installed_validate_accepts_project_components_and_lazy_resources(tmp_path):
    project = tmp_path / "source project"
    shutil.copytree(
        _SOURCE_PROJECT, project, ignore=shutil.ignore_patterns(".venv", ".termin", "__pycache__", "stdlib"),
    )
    module = project / "Scripts" / "point_tracking" / "__init__.py"
    with module.open("a", encoding="utf-8") as stream:
        stream.write("\nimport os\nprint('project module stdout')\nos.write(1, b'project native stdout\\n')\n")

    mesh = project / "Lazy.obj"
    mesh.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    mesh.with_suffix(".obj.meta").write_text('{"uuid":"lazy-mesh"}', encoding="utf-8")
    scene_path = project / "Scenes" / "Main.scene"
    document = json.loads(scene_path.read_text(encoding="utf-8"))
    scene = document["scene"]
    scene["entities"][0]["components"].append(
        {"type": "MeshComponent", "data": {"mesh": _mesh_ref("lazy-mesh")}},
    )
    project_file = project / "KinematicPointTracking.terminproj"
    scene_path.write_text(json.dumps(scene), encoding="utf-8")

    completed, report = _validate(tmp_path, scene_path, "--project", project_file)
    assert completed.returncode == 0, (report, completed.stderr)
    assert report["diagnostics"] == []
    assert "project module stdout" in completed.stderr
    assert "project native stdout" in completed.stderr
    assert "[AssetRuntimeLoad]" not in completed.stderr

    scene["entities"][0]["components"].append({
        "type": "MeshRenderer",
        "data": {"materials": [{"type": "uuid", "role": "material", "uuid": "missing-material"}]},
    })
    scene_path.write_text(json.dumps({"scenes": [scene]}), encoding="utf-8")
    completed, report = _validate(project, scene_path)
    assert completed.returncode == 1, completed.stderr
    missing, = report["diagnostics"]
    assert missing["code"] == "missing_resource"
    assert missing["resource_type"] == "material"
    assert missing["field"] == "materials[0]"
    assert missing["target_uuid"] == "missing-material"
