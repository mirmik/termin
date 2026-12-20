"""Exercise the shipped city through the readers used by authors and players."""

from contextlib import contextmanager
import json
from pathlib import Path
import shutil
import subprocess
import sys

from termin.bootstrap import shutdown_player
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.player import open_authoring_project
from termin.player.headless import HeadlessRuntime
from termin.project_build import export_runtime_package
from termin.project_build.runtime_package_validator import validate_runtime_package
from termin.scene import TcScene
from termin.scene.scene_document import read_scene_chain
from termin.shader_tools import resolve_sdk_tool


EXAMPLE = Path(__file__).resolve().parents[3] / "examples/scene-overrides"
NIGHT = "Scenes/CityNight.scene"
CITY = "Scenes/City.scene"
BASE = "Scenes/City.generated.scene"


def _run(root, *args):
    result = subprocess.run(args, cwd=root, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


@contextmanager
def _open(project, path):
    session = SceneEditingSession(
        read_scene_chain(project.project_root, path), get_prefab_by_uuid=project.resource_manager.get_prefab_by_uuid,
    )
    scene = TcScene.create(path, session.document.uuid)
    try:
        scene.load_from_data(session.project())
        session.attach(scene)
        assert not session.diagnostics
        yield session, UndoStack()
        session.check_projection()
    finally:
        scene.destroy()


def _walk(nodes, parent=""):
    for node in nodes:
        path = parent + node["name"]
        yield path, node
        yield from _walk(node.get("children", []), path + "/")


def _check_live(scene, graph):
    assert scene.uuid == graph["uuid"]
    actual = _walk(scene.serialize()["entities"])
    for (path, node), (target, expected) in zip(actual, _walk(graph["entities"]), strict=True):
        assert (path, node["uuid"]) == (target, expected["uuid"])
        assert node["pose"]["position"] == expected["pose"]["position"]
        assert node["scale"] == expected["scale"]
    for name, value in (("shop-coral", 3), ("shop-gold", 2), ("lamp/light", 5.5), ("Sun", 0.1)):
        light = scene.find_entity_by_name(name).get_tc_component("LightComponent")
        assert light.require_field("intensity") == value


def _edit_and_reopen(root):
    project = root / "SceneOverrides.terminproj"
    with open_authoring_project(project) as services:
        with _open(services, CITY) as (city, stack):
            lamp = city.scene.find_entity_by_name("lamp-east")
            assert list(lamp.transform.local_pose().scale) == [1.4] * 3
            assert lamp.transform.local_pose().lin.x == 1.45
            stack.push(city.field_action(lamp.uuid, None, "transform.position", reset=True))
            assert lamp.transform.local_pose().lin.x == 4.9
            stack.undo()
            assert lamp.transform.local_pose().lin.x == 1.45
            stack.redo()
            assert lamp.transform.local_pose().lin.x == 4.9
            stack.undo()
            tree = city.scene.find_entity_by_name("tree-west").uuid
            city.save(root / CITY)
        with _open(services, NIGHT) as (night, stack):
            assert night.scene.get_entity(tree) is None
            stack.push(night.suppression_action(tree, None, None))
            assert night.scene.get_entity(tree).name == "tree-west"
            stack.undo()
            assert night.scene.get_entity(tree) is None
            night.save(root / NIGHT)
        with _open(services, NIGHT) as (night, _):
            graph = night.project()
            _check_live(night.scene, graph)
            assert night.scene.find_entity_by_name("balcony-mint").parent.name == "house-mint"
            assert night.scene.get_entity(tree) is None
            return graph


def test_city_regeneration_and_prefab_update_reach_all_readers(tmp_path):
    root = shutil.copytree(EXAMPLE, tmp_path / "source", ignore=shutil.ignore_patterns("dist", "stdlib", ".*"))
    layers = {path: (root / path).read_bytes() for path in (CITY, NIGHT)}
    original = json.loads((root / BASE).read_bytes())["scene"]
    _run(root, sys.executable, "-I", "generate_city.py", "--tall")
    generated = (root / BASE).read_bytes()
    changed = json.loads(generated)["scene"]
    assert original["uuid"] == changed["uuid"]
    old = [(path, node["uuid"]) for path, node in _walk(original["entities"])]
    new = [(path, node["uuid"]) for path, node in _walk(changed["entities"])]
    assert old != new and sorted(old) == sorted(new)
    assert all((root / path).read_bytes() == data for path, data in layers.items())

    # Update the prefab after generation. Only the gold shop follows the new intensity.
    prefab = root / "Prefabs/ShopLight.prefab"
    source = json.loads(prefab.read_bytes())
    source["root"]["components"][0]["data"]["intensity"] = 2.0
    prefab.write_text(json.dumps(source), encoding="utf-8")
    graph = _edit_and_reopen(root)
    assert all(json.loads((root / path).read_bytes()) == json.loads(data) for path, data in layers.items())
    sources = {p: p.read_bytes() for p in (root / CITY, root / NIGHT, prefab)}
    sources[root / BASE] = generated
    cli = resolve_sdk_tool("termin", Path(__file__))
    report = json.loads(_run(root, cli, "inspect", NIGHT, "--catalog", "--details"))
    assert not report["diagnostics"] and report["uuid"] == graph["uuid"]
    assert [Path(item["file"]) for item in report["chain"]] == [root / path for path in (BASE, CITY, NIGHT)]
    for row, (path, node) in zip(report["entities"], _walk(graph["entities"]), strict=True):
        assert (row["path"], row["uuid"]) == (path, node["uuid"])
        assert row["components"] == node["components"]
        assert row["pose"] == node["pose"] and row["scale"] == node["scale"]

    runtime = HeadlessRuntime(root, NIGHT, include_render_resources=True)
    try:
        runtime.initialize()
        runtime.run_frames(frames=2, dt=1 / 60)
        _check_live(runtime.scene, graph)
    finally:
        runtime.shutdown()
    try:
        result = export_runtime_package(root, NIGHT, tmp_path / "package", shader_targets=("vulkan",))
    finally:
        DefaultResourceManager.shutdown_instance()
        shutdown_player()
    assert not [d for d in result.diagnostics if d.level == "error"]
    assert all(path.read_bytes() == data for path, data in sources.items())
    package = result.package_dir.rename(tmp_path / "relocated")
    shutil.rmtree(root)
    assert not [d for d in validate_runtime_package(package) if d.level == "error"]
    assert json.loads((package / f"scenes/{NIGHT}.json").read_bytes()) == graph
