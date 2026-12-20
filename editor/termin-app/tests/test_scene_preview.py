from __future__ import annotations

import json
import subprocess
import sys
from contextlib import ExitStack
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, PropertyMock, call

import numpy as np
import pytest

from termin.image import decode_rgba8_file
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.player.headless import HeadlessRuntime
from termin.scene_preview import PreviewCamera, PreviewFrame, render_frames
from termin.scene_preview.__main__ import main as preview_main
from termin.scene_preview._worker import _load_scene, _show_window
from termin.shader_tools import resolve_sdk_tool


_SCENE = "Scenes/Bridge.scene"


@pytest.mark.parametrize("layout", ["scene", "scenes", "root"])
def test_source_scene_readers_preserve_uuid_and_hierarchy(tmp_path, layout):
    from termin.bootstrap import bootstrap_player, shutdown_player

    bootstrap_player()
    manager = SceneManager()
    key = SceneKey(_SCENE, SceneRole.AUTHORING)
    path = tmp_path / _SCENE
    path.parent.mkdir()
    runtime = HeadlessRuntime(
        tmp_path, _SCENE, load_modules=False, load_assets=False,
        register_builtin_resources=False, manage_bootstrap=False,
    )
    try:
        source = manager.create_scene(key)
        source.uuid = "bridge-uuid"
        source.create_entity("Section").create_child("Deck")
        payload = source.serialize()
        assert manager.close_scene(key)
        document = {
            "scene": {"version": "1.0", "scene": payload},
            "scenes": {"scenes": [payload, {"uuid": "another-scene", "entities": []}]},
            "root": payload,
        }[layout]
        path.write_text(json.dumps(document), encoding="utf-8")

        def assert_loaded(scene):
            assert scene.uuid == "bridge-uuid"
            assert scene.find_entity_by_name("Deck").parent.name == "Section"

        assert_loaded(manager.load_scene(key, str(path)))
        assert manager.close_scene(key)
        with ExitStack() as cleanup:
            preview = _load_scene(SimpleNamespace(scene_manager=manager), tmp_path, _SCENE, None, cleanup)
            assert_loaded(preview)
        runtime.initialize()
        assert_loaded(runtime.scene)
    finally:
        runtime.shutdown()
        manager.close_all_scenes()
        shutdown_player()


def test_preview_window_command_passes_view_settings_without_a_png(monkeypatch, tmp_path, capsys):
    run_preview = Mock(return_value={})
    monkeypatch.setattr("termin.scene_preview._run_preview", run_preview)

    assert preview_main([
        _SCENE, "--project", str(tmp_path), "--window", "--view", "front",
        "--size", "640x480", "--debug", "physics.colliders",
    ]) == 0
    run_preview.assert_called_once_with(tmp_path, Path(_SCENE), [], window={
        "camera": "front",
        "size": (640, 480),
        "debug_geometry": {"physics.colliders": True},
    })
    assert capsys.readouterr().out == ""


def test_preview_batch_uses_one_load_and_checks_output_mode(monkeypatch, tmp_path, capsys):
    run_preview = Mock(return_value={})
    monkeypatch.setattr("termin.scene_preview._run_preview", run_preview)
    project = tmp_path / "Demo.terminproj"
    project.write_text("{}", encoding="utf-8")
    scene = tmp_path / "Scenes" / "Demo.scene"
    output = tmp_path / "views"
    for views, options in [
        (["perspective", "top"], []),
        (["front", "side"], ["--view", "front", "--view", "side"]),
    ]:
        assert preview_main([str(scene), "--output-dir", str(output), "--debug", "physics.colliders", *options]) == 0
        run_preview.assert_called_once()
        descriptor, source, frames = run_preview.call_args.args
        assert (descriptor, source) == (project, scene)
        assert [f["camera"] for f in frames] == views
        assert all(f["debug_geometry"] == {"physics.colliders": True} for f in frames)
        assert capsys.readouterr().out.splitlines() == [str(output / f"{view}.png") for view in views]
        run_preview.reset_mock()
    assert preview_main([str(scene), "-o", "one.png", "--view", "top", "--view", "side"]) == 1
    assert "--output-dir" in capsys.readouterr().err
    run_preview.assert_not_called()


