"""Exercise the agent workflow with an installed SDK and no running editor."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import zlib

import pytest


_ROOT = Path(__file__).resolve().parents[3]
_TERMIN = _ROOT / "sdk" / "bin" / ("termin.exe" if os.name == "nt" else "termin")
_GENERATOR = _ROOT / "plugins/termin/skills/termin-scene-authoring/scripts/generate_lighting.py"


def _run(cwd, *args, code=0):
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    result = subprocess.run([_TERMIN, *args], cwd=cwd, env=env, text=True, capture_output=True, timeout=60)
    assert result.returncode == code, result.stdout + result.stderr
    return result.stdout


@pytest.fixture(scope="module")
def canopy_template(tmp_path_factory):
    project = tmp_path_factory.mktemp("canopy")
    project_file = project / "Probe.terminproj"
    project_file.write_text('{"name":"Probe","version":1}', encoding="utf-8")
    _run(project, "python", _GENERATOR, project_file)
    return project


@pytest.fixture
def scene(tmp_path, canopy_template):
    # Every test edits the source scene or sidecar. Share only the generated input.
    project = tmp_path / "Canopy demo"
    shutil.copytree(canopy_template, project, ignore=shutil.ignore_patterns(".termin"))
    return project / "Scenes/Probe.scene"


def _compile_bytecode(source: Path, cache: Path):
    # Keep the host read-only. Only this explicit compilation writes pyc files.
    python = ("python", "-I", "-X", f"pycache_prefix={cache}")
    _run(cache, *python, "-m", "compileall", "-q", "--invalidation-mode", "checked-hash", source)
    return python


@pytest.fixture(scope="module")
def cached_python(tmp_path_factory):
    cache = tmp_path_factory.mktemp("cli-bytecode")
    layout = json.loads(_run(cache, "python", "--termin-info"))
    return _compile_bytecode(Path(layout["stdlib"]), cache)


@pytest.fixture
def _bake(cached_python):
    def run(scene, *args, code=0):
        # Match the installed dispatcher's isolated module invocation. Keep
        # argument/diagnostic cases on the public subcommand itself.
        command = ("bake-lighting",) if code == 2 else (*cached_python, "-m", "termin.player.bake_lighting")
        return json.loads(_run(scene.parents[1], *command, "Scenes/Probe.scene", *args, code=code))

    return run


def test_cached_bake_matches_installed_command_without_cache(scene, cached_python):
    args = ("Scenes/Probe.scene", "--check")
    direct = _run(scene.parents[1], "bake-lighting", *args, code=1)
    cached = _run(scene.parents[1], *cached_python, "-m", "termin.player.bake_lighting", *args, code=1)
    assert cached == direct


def test_cli_bytecode_is_isolated_and_checks_source_content(tmp_path, monkeypatch):
    cache = tmp_path / "cache"
    cache.mkdir()
    source = tmp_path / "source"
    source.mkdir()
    probe = source / "probe.py"
    probe.write_bytes(b"print('first')\n")
    stamp = probe.stat().st_mtime_ns
    (tmp_path / "sitecustomize.py").write_text("print('unexpected site')", encoding="utf-8")
    monkeypatch.setenv("PYTHONPATH", str(tmp_path))
    monkeypatch.setenv("PYTHONPYCACHEPREFIX", str(tmp_path / "unwanted"))
    python = _compile_bytecode(source, cache)
    bytecode, = cache.rglob("probe.*.pyc")
    original = bytecode.read_bytes()
    assert int.from_bytes(original[4:8], "little") == 3  # PEP 552 checked hash.
    command = (*python, "-c", "import sys; sys.path.insert(0, sys.argv[1]); import probe", source)
    assert _run(tmp_path, *command).strip() == "first"
    replacement = source / "new.py"
    replacement.write_bytes(b"print('other')\n")
    os.utime(replacement, ns=(stamp, stamp))
    replacement.replace(probe)
    assert _run(tmp_path, *command).strip() == "other"
    assert bytecode.read_bytes() == original
    assert not (source / "__pycache__").exists()
    assert not (tmp_path / "unwanted").exists()


@pytest.fixture
def layered_scene(scene):
    base = scene.rename(scene.with_name("Base.scene"))
    middle = scene.with_name("Yard.scene")
    graph = json.loads(base.read_bytes())["scene"]
    canopy = next(item for item in graph["entities"] if item["name"] == "Canopy")
    roof = canopy["children"][0]

    def layer(path, uid, parent, parent_uid, edits):
        path.write_text(json.dumps({
            "version": "1.0", "derived_scene": {
                "uuid": uid, "base": {"path": f"Scenes/{parent.name}", "uuid": parent_uid},
                "overrides": {"entities": edits},
            },
        }), encoding="utf-8")

    layer(middle, "yard", base, graph["uuid"], {canopy["uuid"]: {"suppressed": True}})
    # Rescue only the roof from the suppressed canopy; all four piers stay hidden.
    layer(scene, "probe", middle, "yard", {roof["uuid"]: {
        "placement": {"parent": None}, "fields": {"transform.position": [3, 0, 2.6]},
    }})
    return base, middle, scene


def test_derived_bake_matches_flat_scene_and_tracks_inherited_geometry(layered_scene, _bake):
    base, middle, scene = layered_scene
    inputs = {path: path.read_bytes() for path in layered_scene}
    graph = json.loads(inputs[base])["scene"]
    artifact = scene.with_suffix(".scene.lighting")
    report = _bake(scene)
    assert report["scene_uuid"] == "probe" and report["artifact"] == str(artifact)
    assert report["chain"] == [
        {"file": str(base), "uuid": graph["uuid"]}, {"file": str(middle), "uuid": "yard"},
        {"file": str(scene), "uuid": "probe"},
    ]
    assert report["static_meshes"] == 2 and report["triangles"] == 24
    assert _bake(scene, "--check")["status"] == "current"
    assert {path: path.read_bytes() for path in layered_scene} == inputs
    assert list(scene.parent.glob("*.lighting")) == [artifact]
    saved = artifact.read_bytes()

    changed = json.loads(inputs[base])
    hidden = next(item for item in changed["scene"]["entities"] if item["name"] == "Canopy")
    hidden["pose"]["position"][0] += 1
    base.write_text(json.dumps(changed), encoding="utf-8")
    assert _bake(scene, "--check")["status"] == "current"
    floor = next(item for item in changed["scene"]["entities"] if item["name"] == "Floor")
    floor["scale"][0] += 1
    base.write_text(json.dumps(changed), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert stale["status"] == "stale"
    assert stale["changed_entities"] == [{"name": "Floor", "uuid": floor["uuid"], "change": "modified"}]
    assert artifact.read_bytes() == saved and scene.read_bytes() == inputs[scene]

    changed["scene"]["uuid"] = "unrelated"
    base.write_text(json.dumps(changed), encoding="utf-8")
    error = _bake(scene, "--force", code=2)
    assert "base UUID mismatch" in error["diagnostics"][0]["message"]
    assert artifact.read_bytes() == saved

    # Build the same full graph independently and compare the entire serialized sidecar.
    graph["uuid"] = "probe"
    canopy = next(item for item in graph["entities"] if item["name"] == "Canopy")
    graph["entities"].remove(canopy)
    roof = canopy["children"][0]
    roof["pose"]["position"] = [3, 0, 2.6]
    graph["entities"].append(roof)
    scene.write_text(json.dumps({"scene": graph}), encoding="utf-8")
    assert _bake(scene, "--force")["status"] == "baked"
    assert artifact.read_bytes() == saved


@pytest.mark.parametrize("index", [0, 1, 2], ids=["base", "intermediate", "top"])
def test_source_change_during_trace_preserves_previous_lighting(layered_scene, index, monkeypatch):
    from termin.player import bake_lighting as baker

    scene = layered_scene[-1]
    changed = layered_scene[index]
    artifact = baker.lighting_path(scene)
    assert baker.bake_lighting(scene)["status"] == "baked"
    before = artifact.read_bytes(), artifact.stat().st_mtime_ns
    trace = baker.trace_lighting

    def mutate_source(*args, **kwargs):
        result = trace(*args, **kwargs)
        if index == 0:
            data = json.loads(changed.read_bytes())
            data["scene"]["entities"][0]["pose"]["position"][0] += 1
            changed.write_text(json.dumps(data), encoding="utf-8")
        elif index == 1:
            changed.unlink()
        else:
            changed.write_bytes(changed.read_bytes() + b"\n")
        return result

    monkeypatch.setattr(baker, "trace_lighting", mutate_source)
    result = baker.bake_lighting(scene, spacing=2)
    assert not result["ok"] and result["status"] == "error"
    issue, = result["diagnostics"]
    assert issue["code"] == "scene_changed" and str(changed) in issue["message"]
    assert (artifact.read_bytes(), artifact.stat().st_mtime_ns) == before
    assert not list(scene.parent.glob(".lighting-*"))


def test_bake_is_reproducible_and_tracks_only_static_inputs(scene, _bake):
    artifact = scene.with_suffix(".scene.lighting")
    before = scene.read_bytes()
    assert _bake(scene, "--check", code=1)["status"] == "missing"
    assert not artifact.exists()
    points = ("--probe", "-3", "0", "1", "--probe", "3", "0", "1", "--probe", "100", "0", "1")
    report = _bake(scene, "--spacing", "0.5", *points)
    assert report["status"] == "baked" and report["ok"]
    timings = report["timings_seconds"]
    assert timings["probe_bsp"] == 0 and 0 <= timings["probe_trace"] <= timings["total"]
    assert "lightmap" not in timings and "surfaces" not in timings
    assert report["static_meshes"] == 6 and report["triangles"] == 72
    assert report["grid"]["size"] == [31, 19, 10]
    assert report["file"] == str(scene) and report["artifact"] == str(artifact)
    inside, outside, distant = report["probes"]
    assert inside["sky_visibility"] < 0.3 and outside["sky_visibility"] > 0.8
    assert not distant["inside"] and distant["sky_visibility"] == 1
    assert scene.read_bytes() == before
    baked = artifact.read_bytes()
    stamp = artifact.stat().st_mtime_ns
    assert _bake(scene)["status"] == "current"
    assert artifact.stat().st_mtime_ns == stamp
    assert _bake(scene, "--force")["status"] == "baked"
    assert artifact.read_bytes() == baked
    assert _bake(scene, "--quality", "final", "--check", code=1)["status"] == "stale"

    data = json.loads(before)
    roots = {item["name"]: item for item in data["scene"]["entities"]}
    roots["Sun"]["components"][0]["data"]["intensity"] = 2.5
    roots["outdoor"]["pose"]["position"][0] = 4
    roof = roots["Canopy"]["children"][0]
    roof["components"][1]["data"]["visible_in_camera"] = True
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert _bake(scene, "--check")["status"] == "current"
    roots["Canopy"]["pose"]["position"][0] = 3
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert stale["status"] == "stale" and not stale["ok"]
    assert len(stale["changed_entities"]) == 5
    assert {"name": "Roof", "uuid": roof["uuid"], "change": "modified"} in stale["changed_entities"]
    assert stale["affected_bounds"]["min"][0] == -6 and stale["affected_bounds"]["max"][0] == 6
    assert artifact.read_bytes() == baked
    new = _bake(scene, "--quality", "final", *points)
    assert new["status"] == "baked" and new["settings"]["spacing"] == 0.5
    assert new["probes"][0]["sky_visibility"] > 0.8
    assert new["probes"][1]["sky_visibility"] < 0.3
    assert _bake(scene, "--check")["settings"] == new["settings"]


def test_bad_bake_inputs_and_corrupt_data_never_replace_the_last_good_result(scene, _bake):
    artifact = scene.with_suffix(".scene.lighting")
    _bake(scene)
    original = artifact.read_bytes()
    for spacing in ("nan", "0", "0.00001"):
        error = _bake(scene, "--spacing", spacing, code=2)
        assert not error["ok"] and "spacing" in error["diagnostics"][0]["message"]
    assert artifact.read_bytes() == original
    artifact.write_bytes(original[:-1])
    error = _bake(scene, "--check", code=2)
    assert error["diagnostics"][0]["code"] == "invalid_artifact"
    assert artifact.read_bytes() == original[:-1]
    assert _bake(scene, "--force")["status"] == "baked"
    assert artifact.read_bytes() == original

    data = json.loads(scene.read_bytes())
    data["scene"]["entities"] = [e for e in data["scene"]["entities"] if e["name"] not in ("Floor", "Canopy")]
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert all(item["change"] == "removed" for item in stale["changed_entities"])
    assert _bake(scene, code=2)["diagnostics"][0]["code"] == "no_static_meshes"
    assert artifact.read_bytes() == original


def test_scene_reopen_keeps_saved_probes_until_the_file_is_missing_or_invalid(scene, _bake):
    _bake(scene)
    _run(scene.parents[1], "python", "-c", """
