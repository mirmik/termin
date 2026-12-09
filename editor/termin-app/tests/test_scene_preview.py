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


def test_preview_window_command_passes_view_settings_without_a_png(monkeypatch, tmp_path):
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
    assert "unknown debug geometry IDs: unknown.layer" in result.stderr
    assert not failed_output.exists()
