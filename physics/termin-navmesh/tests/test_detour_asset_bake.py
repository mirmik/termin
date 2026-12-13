"""Verify that installed SDK scripts can publish and reload a Detour asset."""

import base64
import json
import os
from pathlib import Path
import subprocess
import sys


_UUID = "75293970-9ea1-46c0-a57f-74c864193c93"
_WRITE = """
import sys
from pathlib import Path

import numpy as np

from termin.engine import SceneKey, SceneRole
from termin.navmesh import DetourPathfindingWorldComponent, NavMeshKeeperComponent, RecastNavMeshBuilderComponent
from termin.player import open_authoring_project

path = Path(sys.argv[1])
uuid = sys.argv[2]
project_file = Path(sys.argv[3])
builder = RecastNavMeshBuilderComponent()
builder.cell_size = 0.2
builder.cell_height = 0.1
builder.agent_radius = 0.1
builder.min_region_area = 0
builder.merge_region_area = 0
builder.build_detail_mesh = True
vertices = np.array([[-2, 0, -2], [2, 0, -2], [2, 0, 2], [-2, 0, 2]], dtype=np.float32)
triangles = np.array([[0, 2, 1], [0, 3, 2]], dtype=np.int32)
areas = np.array([9, 9], dtype=np.uint8)
with open_authoring_project(project_file) as project:
    navmesh_uuid = builder.bake_detour_asset(path, uuid, vertices, triangles, triangle_area_ids=areas)
    assert navmesh_uuid == uuid
    manager = project.scene_manager
    key = SceneKey("Floor.scene", SceneRole.AUTHORING)
    floor = manager.create_scene(key).create_entity("Floor")
    keeper = NavMeshKeeperComponent()
    keeper.navmesh_uuid = navmesh_uuid
    floor.add_component(keeper)
    world = DetourPathfindingWorldComponent()
    world.navmesh_uuid = navmesh_uuid
    floor.add_component(world)
    assert manager.save_scene(key, str(project.project_root / "Floor.scene"))

original = path.read_bytes()
sidecar = path.with_suffix(".navmesh.meta")
original_meta = sidecar.read_bytes()
triangles[0, 2] = 4
unpublished = path.with_name("invalid.navmesh")
for target in (path, unpublished):
    try:
        builder.bake_detour_asset(target, uuid, vertices, triangles)
    except RuntimeError as error:
        assert str(target) in str(error) and "out of range" in str(error)
    else:
        raise AssertionError("invalid triangle was accepted")
assert path.read_bytes() == original and sidecar.read_bytes() == original_meta
assert not unpublished.exists() and not unpublished.with_suffix(".navmesh.meta").exists()

triangles[0, 2] = 1
vertices[0, 0] = np.nan
try:
    builder.bake_detour_asset(unpublished, uuid, vertices, triangles)
except RuntimeError as error:
    assert str(unpublished) in str(error) and "non-finite coordinate" in str(error)
else:
    raise AssertionError("non-finite coordinate was accepted")
assert not unpublished.exists() and not unpublished.with_suffix(".navmesh.meta").exists()

vertices[0, 0] = -2
blocked = path.with_name("blocked.navmesh")
blocked_meta = blocked.with_suffix(".navmesh.meta")
blocked.write_bytes(b"existing payload")
blocked_meta.mkdir()
try:
    builder.bake_detour_asset(blocked, uuid, vertices, triangles)
except RuntimeError as error:
    assert str(blocked_meta) in str(error)
else:
    raise AssertionError("invalid metadata destination was accepted")
assert blocked.read_bytes() == b"existing payload"
assert blocked_meta.is_dir() and not blocked.with_suffix(".navmesh.staging").exists()
blocked.unlink()
blocked_meta.rmdir()
"""
_READ = """
import base64
import json
from pathlib import Path
import sys

from termin.engine import SceneKey, SceneRole
from termin.geombase import Vec3
from termin.navmesh import DetourPathfindingWorldComponent, NavMeshKeeperComponent, TcNavMesh, PathfindingWorld
from termin.player import open_authoring_project

with open_authoring_project(sys.argv[1]) as project:
    uuid = sys.argv[2]
    asset = project.resource_manager.get_navmesh_asset_by_uuid(uuid)
    assert asset is not None and asset.uuid == uuid
    navmesh = TcNavMesh.from_uuid(uuid)
    assert navmesh.is_valid and not navmesh.is_loaded
    key = SceneKey("Floor.scene", SceneRole.AUTHORING)
    scene = project.scene_manager.load_scene(key, str(project.project_root / "Floor.scene"))
    floor = scene.find_entity_by_name("Floor")
    assert floor.get_component(NavMeshKeeperComponent).navmesh_uuid == uuid
    world = floor.get_component(DetourPathfindingWorldComponent)
    assert world.navmesh_uuid == uuid
    path = world.find_detailed_path((-1.0, -1.0, 0.2), (1.0, 1.0, 0.2))
    assert navmesh.is_loaded and world.is_ready() and len(path) >= 2
    navigation = PathfindingWorld.ensure_scene(scene)
    navigation.rebuild_from_scene()
    route = navigation.find_detailed_path_world(Vec3(-1, -1, 0.2), Vec3(1, 1, 0.2))
    assert route.success and not route.partial
    assert path[0]["point"][:2] == [-1.0, -1.0]
    assert path[-1]["point"][:2] == [1.0, 1.0]
    assert {point["area"] for point in path if point["poly_ref"]} == {9}

    # A bad replacement must fail without discarding the previous graph.
    content = Path(asset.source_path).read_text(encoding="utf-8")
    if json.loads(content)["version"] == 3:
        version = navmesh.version
        for problem in ("missing", "damaged", "mismatched"):
            document = json.loads(content)
            if problem == "missing":
                del document["surface_graph"]
            else:
                record = document["surface_graph"] if problem == "damaged" else document["tiles"][0]
                data = bytearray(base64.b64decode(record["data"]))
                data[-1] ^= 1
                record["data"] = base64.b64encode(data).decode("ascii")
            try:
                asset._parse_content(json.dumps(document))
            except (ValueError, RuntimeError) as error:
                assert "surface_graph" in str(error) or "checksum mismatch" in str(error)
            else:
                raise AssertionError(f"accepted {problem} v3 asset")
            assert navmesh.version == version and world.is_ready()
        route = navigation.find_detailed_path_world(Vec3(-1, -1, 0.2), Vec3(1, 1, 0.2))
        assert route.success and not route.partial
"""