from pathlib import Path
from termin.engine import SceneKey, SceneRole
from termin.geombase import Vec3
from termin.player import open_authoring_project
from termin.player.bake_lighting import apply_baked_lighting, lighting_path
from termin.render import scene_render_state

with open_authoring_project("Probe.terminproj") as project:
    path = "Scenes/Probe.scene"
    scene = project.scene_manager.load_scene(SceneKey(path, SceneRole.AUTHORING), path)
    state = scene_render_state(scene)
    assert apply_baked_lighting(scene, path) and state.has_sky_visibility
    scene.find_entity_by_name("outdoor").transform.set_local_position(Vec3(1, 0, 0))
    scene.find_entity_by_name("Canopy").transform.set_local_position(Vec3(2, 0, 0))
    assert apply_baked_lighting(scene, path) and state.has_sky_visibility
    assert not apply_baked_lighting(scene, "Other.scene") and not state.has_sky_visibility
    scene.uuid = "another-scene"
    assert apply_baked_lighting(scene, path) and state.has_sky_visibility
    broken = Path("Broken.scene")
    lighting_path(broken).write_bytes(lighting_path(path).read_bytes()[:-1])
    assert not apply_baked_lighting(scene, broken) and not state.has_sky_visibility
""")


def test_attach_atlas_neither_collects_scene_inputs_nor_loads_receiver_assets(tmp_path):
    # Build a tiny valid sidecar without a GPU, including UVs for a real, still-cold receiver.
    (tmp_path / "Demo.terminproj").write_text('{"name":"Demo","version":1}', encoding="utf-8")
    (tmp_path / "Receiver.obj").write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    (tmp_path / "Receiver.obj.meta").write_text('{"uuid":"cold-mesh"}', encoding="utf-8")
    (tmp_path / "Receiver.material").write_text(
        '{"uuid":"cold-surface","shader":"CookTorrancePBR"}', encoding="utf-8",
    )
    _run(tmp_path, "python", "-c", """
