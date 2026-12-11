"""End-to-end tests for the installed SDK, including project-defined component fields."""

import json
import os
from pathlib import Path
import shutil
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[3]
TERMIN = ROOT / "sdk" / "bin" / ("termin.exe" if os.name == "nt" else "termin")


def inspect(cwd, *args, expected=0):
    result = subprocess.run(
        [TERMIN, "inspect", *args], cwd=cwd, capture_output=True, text=True, timeout=60,
    )
    assert result.returncode == expected, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report["ok"] is (expected == 0)
    return report, result.stderr


@pytest.fixture
def project(tmp_path):
    project = tmp_path / "source project"
    shutil.copytree(
        ROOT / "test-projects" / "kinematic-point-tracking", project,
        ignore=shutil.ignore_patterns(".venv", ".termin", "__pycache__", "stdlib"),
    )
    with (project / "Scripts" / "point_tracking" / "__init__.py").open("a", encoding="utf-8") as module:
        module.write("\nimport os\nprint('module log')\nos.write(1, b'native log\\n')\n")
    return project


def test_catalog_discovers_source_scenes_and_lazy_assets(project, tmp_path):
    settings = project / "project_settings" / "project.json"
    settings.write_text(json.dumps({
        "ignored_resource_paths": ["scratch"], "layer_names": ["Floor", *([""] * 63)],
    }), encoding="utf-8")
    for folder in ("dist", ".termin", "scratch"):
        (project / folder).mkdir(exist_ok=True)
        (project / folder / "Ignored.scene").write_text("{}", encoding="utf-8")
    report, logs = inspect(project / "Scenes")
    assert report["scenes"] == ["Scenes/Main.scene"]
    assert report["layers"] == {"0": "Floor"}
    assert report["asset_counts"]["mesh"] >= 4
    assert "module log" in logs and "native log" in logs

    report, logs = inspect(tmp_path, "--project", project, "--assets", "material", "--search", "ARMa", "--verbose")
    assert report["assets"] == [{
        "name": "ArmA", "type": "material", "uuid": "kinematic-point-tracking-arm-a-material",
        "path": "Materials/ArmA.material",
    }]
    assert "[AssetRuntimeLoad]" not in logs
    assert not (project / "stdlib").exists()


def test_component_catalog_includes_project_types_and_checked_fields(project):
    report, _ = inspect(project, "--components", "--search", "tracking controller")
    assert report["components"] == ["PointTrackingControllerComponent"]
    report, _ = inspect(
        project, "--component", "PointTrackingControllerComponent",
        "--component", "MeshRenderer", "--component", "LightComponent",
    )
    controller, renderer, light = report["components"]
    assert controller["owner"] == "point_tracking"
    fields = {field["path"]: field for field in controller["fields"]}
    assert len(fields) == controller["matched"]
    assert fields["target"]["kind"] == "entity"
    assert renderer["requires"] == ["MeshComponent"]
    fields = {field["path"]: field for field in light["fields"]}
    assert fields["enabled"]["declared_by"] == "Component"
    assert "directional" in [item["value"] for item in fields["light_type"]["choices"]]
    report, _ = inspect(project, "--component", "LightComponent", "--search", "SHADOW", "--limit", "1")
    light, = report["components"]
    assert light["matched"] > 1 and len(light["fields"]) == 1
    assert "shadow" in light["fields"][0]["path"]
    error, _ = inspect(project, "--component", "MeshRendrer", expected=1)
    assert "MeshRenderer" in error["error"]


def test_unregistered_source_has_a_diagnostic_instead_of_a_phantom_asset(tmp_path):
    (tmp_path / "Demo.terminproj").write_text("{}", encoding="utf-8")
    mesh = tmp_path / "Triangle.obj"
    mesh.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    meta = mesh.with_suffix(".obj.meta")
    args = ("--assets", "mesh", "--search", "triangle")
    report, logs = inspect(tmp_path, *args)
    assert "requires UUID" in logs
    assert report["assets"] == [] and report["diagnostic_count"] == 1
    issue, = report["diagnostics"]
    assert issue["code"] == "missing_asset_uuid" and issue["path"] == mesh.name
    assert meta.name in issue["message"]
    assert not meta.exists()
    meta.write_text('{"uuid":"triangle-uuid"}', encoding="utf-8")
    report, _ = inspect(tmp_path, *args)
    assert report["assets"][0]["uuid"] == "triangle-uuid"
    assert not report["diagnostics"]


def test_inspect_saved_graph_without_loading_project_code(project, tmp_path):
    scene = project / "Scenes" / "Probe.scene"
    component = {"type": "CustomType", "data": {"number": 5}}
    scene.write_text(json.dumps({"scenes": [{"entities": [
        {"name": "Rig", "children": [
            {"name": "Part", "uuid": uid, "components": [component]} for uid in ("one", "two")
        ]},
    ]}]}), encoding="utf-8")
    report, logs = inspect(tmp_path, scene, "--search", "custom", "--details", "--limit", "1")
    assert report["matched"] == 2
    assert report["entities"] == [{"path": "Rig/Part", "uuid": "one", "components": [component]}]
    assert "module log" not in logs and "native log" not in logs
    scene.write_text('{"entities":[{"name":"Rig","components":[{}]}]}', encoding="utf-8")
    error, _ = inspect(tmp_path, "--project", project, "Scenes/Probe.scene", expected=1)
    assert "Rig" in error["error"] and str(scene) in error["error"]