@pytest.mark.parametrize("options, message", [
    (["--frames", "2"], "require --play"),
    (["--timeout", "1"], "require --play"),
    (["--dt", "0"], "require --play"),
    (["--play", "--view", "top"], "camera"),
    (["--play", "--debug", "physics.colliders"], "pipeline"),
    (["--play", "--eye", "0", "0", "1", "--target", "0", "0", "0"], "camera"),
    (["--play", "--frames", "-1"], "--frames"),
    (["--play", "--dt", "nan"], "--dt"),
    (["--play", "--timeout", "-2"], "--timeout"),
])
def test_preview_rejects_bad_play_options(tmp_path, capsys, options, message):
    assert preview_main([_SCENE, "--project", str(tmp_path), "-o", "shot.png", *options]) == 1
    assert message in capsys.readouterr().err


def test_preview_play_requires_project_scene_and_single_output(tmp_path, capsys):
    assert preview_main([_SCENE, "--play", "--window"]) == 1
    assert "--play requires" in capsys.readouterr().err
    project = tmp_path / "project"
    project.mkdir()
    (project / "Game.terminproj").write_text("{}")
    output = tmp_path / "shot.png"
    args = ["--project", str(project), "--play", "-o", str(output)]
    assert preview_main([str(tmp_path / "other.scene"), *args]) == 1
    assert "outside project root" in capsys.readouterr().err
    assert preview_main([_SCENE, *args]) == 1
    assert "scene does not exist" in capsys.readouterr().err
    assert not output.exists()


def test_preview_window_presents_cached_frame_and_redraws_after_resize():
    window = Mock()
    window.should_close.side_effect = [False, False, False, False, True]
    type(window).presentable = PropertyMock(side_effect=[True, True, False, True])
    window.framebuffer_size.side_effect = [(640, 480), (640, 480), (900, 600)]
    renderer = Mock()
    renderer.render.side_effect = ["initial texture", "resized texture"]
    graphics = Mock()
    view = {"camera": "front"}
    layers = {"physics.colliders"}

    _show_window(graphics, window, renderer, view, layers)

    assert renderer.render.call_args_list == [call(view, (640, 480), layers), call(view, (900, 600), layers)]
    assert window.present.call_args_list == [
        call("initial texture"), call("initial texture"), call("resized texture"),
    ]
    assert graphics.wait_events.call_count == 4