from unittest.mock import patch
import numpy as np
from termin.player import open_authoring_project
from termin.player._lighting_artifact import Lighting, lighting_path, settings_for
from termin.player._lighting_lights import LightInputs
from termin.player._lighting_maps import Layout, Lightmap
from termin.player._lighting_probes import probe_grid
from termin.player._lighting_scene import Geometry
from termin.player.bake_lighting import apply_baked_lighting
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state

with open_authoring_project("Demo.terminproj") as project:
    builder = SceneBuilder(project, "Scenes/Probe.scene", scene_uuid="probe")
    receiver = builder.mesh("Receiver", mesh="cold-mesh", material="cold-surface", bake_static=True)
    mesh = builder.asset("mesh", "cold-mesh")
    material = builder.asset("material", "cold-surface")
    assert not mesh.is_loaded and not material.is_loaded
    bounds = {"min": [0, 0, 0], "max": [1, 1, 0]}
    objects = {receiver.uuid: {
        "name": "Receiver", "digest": "old-geometry", "surface_digest": "old-material",
        "bounds": bounds, "triangles": 1, "sections": [[0, 0, 1]],
    }}
    grid = probe_grid(bounds, 1.0, directional=True)
    sky = np.ones(grid["size"][::-1], np.uint8)
    sh = np.ones((*sky.shape, 4, 3), np.float32)
    layout = Layout(1, 1, 1, np.array([[[0, 0], [1, 0], [0, 1]]], np.float32))
    atlas = Lightmap(layout, np.ones((1, 1, 4), np.float32), 1)
    path = builder.save()
    Lighting(builder.scene.uuid, settings_for("preview", 1.0, 1, 1.0), objects, grid, sky, (1, 1, 1),
             sh=sh, lightmap=atlas).write(lighting_path(path))
    assert project.scene_manager.close_scene(builder.key)
    with (
        patch.object(Lighting, "read", side_effect=AssertionError("runtime decoded lighting in Python")) as read,
        patch.object(Geometry, "collect") as geometry,
        patch.object(LightInputs, "collect") as lights,
        patch.object(mesh, "prepare_geometry", wraps=mesh.prepare_geometry) as load_mesh,
        patch.object(material, "prepare_load", wraps=material.prepare_load) as load_material,
    ):
        scene = project.scene_manager.load_scene(builder.key, str(path))
        receiver = scene.find_entity_by_name("Receiver")
        assert receiver.uuid in objects
        state = scene_render_state(scene)
        assert apply_baked_lighting(scene, path)
        assert state.has_lightmaps and state.has_sky_visibility and state.has_directional_lighting
        assert state.baked_lighting.is_valid
        assert not mesh.is_loaded and not material.is_loaded
        scene.remove_entity(receiver)
        scene.uuid = "replacement"
        assert apply_baked_lighting(scene, path)
        assert state.has_lightmaps and state.has_sky_visibility and state.has_directional_lighting
        read.assert_not_called()
        geometry.assert_not_called()
        lights.assert_not_called()
        load_mesh.assert_not_called()
        load_material.assert_not_called()
