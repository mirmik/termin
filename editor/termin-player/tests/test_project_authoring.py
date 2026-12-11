import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest


_PROJECT = Path(__file__).resolve().parents[3] / "test-projects" / "kinematic-point-tracking"
_AUTHOR_SCENE = """
import sys
from pathlib import Path

from termin.colliders.collider_component import ColliderComponent
from termin.engine import SceneKey, SceneMode, SceneRole
from termin.kinematic import ArticulationComponent
from termin.mesh.components import MeshComponent
from termin.player import open_authoring_project
from termin.render import find_render_phase
from termin.render_components import MeshRenderer
from termin.scene import ComponentRegistry
from termin_assets import get_resource_manager

project_file = Path(sys.argv[1])
output = Path(sys.argv[2])
action = sys.argv[3]
key = SceneKey("Generated.scene", SceneRole.AUTHORING)
type_name = "PointTrackingControllerComponent"
material_uuid = "kinematic-point-tracking-arm-a-material"
closed = []


class GeneratorStopped(Exception):
    pass


try:
    with open_authoring_project(project_file) as project:
        assert project.project_file == project_file
        assert project.project_root == project_file.parent
        manager = project.scene_manager
        resources = project.resource_manager
        assert manager.layer_index("Authoring layer") == 3
        assert manager.flag_index("Authoring flag") == 7
        assert find_render_phase("authoring_overlay")
        component_class = ComponentRegistry.instance().get_class(type_name)
        assert component_class is not None
        asset = resources.get_material_asset("ArmA")
        assert asset is not None and asset.uuid == material_uuid
        assert resources.get_shader_asset("CookTorrancePBR") is not None

        def verify_before_close(scene_key):
            assert ComponentRegistry.instance().get_class(type_name) is component_class
            assert resources.get_material_asset("ArmA") is asset
            closed.append(scene_key)

        manager.set_on_before_scene_close(verify_before_close)
        if action == "save":
            scene = manager.create_scene(key)
            arm = scene.create_entity("Arm")
            arm.add_component(ArticulationComponent())
            arm.add_component(MeshComponent())
            arm.add_component(ColliderComponent())
            tracking = component_class()
            tracking.target = scene.create_entity("Target")
            arm.add_component(tracking)
            arm.remove_component(tracking)
            assert tracking.entity is None
            arm.add_component(tracking)
            arm.add_component(MeshRenderer(material=asset.declare_runtime_material()))
            assert manager.save_scene(key, str(output))
        else:
            scene = manager.load_scene(key, str(output))
            arm = scene.find_entity_by_name("Arm")
            assert arm.get_component(MeshComponent) is not None
            assert arm.get_component(ColliderComponent) is not None
            assert arm.get_component(component_class).target.name == "Target"
            assert arm.get_component(MeshRenderer).material.uuid == material_uuid
        assert manager.get_mode(key) == SceneMode.INACTIVE

        try:
            with open_authoring_project(project_file):
                raise AssertionError("an overlapping project was opened")
        except RuntimeError as error:
            assert "already open" in str(error)

        if action == "save":
            raise GeneratorStopped
except GeneratorStopped:
    assert action == "save"

assert closed == [key]
assert not manager.has_scene(key)
assert not scene.is_alive()
assert get_resource_manager() is None
assert not find_render_phase("authoring_overlay")
assert resources.get_material_asset("ArmA") is None

with open_authoring_project(project_file) as reopened:
    assert reopened.resource_manager.get_material_asset("ArmA") is not None
"""


@pytest.mark.parametrize("import_statement", [
    "from termin.mesh.components import MeshComponent",
    "from termin.colliders.collider_component import ColliderComponent",
])
def test_installed_sdk_component_import_in_fresh_process(tmp_path, import_statement):
    env = os.environ.copy()
    env.pop("LD_LIBRARY_PATH", None)
    env.pop("TERMIN_SDK", None)
    result = subprocess.run(
        [sys.executable, "-I", "-c", import_statement],
        cwd=tmp_path, env=env, capture_output=True, text=True, timeout=30, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_scene_builder_guards_invalid_edits_and_preserves_existing_files(tmp_path):
    (tmp_path / "Demo.terminproj").write_text("{}", encoding="utf-8")
    generator = """
from pathlib import Path
from unittest import TestCase

from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder

check = TestCase()
with open_authoring_project("Demo.terminproj") as project:
    b = SceneBuilder(project, "Scenes/Demo.scene", scene_uuid="demo")
    root = b.entity("group", position=(4, 0, 0))
    with check.assertRaisesRegex(ValueError, "duplicate"):
        b.entity("group")
    with check.assertRaisesRegex(ValueError, "MeshComponent"):
        b.component(root, "MeshRenderer")
    with check.assertRaisesRegex(ValueError, "missing_field"):
        b.component(root, "LightComponent", intensity=2, missing_field=True)
    assert not root.has_component_type("LightComponent")
    with check.assertRaisesRegex(ValueError, "termin inspect --assets mesh"):
        b.mesh("box", mesh="UnknownMesh")
    cube = b.asset("mesh", "Cube")
    b.mesh("box", cube.uuid, parent=root, position=(1, 0, 0), color=(0.2, 0.6, 1))
    b.mesh("plain")
    with check.assertRaisesRegex(ValueError, "parallel"):
        b.camera("cam", eye=(0, 0, 1), target=(0, 0, 0))
    b.camera("cam", eye=(5, -4, 2), target=(0, 0, 0))
    path = b.save()
    assert path == Path.cwd() / "Scenes/Demo.scene"
    original = path.read_bytes()
    b.sun()
    with check.assertRaises(FileExistsError):
        b.save()
    assert path.read_bytes() == original
    b.save(overwrite=True)
"""
    result = subprocess.run(
        [sys.executable, "-I", "-c", generator], cwd=tmp_path,
        capture_output=True, text=True, timeout=60, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    graph = json.loads((tmp_path / "Scenes" / "Demo.scene").read_text(encoding="utf-8"))["scene"]
    roots = {e["name"]: e for e in graph["entities"]}
    assert set(roots) == {"group", "plain", "cam", "Sun"}
    box, = roots["group"]["children"]
    assert box["pose"]["position"] == [1, 0, 0]
    assert box["components"][1]["data"]["_override_material"]
    assert not roots["plain"]["components"][1]["data"]["_override_material"]


def test_authoring_project_round_trips_scene_using_installed_sdk(tmp_path):
    project = tmp_path / "source project"
    shutil.copytree(
        _PROJECT, project, ignore=shutil.ignore_patterns(".venv", ".termin", "__pycache__", "stdlib"),
    )
    settings_path = project / "project_settings" / "project.json"
    settings = json.loads(settings_path.read_text(encoding="utf-8"))
    settings["layer_names"] = [""] * 64
    settings["layer_names"][3] = "Authoring layer"
    settings["flag_names"] = [""] * 64
    settings["flag_names"][7] = "Authoring flag"
    settings["render_phase_names"] = ["authoring_overlay", *([""] * 47)]
    settings_path.write_text(json.dumps(settings), encoding="utf-8")

    unrelated = tmp_path / "unrelated"
    unrelated.mkdir()
    project_file = project / "KinematicPointTracking.terminproj"
    output = unrelated / "Generated.scene"
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    for action in ("save", "load"):
        result = subprocess.run(
            [sys.executable, "-I", "-c", _AUTHOR_SCENE, str(project_file), str(output), action],
            cwd=unrelated, env=env, capture_output=True, text=True, timeout=60, check=False,
        )
        assert result.returncode == 0, result.stdout + result.stderr
    assert output.is_file()
    assert not (project / "stdlib").exists()
