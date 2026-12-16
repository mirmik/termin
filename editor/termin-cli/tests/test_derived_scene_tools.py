"""Read the same saved scene layers through the installed SDK commands."""

import json
import os
from pathlib import Path
import subprocess

import pytest


_TERMIN = Path(__file__).resolve().parents[3] / "sdk" / "bin" / ("termin.exe" if os.name == "nt" else "termin")


def _run(cwd, command, *args, expected=0):
    result = subprocess.run(
        [_TERMIN, command, *args], cwd=cwd, capture_output=True, text=True, timeout=60,
    )
    assert result.returncode == expected, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report["ok"] is (expected == 0)
    return report, result.stderr


def _write(path, document):
    path.write_text(json.dumps(document), encoding="utf-8")
    return document


def _layer(path, uuid, base, entities):
    name, base_uuid = base
    return _write(path, {"version": "1.0", "derived_scene": {
        "uuid": uuid,
        "base": {"path": f"Scenes/{name}.scene", "uuid": base_uuid},
        "overrides": {"entities": entities},
    }})


def _sources(scenes):
    return {path.name: path.read_bytes() for path in scenes.glob("*.scene")}


def test_document_retains_pins_suppression_and_lost_changes_with_their_owners(tmp_path):
    (tmp_path / "City.terminproj").write_text("{}", encoding="utf-8")
    scenes = tmp_path / "Scenes"
    scenes.mkdir()
    base, city, night = (scenes / name for name in ("City.generated.scene", "City.scene", "CityNight.scene"))
    _write(base, {"scene": {"uuid": "generated", "entities": [
        {"uuid": "tree", "name": "Tree"},
        {"uuid": "lamp", "name": "Lamp", "visible": True, "components": [
            {"type": "LightComponent", "source_id": "light", "data": {"intensity": 2.0}},
        ]},
    ]}})
    _layer(city, "city", ("City.generated", "generated"), {
        "old-window": {"fields": {"name": "East"}},
        "lamp": {"components": {"LightComponent": {
            "source_id": "light", "fields": {"intensity": {"kind": "double", "value": 7.0}},
        }}},
    })
    document = _layer(night, "night", ("City", "city"), {
        "lamp": {"fields": {"visible": True}},  # Explicit pin, equal to the base.
        "tree": {"suppressed": True},
        "lost": {"fields": {"enabled": False}},
    })
    before = _sources(scenes)
    local, _ = _run(tmp_path, "inspect", night, "--document")
    assert local["document"] == document
    assert "entities" not in local
    assert local["suppressed"] == [{"entity_uuid": "tree", "component_type": None, "file": str(night)}]
    graph, _ = _run(scenes, "inspect", night.name, "--details")
    assert graph["uuid"] == "night" and graph["matched"] == 1
    lamp, = graph["entities"]
    assert lamp["uuid"] == "lamp" and lamp["components"][0]["data"]["intensity"] == 7.0
    validation, _ = _run(tmp_path, "validate", "Scenes/CityNight.scene", expected=1)
    for report in (local, graph, validation):
        assert [(Path(doc["file"]), doc["uuid"]) for doc in report["chain"]] == [
            (base, "generated"), (city, "city"), (night, "night"),
        ]
        issues = report["diagnostics"]
        assert {(Path(d["file"]), d["entity_uuid"], d["field"]) for d in issues} == {
            (city, "old-window", "name"), (night, "lost", "enabled"),
        }
        assert all(d["code"] == "unapplied_override" and "missing entity" in d["message"] for d in issues)
    assert _sources(scenes) == before