@pytest.fixture
def preview_project(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    if sys.platform not in ("linux", "win32"):
        pytest.skip("offscreen preview smoke requires Vulkan or D3D11")
    monkeypatch.delenv("DISPLAY", raising=False)
    monkeypatch.delenv("WAYLAND_DISPLAY", raising=False)
    monkeypatch.setenv("TERMIN_BACKEND", "d3d11" if sys.platform == "win32" else "vulkan")
    project = tmp_path / "source project"
    (project / "Scenes").mkdir(parents=True)
    (project / "Preview.terminproj").write_text('{"version":1,"name":"Preview"}', encoding="utf-8")
    generator = """
import sys
from termin.bootstrap import bootstrap_player
from termin.colliders.collider_component import ColliderComponent
from termin.default_assets.builtin_uuids import BUILTIN_UUIDS
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.geombase import Vec3
from termin.materials import TcMaterial
from termin.mesh import tc_mesh_declare
from termin.mesh.components import MeshComponent
from termin.render_components import MeshRenderer

bootstrap_player()
manager = SceneManager()
key = SceneKey("Bridge", SceneRole.AUTHORING)
try:
    scene = manager.create_scene(key)
    deck = scene.create_entity("Deck")
    deck.transform.set_local_scale(6.0, 2.0, 0.25)
    mesh = MeshComponent()
    mesh.mesh = tc_mesh_declare(BUILTIN_UUIDS["Cube"], "Cube")
    deck.add_component(mesh)
    material = TcMaterial.declare("00000000-0001-0000-0001-000000000003", "NormalizedPBR")
    deck.add_component(MeshRenderer(material=material))
    probe = scene.create_entity("Collider probe")
    probe.transform.set_local_position(Vec3(1.35, 1.1, 0.65))
    collider = ColliderComponent()
    collider.collider_type = "Box"
    collider.box_size = (1.0, 1.4, 1.8)
    probe.add_component(collider)
    assert manager.save_scene(key, sys.argv[1])
finally:
    manager.close_all_scenes()
"""
    completed = subprocess.run(
        [sys.executable, "-I", "-c", generator, str(project / _SCENE)],
        capture_output=True, text=True, timeout=30, check=False,
    )
    assert completed.returncode == 0, completed.stderr
    return project


def test_preview_series_captures_each_requested_camera_and_debug_state(preview_project, tmp_path):
    source = preview_project / _SCENE
    original = source.read_bytes()
    camera = PreviewCamera((4, -7, 4), (0.7, 0, 0.45))
    other_pose = PreviewCamera((-1.5, -4.75, 1.9), (1.5, 0.4, 0.65))
    paths = render_frames(preview_project, _SCENE, [
        PreviewFrame(tmp_path / "clean.png", camera, (392, 260)),
        PreviewFrame(tmp_path / "collision.png", camera, (392, 260), {"physics.colliders": True}),
        PreviewFrame(tmp_path / "clean-again.png", camera, (392, 260)),
        PreviewFrame(tmp_path / "other-pose.png", other_pose, (392, 260)),
        PreviewFrame(tmp_path / "other-size.png", other_pose, (321, 249)),
    ])
    off, on, off_again, second_pose, resized = (decode_rgba8_file(path).to_numpy() for path in paths)
    assert off.shape == (260, 392, 4)
    assert resized.shape == (249, 321, 4)
    # Display-linear deck gray (~32/255) should be exported as sRGB (~99/255).
    assert all(90 <= int(channel) <= 108 for channel in off[130, 196, :3])
    assert np.array_equal(off, off_again)
    assert not np.array_equal(off, on)
    assert np.any(on[:, :, 1] > on[:, :, 0].astype(int) + 60)
    assert not np.array_equal(off, second_pose)
    assert source.read_bytes() == original
    assert not (preview_project / "stdlib").exists()


@pytest.mark.full(reason="launch the installed preview CLI for output, debug listing and errors")
def test_preview_command_frames_geometry_and_lists_debug_layers(preview_project, tmp_path):
    cli = resolve_sdk_tool("termin", Path(__file__))
    assert cli is not None
    command = [str(cli), "preview", _SCENE]
    output = tmp_path / "top view.png"
    result = subprocess.run(
        [*command, "--view", "top", "--size", "320x240", "-o", str(output)],
        cwd=preview_project, capture_output=True, text=True, timeout=45, check=False,
    )
    assert result.returncode == 0, result.stderr
    assert Path(result.stdout.strip()) == output
    pixels = decode_rgba8_file(output).to_numpy()
    assert pixels.shape == (240, 320, 4)
    assert np.any(pixels[:, :, :3] != pixels[0, 0, :3])

    result = subprocess.run(
        [*command, "--list-debug"], cwd=preview_project,
        capture_output=True, text=True, timeout=30, check=False,
    )
    assert result.returncode == 0, result.stderr
    assert "physics.colliders\tColliders" in result.stdout.splitlines()

    failed_output = tmp_path / "invalid.png"
    result = subprocess.run(
        [*command, "--debug", "unknown.layer", "-o", str(failed_output)],
        cwd=preview_project, capture_output=True, text=True, timeout=45, check=False,
    )
    assert result.returncode != 0
    assert result.stdout == ""
    assert "unknown debug geometry IDs: unknown.layer" in result.stderr
    assert not failed_output.exists()


@pytest.mark.full(reason="render external scenes with project modules, materials and trial navmeshes")
def test_preview_external_scene_uses_project_assets_and_trial_navmesh(preview_project, tmp_path):
    project_file = preview_project / "Preview.terminproj"
    working_scene = preview_project / _SCENE
    trial_scene = tmp_path / "trial output" / working_scene.name
    trial_scene.parent.mkdir()
    working_mesh = working_scene.parent / "navmeshes" / "Bridge" / "Floor.navmesh"
    trial_mesh = trial_scene.parent / "navmeshes" / "Bridge" / "Floor.navmesh"
    navmesh_uuid = "75293970-9ea1-46c0-a57f-74c864193c93"

    package = preview_project / "preview_probe"
    package.mkdir()
    (preview_project / "preview_probe.pymodule").write_text(
        "name: preview_probe\ntype: python\nroot: .\npackages: [preview_probe]\n",
        encoding="utf-8",
    )
    (package / "__init__.py").write_text(
        "import os\n"
        "import sys\n"
        "from termin.scene import PythonComponent\n"
        "\n"
        "print('PreviewProbe project stdout')\n"
        "os.write(1, b'PreviewProbe native stdout\\n')\n"
        "\n"
        "class PreviewProbe(PythonComponent):\n"
        "    def on_added(self):\n"
        "        print('PreviewProbe attached to ' + self.entity.name, file=sys.stderr)\n",
        encoding="utf-8",
    )
    material_uuid = "preview-project-deck-material"
    material = preview_project / "Deck.material"
    material.write_text(json.dumps({
        "uuid": material_uuid,
        "shader": "CookTorrancePBRSubsurface",
        "uniforms": {"u_color": [0.8, 0.1, 0.02, 1]},
    }), encoding="utf-8")
    scene_doc = json.loads(working_scene.read_text(encoding="utf-8").replace(
        "00000000-0001-0000-0001-000000000003", material_uuid,
    ))
    deck = next(entity for entity in scene_doc["scene"]["entities"] if entity["name"] == "Deck")
    deck["components"].extend([
        {"type": "PreviewProbe", "data": {}},
        {"type": "NavMeshKeeperComponent", "data": {
            "navmesh": {"type": "uuid", "uuid": navmesh_uuid, "name": "Floor"},
        }},
    ])
    for path in (working_scene, trial_scene):
        path.write_text(json.dumps(scene_doc), encoding="utf-8")

    bake = """
import sys
import numpy as np
from termin.navmesh import RecastNavMeshBuilderComponent

builder = RecastNavMeshBuilderComponent()
builder.cell_size = 0.2
builder.agent_radius = 0.1
builder.min_region_area = 0
builder.merge_region_area = 0
builder.build_detail_mesh = True
triangles = np.array([[0, 2, 1], [0, 3, 2]], dtype=np.int32)
for path, extent in zip(sys.argv[2:], (1.7, 3.2)):
    vertices = np.array([
        [-extent, 0.5, -extent], [extent, 0.5, -extent],
        [extent, 0.5, extent], [-extent, 0.5, extent],
    ], dtype=np.float32)
    assert builder.bake_detour_asset(path, sys.argv[1], vertices, triangles) == sys.argv[1]
"""
    generated = subprocess.run(
        [sys.executable, "-I", "-c", bake, navmesh_uuid, str(working_mesh), str(trial_mesh)],
        capture_output=True, text=True, timeout=30, check=False,
    )
    assert generated.returncode == 0, generated.stderr

    source_paths = [
        working_scene, trial_scene, material,
        working_mesh, working_mesh.with_suffix(".navmesh.meta"),
        trial_mesh, trial_mesh.with_suffix(".navmesh.meta"),
    ]
    sources = {path: (path.read_bytes(), path.stat().st_mtime_ns) for path in source_paths}
    cli = resolve_sdk_tool("termin", Path(__file__))
    assert cli is not None
    command = [str(cli), "preview"]
    project_args = ["--project", str(project_file)]
    listed = subprocess.run(
        [*command, str(trial_scene), *project_args, "--list-debug"], cwd=tmp_path,
        capture_output=True, text=True, timeout=45, check=False,
    )
    assert listed.returncode == 0, listed.stderr
    layers = listed.stdout.splitlines()
    assert "navigation.navmesh\tNavMesh" in layers
    assert all(layer.count("\t") == 1 for layer in layers)
    assert "PreviewProbe project stdout" in listed.stderr
    assert "PreviewProbe native stdout" in listed.stderr

    def render(scene, filename, debug):
        output = tmp_path / filename
        result = subprocess.run(
            [*command, str(scene), *project_args, "--eye", "0", "0", "12",
             "--target", "0", "0", "0", "--up", "0", "1", "0", "--projection", "orthographic",
             "--ortho-size", "4", "--size", "320x240", "--debug", f"navigation.navmesh={debug}",
             "-o", str(output)],
            cwd=tmp_path, capture_output=True, text=True, timeout=45, check=False,
        )
        assert result.returncode == 0, result.stderr
        assert Path(result.stdout.strip()) == output
        assert "PreviewProbe project stdout" in result.stderr
        assert "PreviewProbe native stdout" in result.stderr
        assert "PreviewProbe attached to Deck" in result.stderr
        assert f"type=MaterialAsset name='Deck' uuid='{material_uuid}' status=ok" in result.stderr
        assert "Shader not found" not in result.stderr
        if debug == "on":
            expected_mesh = trial_mesh if scene == trial_scene else working_mesh
            assert any(
                "type=NavMeshAsset" in line and "status=ok" in line and f"path='{expected_mesh}'" in line
                for line in result.stderr.splitlines()
            )
        return decode_rgba8_file(output).to_numpy()

    working = render(_SCENE, "working.png", "on")
    trial = render(trial_scene, "trial.png", "on")
    clean = render(trial_scene, "trial-clean.png", "off")
    assert clean.shape == (240, 320, 4)
    red, green, _ = map(int, clean[120, 160, :3])
    assert red > green + 20
    working_area = np.count_nonzero(np.any(working != clean, axis=2))
    trial_area = np.count_nonzero(np.any(trial != clean, axis=2))
    assert 0 < working_area < trial_area
    assert {path: (path.read_bytes(), path.stat().st_mtime_ns) for path in source_paths} == sources