""")


def _require_surface_bake():
    from termin.render_passes import SurfaceBakePass
    from termin.shader_runtime import resolve_slangc, resolve_termin_shaderc

    if resolve_slangc() is None or resolve_termin_shaderc() is None:
        pytest.skip("surface bake requires slangc and termin_shaderc")
    try:
        SurfaceBakePass()
    except RuntimeError as error:
        if str(error).startswith((
            "Vulkan backend not compiled", "Failed to create Vulkan instance", "No Vulkan-capable GPU found",
        )):
            pytest.skip(str(error))
        raise


@pytest.mark.full(reason="extended lighting bake, lightmap and compatibility scenarios")
def test_rgb_bake_reuses_surfaces_and_tracks_actual_lighting_inputs(scene, _bake):
    _require_surface_bake()
    project = scene.parents[1]
    cache = project / ".termin" / "lighting-cache"
    artifact = scene.with_suffix(".scene.lighting")
    data = json.loads(scene.read_bytes())
    roots = {item["name"]: item for item in data["scene"]["entities"]}
    floor = roots["Floor"]["components"][1]["data"]["_overridden_material_data"]
    for phase in floor["phases_uniforms"]:
        phase["u_emission_color"]["value"] = [1, 0, 0, 1]
        phase["u_emission_intensity"] = 4.0
    scene.write_text(json.dumps(data), encoding="utf-8")
    probes = ("--probe", "0", "0", "1", "--probe", "100", "0", "0")
    assert _bake(scene, "--bounces", "2", "--check", code=1)["status"] == "missing"
    assert not cache.exists()
    red = _bake(scene, "--bounces", "2", *probes)
    assert red["surface_batches"] == 6 and red["surface_cache_hits"] == 0
    assert red["probes"][0]["indirect_rgb"][0] > 0.8
    assert red["probes"][1]["indirect_rgb"] == [0, 0, 0]
    original = artifact.read_bytes()
    assert _bake(scene, "--check", *probes)["probes"] == red["probes"]
    assert _bake(scene, "--force")["surface_cache_hits"] == 0
    assert artifact.read_bytes() == original
    assert "bounces" in _bake(scene, "--bounces", "5", code=2)["diagnostics"][0]["message"]
    assert artifact.read_bytes() == original

    _run(project, "python", "-c", """
from termin.engine import SceneKey, SceneRole
from termin.player import open_authoring_project
from termin.player.bake_lighting import apply_baked_lighting
from termin.render import scene_render_state
from termin.render_components import MeshRenderer

with open_authoring_project("Probe.terminproj") as project:
    path = "Scenes/Probe.scene"
    scene = project.scene_manager.load_scene(SceneKey(path, SceneRole.AUTHORING), path)
    state = scene_render_state(scene)
    assert apply_baked_lighting(scene, path) and state.has_indirect_lighting
    state.ambient_intensity = 0.2
    material = scene.find_entity_by_name("Floor").get_component(MeshRenderer).get_overridden_material()
    material.set_uniform_float("u_emission_intensity", 0.0)
    assert material.uniforms["u_emission_intensity"] == 0.0
    assert apply_baked_lighting(scene, path)
    assert state.has_indirect_lighting and state.has_sky_visibility
""")
    roots["Sun"]["components"][0]["data"]["intensity"] = 3.0
    roots["indoor"]["pose"]["position"][0] = 4.0
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert _bake(scene, "--check")["status"] == "current"
    for phase in floor["phases_uniforms"]:
        phase["u_emission_color"]["value"] = [0, 0, 1, 1]
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert [(obj["name"], obj["reason"]) for obj in stale["changed_entities"]] == [("Floor", "surface")]
    blue = _bake(scene, *probes)
    assert blue["surface_cache_hits"] == 5 and blue["settings"]["bounces"] == 2
    r, g, b = blue["probes"][0]["indirect_rgb"]
    assert b > 0.8 and b > 3 * max(r, g)
    data["scene"]["extensions"]["render_state"]["lighting"]["ambient_intensity"] = 0.0
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert _bake(scene, "--check", code=1)["sky_changed"]
    assert _bake(scene)["surface_cache_hits"] == 6
    for file in cache.glob("*.bin"):
        file.write_bytes(b"truncated")
    assert _bake(scene, "--spacing", "0.75")["surface_cache_hits"] == 0
    assert _bake(scene, "--bounces", "0")["status"] == "baked"
    assert "indirect_rgb" not in _bake(scene, *probes)["probes"][0]


@pytest.mark.full(reason="extended lighting bake, lightmap and compatibility scenarios")
def test_sun_modes_normals_and_live_edits(scene, _bake):
    _require_surface_bake()
    data = json.loads(scene.read_bytes())
    data["scene"]["extensions"]["render_state"]["lighting"]["ambient_intensity"] = 0.0
    sun = next(item for item in data["scene"]["entities"] if item["name"] == "Sun")
    source = sun["components"][0]["data"]
    source.update(bake_mode="mixed", intensity=3.0)
    scene.write_text(json.dumps(data), encoding="utf-8")
    args = ("--probe", "3", "0", "1", "--normal", "0", "0", "2", "--normal", "0", "0", "-1")
    mixed = _bake(scene, "--bounces", "1", *args)
    assert mixed["representation"] == "sh1" and mixed["lights"] == {"mixed": 1, "baked": 0}
    up, down = mixed["probes"][0]["directions"]
    assert up["normal"] == [0, 0, 1]
    assert min(down["diffuse_rgb"]) > max(up["diffuse_rgb"]) + 0.01

    # Shadow map settings and translating a directional light have no effect on the bake.
    source["shadows_enabled"] = False
    sun["pose"]["position"][0] += 5
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert _bake(scene, "--check", *args)["probes"] == mixed["probes"]
    source["bake_mode"] = "baked"
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert stale["changed_lights"] == [{"name": "Sun", "uuid": sun["uuid"], "change": "modified"}]
    assert stale["changed_entities"] == [] and not stale["sky_changed"]
    baked = _bake(scene, *args)
    assert baked["lights"] == {"mixed": 0, "baked": 1} and baked["surface_cache_hits"] == 6
    assert min(baked["probes"][0]["directions"][0]["diffuse_rgb"]) > max(up["diffuse_rgb"]) + 0.2
    assert _bake(scene, "--check", *args)["probes"] == baked["probes"]
    assert _bake(scene, "--check", "--bounces", "0", code=1)["changed_lights"] == []
    for bad in [("--normal", "1", "0", "0"), (*args, "--normal", "0", "0", "0")]:
        assert "--normal" in _bake(scene, "--check", *bad, code=2)["diagnostics"][0]["message"]

    _run(scene.parents[1], "python", "-c", """
from termin.engine import SceneKey, SceneRole
from termin.player import open_authoring_project
from termin.player.bake_lighting import apply_baked_lighting, baked_summary
from termin.render import scene_render_state
from termin.render_components import LightComponent