def test_project_catalog_is_explicit_and_checks_only_active_entity_links(tracking_project, tmp_path):
    project = tracking_project
    module = project / "Scripts" / "point_tracking" / "__init__.py"
    with module.open("a", encoding="utf-8") as stream:
        stream.write("\nprint('tracking project imported')\n")
    scenes = project / "Scenes"
    base = scenes / "Rig.scene"
    rig = scenes / "Trial.scene"
    controller = "PointTrackingControllerComponent"
    _write(base, {"uuid": "base", "entities": [
        {"uuid": "arm", "name": "Arm", "components": [
            {"type": "ArticulationComponent", "source_id": "joint", "data": {}},
            {"type": controller, "source_id": "control", "data": {"target": {"uuid": "goal"}, "position_gain": 2.0}},
        ]},
        {"uuid": "goal", "name": "Goal"},
    ]})
    changes = {"arm": {"components": {controller: {
        "source_id": "control", "fields": {"position_gain": {"kind": "float", "value": 8.0}},
    }}}}
    _layer(rig, "trial", ("Rig", "base"), changes)
    before = _sources(scenes)
    args = ("Scenes/Trial.scene", "--project", project, "--search", controller, "--details", "--limit", "1")
    offline, logs = _run(tmp_path, "inspect", *args)
    assert "tracking project imported" not in logs
    assert offline["checks"]["project_types"] == "unverified"
    assert controller in offline["checks"]["unverified_types"]
    arm, = offline["entities"]
    assert arm["components"][1]["data"]["position_gain"] == 2.0
    issue, = offline["diagnostics"]
    assert issue["code"] == "unverified_override" and issue["field"] == "position_gain"
    checked, logs = _run(tmp_path, "inspect", *args, "--catalog")
    assert "tracking project imported" in logs
    assert checked["checks"]["project_types"] == "checked" and not checked["diagnostics"]
    arm, = checked["entities"]
    assert arm["uuid"] == "arm" and arm["components"][1]["data"]["position_gain"] == 8.0
    assert _sources(scenes) == before

    changes["goal"] = {"suppressed": True}
    _layer(rig, "trial", ("Rig", "base"), changes)
    before = _sources(scenes)
    report, _ = _run(tmp_path, "validate", rig, expected=1)
    issue, = report["diagnostics"]
    assert issue["code"] == "missing_entity_reference"
    assert Path(issue["file"]) == base
    assert (issue["entity_uuid"], issue["component_type"], issue["field"]) == ("arm", controller, "target")
    assert "goal" in issue["message"]
    assert _sources(scenes) == before
    changes["arm"]["suppressed"] = True
    _layer(rig, "trial", ("Rig", "base"), changes)
    before = _sources(scenes)
    report, _ = _run(project, "validate", rig)
    assert not report["diagnostics"]
    assert _sources(scenes) == before


def test_offline_inspection_knows_when_the_project_component_was_replaced(tmp_path):
    (tmp_path / "City.terminproj").write_text("{}", encoding="utf-8")
    scenes = tmp_path / "Scenes"
    scenes.mkdir()
    _write(scenes / "Base.scene", {"scene": {"uuid": "base", "entities": [
        {"uuid": "house", "components": [{"type": "MyScript", "source_id": "new", "data": {"size": 1}}]},
    ]}})
    path = scenes / "City.scene"
    _layer(path, "city", ("Base", "base"), {"house": {"components": {
        "MyScript": {"source_id": "old", "fields": {"size": {"kind": "int", "value": 2}}},
    }}})
    report, _ = _run(tmp_path, "inspect", path, "--document")
    issue, = report["diagnostics"]
    assert report["checks"]["unverified_types"] == ["MyScript"]
    assert issue["code"] == "unapplied_override" and "changed source_id" in issue["message"]


def test_validate_points_to_the_layer_that_replaced_a_material_list(tmp_path):
    (tmp_path / "City.terminproj").write_text("{}", encoding="utf-8")
    scenes = tmp_path / "Scenes"
    scenes.mkdir()
    _write(scenes / "Base.scene", {"scene": {"uuid": "base", "entities": [
        {"uuid": "house", "components": [
            {"type": "MeshComponent", "source_id": "mesh", "data": {}},
            {"type": "MeshRenderer", "source_id": "renderer", "data": {"materials": []}},
        ]},
    ]}})
    city = scenes / "City.scene"
    materials = [{"type": "uuid", "kind": "tc_material", "uuid": "missing"}]
    _layer(city, "city", ("Base", "base"), {"house": {"components": {
        "MeshRenderer": {"source_id": "renderer", "fields": {
            "materials": {"kind": "list[tc_material]", "value": materials},
        }},
    }}})
    night = scenes / "Night.scene"
    _layer(night, "night", ("City", "city"), {})
    report, _ = _run(tmp_path, "validate", night, expected=1)
    issue, = report["diagnostics"]
    assert (issue["code"], Path(issue["file"]), issue["field"]) == ("missing_resource", city, "materials[0]")


@pytest.mark.parametrize(("fault", "command"), [("missing", "validate"), ("mismatch", "inspect"), ("cycle", "inspect")])
def test_broken_scene_chain_names_the_files_and_reason(tmp_path, fault, command):
    (tmp_path / "City.terminproj").write_text("{}", encoding="utf-8")
    scenes = tmp_path / "Scenes"
    scenes.mkdir()
    night = scenes / "Night.scene"
    city = scenes / "City.scene"
    _layer(night, "night", ("City", "city"), {})
    if fault == "mismatch":
        _write(city, {"uuid": "replacement", "entities": []})
    elif fault == "cycle":
        _layer(city, "city", ("Night", "night"), {})
    before = _sources(scenes)
    report, _ = _run(tmp_path, command, night, expected=1)
    error = report["error"] if command == "inspect" else report["diagnostics"][0]["message"]
    assert city.name in error and night.name in error
    if fault == "missing":
        assert "No such file" in error or "not found" in error.lower() or "cannot find" in error.lower()
    else:
        assert fault in error
    assert _sources(scenes) == before
