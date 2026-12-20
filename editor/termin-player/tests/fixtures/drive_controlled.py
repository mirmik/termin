"""Run in the isolated SDK interpreter, with no pytest or source overlay."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import json
from pathlib import Path
import sys
from threading import Event
from time import monotonic
from unittest.mock import patch
from uuid import uuid4

import numpy as np

from termin.engine import SceneTransitionState, require_world_context
from termin.geombase import Vec3
from termin.image import decode_rgba8_file
from termin.player import PlayerRuntime, active_runtime
from termin.stdlib import sync_stdlib


@contextmanager
def rejected(kind=RuntimeError):
    try:
        yield
    except kind:
        return
    raise AssertionError(f"Expected {kind.__name__}")


def check_preload(player):
    from termin.default_assets.render.material_plugin import MaterialImportPlugin
    from termin.render_components import MeshRenderer

    cube = player.scene.find_entity_by_name("Cube").get_component(MeshRenderer)
    original = cube.material
    before = decode_rgba8_file(str(player.capture("original.png"))).to_numpy().copy()
    uid = str(uuid4())
    path = Path.cwd() / "Probe.material"
    path.write_text(json.dumps({"uuid": uid, "shader": "CookTorrancePBR", "uniforms": {"u_color": [1, 0, 0, 1]}}))
    player.resource_manager.register_file(MaterialImportPlugin().preload(str(path)))
    asset = player.resource_manager.get_material_asset_by_uuid(uid)
    cube.material = asset.cached_data
    started, release = Event(), Event()
    prepare = asset.prepare_load

    with patch.object(asset, "prepare_load", side_effect=ValueError("controlled decode failure")):
        try:
            player.wait_for_resources()
        except RuntimeError as error:
            assert uid in str(error), error
        else:
            raise AssertionError("Material preparation failure was ignored")

    def delay(context, manager):
        started.set()
        if not release.wait(10):
            raise TimeoutError("Test did not release material preparation")
        return prepare(context, manager)

    try:
        with patch.object(asset, "prepare_load", delay):
            with rejected(TimeoutError):
                player.wait_for_resources(timeout=0.25)
            assert started.is_set() and not asset.is_loaded
    finally:
        release.set()
    player.wait_for_resources()
    assert asset.is_loaded
    loaded = decode_rgba8_file(str(player.capture("loaded.png"))).to_numpy().copy()
    assert np.count_nonzero(before != loaded) > 1000
    cube.material = original


def check(player):
    from controlled_probe import ControlledProbe

    assert player is active_runtime()
    assert player.scene_name == "A.scene"
    probe = player.camera.entity.get_component(ControlledProbe)
    assert probe.updates == [(0, None)], probe.updates
    with rejected():
        player.run()
    with ThreadPoolExecutor(max_workers=1) as pool, rejected():
        pool.submit(player.step).result(timeout=5)
    for dt in (-1, float("inf"), float("nan")):
        with rejected(ValueError):
            player.step(dt)
    with rejected(ValueError):
        player.step(count=-1)
    player.wait_for_resources()
    check_preload(player)
    assert probe.updates == [(0, None)]
    probe.try_recursion = True
    assert player.step(0.125, count=2, render=False) == 2
    assert probe.rejected
    assert player.step(0.25) == 1
    assert probe.updates[1:] == [(0.125, 0.125)] * 2 + [(0.25, 0.25)], probe.updates
    assert player.delta_time == 0.25
    counts = len(probe.updates), probe.fixed, probe.late
    assert counts[1] > 0 and counts[2] == counts[0]
    player.render()
    before = decode_rgba8_file(str(player.capture("before.png"))).to_numpy().copy()
    player.camera.entity.transform.set_local_position(Vec3(80, 0, 0))
    after = decode_rgba8_file(str(player.capture("after.png"))).to_numpy().copy()
    assert before.shape == (160, 240, 4)
    assert np.count_nonzero(before != after) > 1000
    assert (len(probe.updates), probe.fixed, probe.late) == counts
    player.display.enabled = False
    with rejected():
        player.capture("stale.png")
    player.display.enabled = True
    world = require_world_context(player.scene, "controlled test")
    first = player.scene
    for target, render in (("B", False), ("A", True)):
        assert world.transition_to(target + ".scene")
        with rejected():
            player.capture("stale.png")
        deadline = monotonic() + 30
        while player.scene_name != target + ".scene":
            state = world.scene_load_status
            assert state.transition != SceneTransitionState.FAILED, state.error
            assert monotonic() < deadline, (state.state, state.transition)
            assert player.step(1/60, render=render) == 1
        assert world.primary_scene.equal(player.scene)
        assert player.camera.entity.name == target
        assert player.viewport.name == target + "View"
        current = player.camera.entity.get_component(ControlledProbe)
        for down in (1, 0):
            player.display.dispatch_key(65, 0, down, 0)
        assert current.keys[-2:] == [(target + "View", 65, down) for down in (1, 0)], current.keys
    assert first.equal(player.scene)
    assert not Path("stale.png").exists()
    probe.quit_next = True
    assert player.step(count=3) == 1
    assert player.exit_code == 7 and not player.running


project = Path(sys.argv[1])
sync_stdlib(project)
with PlayerRuntime.controlled(project, "A.scene", size=(240, 160)) as game:
    check(game)
assert active_runtime() is None and game.window is None
with rejected(LookupError):
    with PlayerRuntime.controlled(project, "A.scene", size=(240, 160)) as second:
        raise LookupError("abort the scenario")
assert active_runtime() is None and second.window is None
print("CONTROLLED OK", flush=True)