with open_authoring_project("Probe.terminproj") as project:
    path = "Scenes/Probe.scene"
    scene = project.scene_manager.load_scene(SceneKey(path, SceneRole.AUTHORING), path)
    state = scene_render_state(scene)
    assert baked_summary(path)["lights"] == {"mixed": 0, "baked": 1}
    assert apply_baked_lighting(scene, path) and state.has_directional_lighting
    light = scene.find_entity_by_name("Sun").get_component(LightComponent)
    light.intensity *= 2
    assert apply_baked_lighting(scene, path) and state.has_directional_lighting
""")
    source["bake_mode"] = "dynamic"
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert _bake(scene, "--check", code=1)["changed_lights"][0]["change"] == "removed"
    assert _bake(scene, *args)["probes"][0]["indirect_rgb"] == [0, 0, 0]


@pytest.mark.full(reason="extended lighting bake, lightmap and compatibility scenarios")
def test_room_example_and_spot_parameters_are_checkable_without_baking(tmp_path):
    project = tmp_path / "Demo.terminproj"
    project.write_text('{"name":"Demo","version":1}', encoding="utf-8")
    _run(tmp_path, "python", _GENERATOR.with_name("generate_room.py"), project)
    report = json.loads(_run(tmp_path, "bake-lighting", "Scenes/Room.scene", "--bounces", "2", "--check", code=1))
    assert report["status"] == "missing" and report["lights"] == {"mixed": 1, "baked": 1}
    _run(tmp_path, "python", _GENERATOR.with_name("generate_room.py"), project, "--detail")
    detail = json.loads(_run(tmp_path, "bake-lighting", "Scenes/RoomDetail.scene",
                             "--lightmap-density", "8", "--check", code=1))
    assert detail["settings"]["bounces"] == 2
    assert detail["volumes"][0]["bounds"]["max"] == pytest.approx((2.4, 1.6, 1.9))
    assert detail["lightmap"]["occluders_only"] == 1
    assert {obj["name"]: obj["density"] for obj in detail["lightmap"]["overrides"]} == {
        "Camera wall": 0, "Rug": 32, "Plaster": 32, "Cabinet top": 32,
    }
    assert not (tmp_path / ".termin" / "lighting-cache").exists()
    _run(tmp_path, "python", "-c", """
from termin.geombase import Quat, Vec3
from termin.player import open_authoring_project
from termin.player._lighting_lights import LightInputs
from termin.player.scene_builder import SceneBuilder
from termin.render_components import LightComponent

with open_authoring_project("Demo.terminproj") as project:
    builder = SceneBuilder(project, scene_uuid="lights")
    builder.sun()
    point = builder.light("point", bake_mode="baked", color=(0.8, 0.4, 0.1))
    pivot = builder.entity("pivot")
    spot = builder.light("spot", parent=pivot, light_type="spot", bake_mode="mixed", range=8,
                         direction=(0, 0, -1), inner_angle=0.25, outer_angle=0.5, attenuation=(1, 0, 0.25))
    inputs = LightInputs.collect(builder.scene)
    before = inputs.manifest
    assert len(inputs.mixed) == len(inputs.baked) == 1
    assert inputs.baked[0].range is None
    assert "range_falloff" not in before[point.uuid]["sources"][0]
    from copy import deepcopy
    previous = deepcopy(before)
    del previous[spot.uuid]["sources"][0]["range_falloff"]
    assert inputs.changes(previous) == [{"name": "spot", "uuid": spot.uuid, "change": "modified"}]
    value = inputs.mixed[0]
    assert value.direction.z < -0.999 and value.range == 8
    assert value.inner_angle == 0.25 and value.outer_angle == 0.5 and value.attenuation.quadratic == 0.25
    point.transform.set_local_rotation(Quat.from_axis_angle(Vec3.unit_x(), 1))
    assert not LightInputs.collect(builder.scene).changes(before)
    pivot.transform.set_local_position(Vec3(1, 0, 0))
    diff = LightInputs.collect(builder.scene).changes(before)
    assert diff == [{"name": "spot", "uuid": spot.uuid, "change": "modified"}]
    spot.get_component(LightComponent).enabled = False
    assert LightInputs.collect(builder.scene).changes(before)[0]["change"] == "removed"
""")


@pytest.mark.full(reason="extended lighting bake, lightmap and compatibility scenarios")
def test_sky_v1_is_readable_and_does_not_depend_on_materials(scene, _bake):
    artifact = scene.with_suffix(".scene.lighting")
    _bake(scene)
    raw = artifact.read_bytes()
    header, payload = raw[len(b"TERMIN-LIGHTING 2\n") + 32:].split(b"\n", 1)
    info = json.loads(header)
    info.pop("sky")
    info["settings"].pop("bounces")
    content = json.dumps(info).encode() + b"\n" + payload
    legacy = b"TERMIN-LIGHTING 1\n" + hashlib.sha256(content).digest() + content
    artifact.write_bytes(legacy)
    data = json.loads(scene.read_bytes())
    roof = next(e for e in data["scene"]["entities"] if e["name"] == "Canopy")["children"][0]
    roof["components"][1]["data"]["material"].update(
        name="NormalizedPBR", uuid="00000000-0001-0000-0001-000000000003",
    )
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert _bake(scene, "--check")["settings"]["bounces"] == 0
    error = _bake(scene, "--bounces", "1", code=2)["diagnostics"][0]["message"]
    assert "Roof" in error and "standard-pbr" in error
    assert artifact.read_bytes() == legacy


@pytest.mark.full(reason="extended lighting bake, lightmap and compatibility scenarios")
@pytest.mark.parametrize("revision", [1, 2, 3])
def test_lightmap_recovery_report_and_legacy_sampling_upgrade(tmp_path, _bake, revision):
    _require_surface_bake()
    (tmp_path / "Demo.terminproj").write_text('{"name":"Demo","version":1}', encoding="utf-8")
    _run(tmp_path, "python", "-c", """
from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder

with open_authoring_project("Demo.terminproj") as project:
    b = SceneBuilder(project, "Scenes/Probe.scene", scene_uuid="seam")
    b.mesh("Floor", position=(1, 0.5, -0.05), scale=(2, 1, 0.1), bake_static=True)
    b.mesh("Trim", position=(0.88, 0.5, 0.004), scale=(0.021, 1, 0.009), bake_static=True)
    b.save()