def _run_sdk_script(script: str, *args: Path | str) -> None:
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    result = subprocess.run(
        [sys.executable, "-I", "-c", script, *map(str, args)],
        env=env, capture_output=True, text=True, timeout=30, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_installed_sdk_detour_bake_is_reproducible_and_loads_by_uuid(tmp_path):
    project = tmp_path / "NavMesh.terminproj"
    project.write_text('{"name":"NavMesh","version":1}', encoding="utf-8")
    output = tmp_path / "navmeshes" / "Площадка.navmesh"
    metadata = output.with_suffix(".navmesh.meta")
    scene = tmp_path / "Floor.scene"

    _run_sdk_script(_WRITE, output, _UUID, project)
    first = output.read_bytes(), metadata.read_bytes()
    payload = json.loads(first[0])
    assert payload["format"] == "termin.detour_navmesh"
    assert payload["version"] == json.loads(first[1])["version"] == 3
    graph = payload["surface_graph"]
    assert graph["data_encoding"] == "base64"
    assert len(base64.b64decode(graph["data"], validate=True)) == graph["data_size"] > 0
    assert json.loads(first[1])["uuid"] == _UUID
    first_scene = json.loads(scene.read_bytes())

    _run_sdk_script(_WRITE, output, _UUID, project)
    assert (output.read_bytes(), metadata.read_bytes()) == first
    for saved in (first_scene, json.loads(scene.read_bytes())):
        components = saved["scene"]["entities"][0]["components"]
        refs = {component["type"]: component["data"]["navmesh"] for component in components}
        for component_type in ("NavMeshKeeperComponent", "DetourPathfindingWorldComponent"):
            assert refs[component_type]["type"] == "uuid"
            assert refs[component_type]["uuid"] == _UUID
    _run_sdk_script(_READ, project, _UUID)

    # Existing v2 files have only the tile and still support a world query.
    payload.pop("surface_graph")
    payload["version"] = 2
    output.write_text(json.dumps(payload), encoding="utf-8")
    metadata.write_text(json.dumps({**json.loads(first[1]), "version": 2}), encoding="utf-8")
    _run_sdk_script(_READ, project, _UUID)