""")
    scene = tmp_path / "Scenes/Probe.scene"
    artifact = scene.with_suffix(".scene.lighting")
    report = _bake(scene, "--lightmap-density", "4", "--quality", "final")
    sampling = report["lightmap"]["sampling"]
    assert sampling["revision"] == 4 and sampling["seam_samples"] == 0
    assert sampling["positions_per_texel"] == 4 and sampling["recovered_texels"] >= 4
    floor = [item for item in sampling["recoveries"] if item["name"] == "Floor"]
    assert sum(item["texels"] for item in floor) == 4
    for item in floor:
        assert item["uuid"] and item["section"] == 0 and item["triangle"] in (2, 3)
        assert item["position"][0] == pytest.approx(0.875, abs=2e-5)
    assert _bake(scene, "--check")["lightmap"]["sampling"] == sampling

    # Earlier sampling revisions can reuse the layout and need new samples.
    saved = artifact.read_bytes()
    magic = b"TERMIN-LIGHTING 6\n"
    header, data = saved[len(magic) + 32:].split(b"\n", 1)
    info = json.loads(header)
    if revision == 1:
        del info["lightmap"]["sampling"]
    else:
        info["lightmap"]["sampling"]["revision"] = revision
        if revision < 3:
            del info["lightmap"]["sampling"]["seam_samples"]
    header = json.dumps(info).encode() + b"\n"
    legacy = magic + hashlib.sha256(header + zlib.decompress(data)).digest() + header + data
    artifact.write_bytes(legacy)
    check = _bake(scene, "--check", code=1)
    assert check["status"] == "stale" and check["lightmap_layout_reused"]
    assert "lightmap sampling changed" in check["diagnostics"][0]["message"]
    assert artifact.read_bytes() == legacy
    updated = _bake(scene)
    assert updated["status"] == "baked" and updated["lightmap_layout_reused"]
    assert updated["lightmap"] == report["lightmap"]
    assert artifact.read_bytes() == saved


def test_local_volume_keeps_distant_occlusion_and_invalidates_after_edit(tmp_path, _bake):
    _require_surface_bake()
    (tmp_path / "Demo.terminproj").write_text('{"name":"Demo","version":1}', encoding="utf-8")
    _run(tmp_path, "python", "-c", """
import math
from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state

with open_authoring_project("Demo.terminproj") as project:
    b = SceneBuilder(project, "Scenes/Probe.scene", scene_uuid="local-probes")
    scene_render_state(b.scene).ambient_intensity = 0
    b.mesh("Floor", position=(0, 0, -0.1), scale=(12, 4, 0.2), bake_static=True)
    # The roof lies beyond even the diagonal of the local grid.
    b.mesh("Roof", position=(-2, 0, 9), scale=(3, 3, 0.2), bake_static=True, lightmap_scale=0)
    b.light_probe_volume("Door", position=(-2, 0, 1), size=(1, 1, 1), spacing=0.25, blend_distance=0.5)
    b.sun(direction=(0, 0, -1), bake_mode="baked", intensity=math.pi)
    b.save()
""")
    scene = tmp_path / "Scenes/Probe.scene"
    path = scene.with_suffix(".scene.lighting")
    args = ("--probe", "-2", "0", "1", "--probe", "-1.25", "0", "1",
            "--probe", "2", "0", "1", "--normal", "0", "0", "1")
    estimate = _bake(scene, "--check", "--spacing", "1", "--lightmap-density", "2", code=1)
    assert estimate["probe_atlas"]["estimated_without_bsp"] and not path.exists()
    assert estimate["volumes"][0]["grid"]["spacing"] == 0.25
    report = _bake(scene, "--spacing", "1", "--lightmap-density", "2", *args)
    timings = report["timings_seconds"]
    for stage in ("prepare", "surfaces", "bvh", "probe_trace", "probe_bsp", "lightmap", "write"):
        assert 0 <= timings[stage] <= timings["total"]
    assert "timings_seconds" not in estimate
    assert report["probe_atlas"]["probes"] == report["grid"]["probes"] + report["volumes"][0]["grid"]["probes"]
    assert report["storage"]["file_bytes"] == path.stat().st_size
    assert report["storage"]["gpu_texture_bytes"] > report["probe_atlas"]["gpu_bytes"]
    room, fade, world = report["probes"]
    assert room["weights"] == [{"uuid": report["volumes"][0]["uuid"], "weight": 1.0}]
    assert [entry["weight"] for entry in fade["weights"]] == [0.5, 0.5]
    assert world["weights"] == [{"uuid": None, "weight": 1.0}]
    assert max(room["directions"][0]["surface_rgb"]) < 0.1
    assert min(world["directions"][0]["surface_rgb"]) > 0.5
    saved = path.read_bytes()
    current = _bake(scene, "--check", *args)
    assert current["probes"] == report["probes"]
    assert "timings_seconds" not in current
    assert _bake(scene, "--force", *args)["probes"] == report["probes"] and path.read_bytes() == saved
    data = json.loads(scene.read_bytes())
    door = next(item for item in data["scene"]["entities"] if item["name"] == "Door")
    door["pose"]["position"][0] += 4
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert stale["changed_volumes"] == [door["uuid"]] and stale["lightmap_layout_reused"]
    assert "local probe volumes changed" in stale["diagnostics"][0]["message"]
    assert path.read_bytes() == saved
    assert _bake(scene, *args)["probes"][2]["weights"][0]["uuid"] == door["uuid"]
    assert _bake(scene, "--check")["status"] == "current"
    assert "LightProbeVolume" in _bake(scene, "--check", "--bounces", "0", code=2)["diagnostics"][0]["message"]


def test_scaled_lightmap_keeps_occluders_and_rebuilds_only_receiver_layout(tmp_path, _bake):
    _require_surface_bake()
    (tmp_path / "Demo.terminproj").write_text('{"name":"Demo","version":1}', encoding="utf-8")
    _run(tmp_path, "python", "-c", """
import math
from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state

with open_authoring_project("Demo.terminproj") as project:
    b = SceneBuilder(project, "Scenes/Probe.scene", scene_uuid="local-density")
    scene_render_state(b.scene).ambient_intensity = 0
    b.mesh("Roof", position=(-2, 0, 1.25), scale=(2, 2, 0.1), bake_static=True, lightmap_scale=0)
    b.mesh("Interior", position=(-2, 0, 0), bake_static=True, lightmap_scale=4)
    b.mesh("Exterior", position=(2, 0, 0), bake_static=True)
    b.sun(direction=(0, 0, -1), bake_mode="baked", intensity=math.pi)
    b.save()
""")
    scene = tmp_path / "Scenes/Probe.scene"
    path = scene.with_suffix(".scene.lighting")
    args = ("--lightmap-probe", "Interior", "0", "2", "0.3", "0.3",
            "--lightmap-probe", "Exterior", "0", "2", "0.3", "0.3")
    estimate = _bake(scene, "--lightmap-density", "4", "--check", code=1)
    assert not path.exists()
    report = _bake(scene, "--lightmap-density", "4", *args)
    assert report["static_meshes"] == 3 and report["triangles"] == 36
    atlas = report["lightmap"]
    assert atlas["instances"] == 2 and atlas["occluders_only"] == 1
    assert {row["name"]: row["density"] for row in atlas["overrides"]} == {"Interior": 16, "Roof": 0}
    assert atlas["charts"] == 12 and atlas["size"] == estimate["lightmap"]["size"]
    shaded, lit = report["lightmap_probes"]
    assert max(shaded["diffuse_rgb"]) < 0.25 and min(lit["diffuse_rgb"]) > 0.95
    assert path.read_bytes().startswith(b"TERMIN-LIGHTING 7\n")
    assert _bake(scene, "--check", *args)["lightmap_probes"] == [shaded, lit]
    _run(tmp_path, "python", "-c", """
from pathlib import Path
from termin.render import BakedLighting
assert BakedLighting.load(Path("Scenes/Probe.scene.lighting").resolve()) is not None
""")
    error = _bake(scene, "--check", "--lightmap-probe", "Roof", "0", "2", "0", "0", code=2)
    assert "Lightmap Scale 0" in error["diagnostics"][0]["message"]
    data = json.loads(scene.read_bytes())
    entities = {e["name"]: e for e in data["scene"]["entities"]}
    entities["Roof"]["pose"]["position"][0] += 4
    scene.write_text(json.dumps(data), encoding="utf-8")
    moved = _bake(scene, *args)
    assert moved["lightmap_layout_reused"] and moved["lightmap_probes"][0]["uv"] == shaded["uv"]
    assert min(moved["lightmap_probes"][0]["diffuse_rgb"]) > 0.95
    assert max(moved["lightmap_probes"][1]["diffuse_rgb"]) < 0.25
    renderer = next(c["data"] for c in entities["Interior"]["components"] if c["type"] == "MeshRenderer")
    renderer["lightmap_scale"] = 0
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert not stale["lightmap_layout_reused"] and stale["changed_entities"][0]["reason"] == "lightmap_scale"
    assert _bake(scene)["lightmap"]["instances"] == 1
    renderer["lightmap_scale"] = -1
    scene.write_text(json.dumps(data), encoding="utf-8")
    assert "Lightmap Scale" in _bake(scene, "--check", code=2)["diagnostics"][0]["message"]


@pytest.mark.full(reason="extended lighting bake, lightmap and compatibility scenarios")
def test_static_lightmaps_separate_instances_and_preserve_dynamic_probes(tmp_path, _bake):
    _require_surface_bake()
    project = tmp_path / "Demo.terminproj"
    project.write_text('{"name":"Demo","version":1}', encoding="utf-8")
    _run(tmp_path, "python", "-c", """
import math
from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state

with open_authoring_project("Demo.terminproj") as project:
    b = SceneBuilder(project, "Scenes/Probe.scene", scene_uuid="two-instances")
    scene_render_state(b.scene).ambient_intensity = 0
    for name, x in (("Left", -2), ("Right", 2)):
        b.mesh(name, position=(x, 0, 0), bake_static=True)
    b.mesh("Roof", position=(-2, 0, 1.25), scale=(2, 2, 0.1), bake_static=True, visible_in_camera=False)
    b.mesh("Moving", position=(0, 0, 0))
    b.sun(direction=(0, 0, -1), bake_mode="baked", intensity=math.pi)
    b.save()
""")
    scene = tmp_path / "Scenes/Probe.scene"
    artifact = scene.with_suffix(".scene.lighting")
    original = scene.read_bytes()
    density = ("--lightmap-density", "8")
    args = ("--lightmap-probe", "Left", "0", "2", "0.3", "0.3",
            "--lightmap-probe", "Right", "0", "2", "0.3", "0.3", "--probe", "2", "0", "1")
    estimate = _bake(scene, *density, "--check", code=1)
    assert estimate["status"] == "missing" and estimate["lightmap"]["texels"] is None
    assert not artifact.exists() and not (tmp_path / ".termin" / "lighting-cache").exists()
    report = _bake(scene, *density, *args)
    assert report["representation"] == "sh1" and report["settings"]["bounces"] == 2
    assert report["lightmap"]["size"] == estimate["lightmap"]["size"]
    assert report["lightmap"]["instances"] == report["lightmap"]["sections"] == 3
    assert report["lightmap"]["charts"] == 18 and report["lightmap"]["texels"] > 0
    assert not report["lightmap_layout_reused"] and report["probes"][0]["indirect_rgb"][0] > 0
    left, right = report["lightmap_probes"]
    assert left["uv"] != right["uv"] and left["uuid"] != right["uuid"]
    assert max(left["diffuse_rgb"]) < 0.25 and min(right["diffuse_rgb"]) > 0.95
    assert left["sky_visibility"] < right["sky_visibility"]
    assert scene.read_bytes() == original
    saved = artifact.read_bytes()
    magic = b"TERMIN-LIGHTING 6\n"
    assert saved.startswith(magic)
    offset = saved.index(b"\n", len(magic) + 32) + 1
    raw = zlib.decompress(saved[offset:])
    assert len(raw) > len(saved) - offset
    # Version 4 had no BSP and used uncompressed arrays. It can still
    # supply a layout, but must be rebaked to enable visibility masking.
    info = json.loads(saved[len(magic) + 32:offset])
    count = info["grid"]["probes"]
    legacy = raw[:25 * count] + raw[29 * count + 24 * info.pop("bsp_nodes"):]
    content = json.dumps(info).encode() + b"\n" + legacy
    artifact.write_bytes(b"TERMIN-LIGHTING 4\n" + hashlib.sha256(content).digest() + content)
    stale = _bake(scene, "--check", *args, code=1)
    assert stale["lightmap_layout_reused"] and "probe visibility" in stale["diagnostics"][0]["message"]
    for invalid in (saved[:-1], saved + b"trailing", saved[:offset] + b"bad", saved[:offset] + zlib.compress(raw[:-1])):
        artifact.write_bytes(invalid)
        assert not _bake(scene, "--check", code=2)["ok"]
    artifact.write_bytes(saved)
    check = _bake(scene, "--check", *args)
    assert check["status"] == "current" and check["lightmap_probes"] == [left, right]
    assert _bake(scene, "--force")["status"] == "baked" and artifact.read_bytes() == saved
    for bad in [("--lightmap-density", "nan"), ("--lightmap-density", "8192"),
                ("--bounces", "0", *density), ("--lightmap-probe", "Moving", "0", "2", "0", "0"),
                ("--lightmap-probe", "Left", "1", "2", "0", "0"),
                ("--lightmap-probe", "Left", "0", "2", "1", "1")]:
        assert not _bake(scene, "--check", *bad, code=2)["ok"]
    assert artifact.read_bytes() == saved

    _run(tmp_path, "python", "-c", """
from termin.engine import SceneKey, SceneRole
from termin.geombase import Vec3
from termin.mesh.components import MeshComponent
from termin.player import open_authoring_project
from termin.player.bake_lighting import apply_baked_lighting
from termin.render import scene_render_state
from termin.render_components import MeshRenderer

with open_authoring_project("Demo.terminproj") as project:
    path = "Scenes/Probe.scene"
    scene = project.scene_manager.load_scene(SceneKey(path, SceneRole.AUTHORING), path)
    state = scene_render_state(scene)
    left, right = [scene.find_entity_by_name(name) for name in ("Left", "Right")]
    source = left.get_component(MeshComponent).mesh
    raw = source.get_vertices_buffer().tobytes()
    assert apply_baked_lighting(scene, path) and state.has_lightmaps and state.has_directional_lighting
    assert left.get_component(MeshRenderer).material.uuid == right.get_component(MeshRenderer).material.uuid
    assert source.uuid == right.get_component(MeshComponent).mesh.uuid
    assert source.get_vertices_buffer().tobytes() == raw and source.mesh.layout.find("lightmap_uv") is None
    scene.find_entity_by_name("Moving").transform.set_local_position(Vec3(1, 0, 2))
    assert apply_baked_lighting(scene, path) and state.has_lightmaps
    left.transform.set_local_position(Vec3(-3, 0, 0))
    scene.remove_entity(right)
    assert apply_baked_lighting(scene, path) and state.has_lightmaps and state.has_directional_lighting
    assert not apply_baked_lighting(scene, "Missing.scene")
    assert not state.has_lightmaps and not state.has_directional_lighting and not state.has_sky_visibility
""")
    data = json.loads(original)
    roots = {item["name"]: item for item in data["scene"]["entities"]}
    roots["Sun"]["components"][0]["data"]["intensity"] *= 2
    roots["Moving"]["pose"]["position"][0] += 1
    data["scene"]["entities"].reverse()
    scene.write_text(json.dumps(data), encoding="utf-8")
    stale = _bake(scene, "--check", code=1)
    assert stale["changed_lights"][0]["name"] == "Sun" and stale["lightmap_layout_reused"]
    brighter = _bake(scene, *args)
    assert brighter["surface_cache_hits"] == 3 and brighter["lightmap_layout_reused"]
    assert brighter["lightmap_probes"][1]["uv"] == right["uv"]
    assert brighter["lightmap_probes"][1]["diffuse_rgb"] == pytest.approx([2 * x for x in right["diffuse_rgb"]])
    assert not _bake(scene, "--lightmap-density", "4", "--check", code=1)["lightmap_layout_reused"]
    probes_only = _bake(scene, "--lightmap-density", "0")
    assert probes_only["representation"] == "sh1" and "lightmap" not in probes_only
    assert artifact.read_bytes().startswith(b"TERMIN-LIGHTING 6\n")


def test_surface_inputs_track_pixels_and_sampler_changes_without_a_device(scene):
    _run(scene.parents[1], "python", "-c", """
import numpy as np
from termin.engine import SceneKey, SceneRole
from termin.graphics import TcTexture, TextureEncoding, TextureFilter
from termin.player import open_authoring_project
from termin.player._lighting_scene import Geometry
from termin.render_components import MeshRenderer

with open_authoring_project("Probe.terminproj") as project:
    path = "Scenes/Probe.scene"
    scene = project.scene_manager.load_scene(SceneKey(path, SceneRole.AUTHORING), path)
    floor = scene.find_entity_by_name("Floor")
    material = floor.get_component(MeshRenderer).get_overridden_material()

    def set_pixels(value):
        tex = TcTexture.from_data(
            np.full((2, 2, 4), value, np.uint8), 2, 2, 4, uuid="bake-floor-texture",
            name="BakeFloor", encoding=TextureEncoding.SRGB,
        )
        tex.set_filters(TextureFilter.LINEAR, TextureFilter.LINEAR, TextureFilter.LINEAR)
        assert material.set_texture("u_albedo_texture", tex) > 0
        return tex

    def signature():
        return Geometry.collect(scene, keep_triangles=False, include_materials=True).objects[floor.uuid]

    texture = set_pixels(128)
    first = signature()
    version = texture.version
    texture.set_filters(TextureFilter.NEAREST, TextureFilter.LINEAR, TextureFilter.LINEAR)
    assert texture.version == version
    assert signature()["surface_digest"] != first["surface_digest"]
    set_pixels(128)
    assert signature() == first
    set_pixels(200)
    changed = signature()
    assert changed["digest"] == first["digest"]
    assert changed["surface_digest"] != first["surface_digest"]
""")
