import gc
from pathlib import Path
from unittest.mock import patch
from uuid import uuid4

import numpy as np
import pytest

from termin_assets import PluginPreLoader, PreLoadResult, read_spec_file, write_spec_file
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.default_assets.mesh.asset import MeshAsset
from termin.default_assets.mesh.asset_plugin import create_import_plugin
from termin.mesh import Mesh3, TcMesh, tc_mesh_ensure_loaded, tc_mesh_is_loaded


TRIANGLE_OBJ = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"


@pytest.fixture
def triangle():
    return Mesh3(
        vertices=np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], dtype=np.float32),
        triangles=np.array([[0, 1, 2]], dtype=np.uint32),
        name="triangle",
    )


def test_mesh_asset_wraps_mesh3(triangle) -> None:
    asset = MeshAsset.from_mesh3(triangle, name="triangle", source_path="/tmp/triangle.obj")
    assert asset.name == "triangle"
    assert asset.mesh_data is not None
    assert asset.mesh_data.is_valid
    assert asset.get_vertex_count() == 3
    assert asset.get_triangle_count() == 1
    assert asset.source_path == Path("/tmp/triangle.obj")


def test_mesh_native_resource_lazy_loads_by_canonical_uuid(tmp_path: Path, plugin_manager) -> None:
    path = tmp_path / "triangle.obj"
    path.write_text(TRIANGLE_OBJ, encoding="utf-8")
    uuid = "lazy-mesh-uuid"
    plugin_manager.register_file(PreLoadResult("mesh", str(path), uuid=uuid, spec_data={"uuid": uuid}))

    asset = plugin_manager.get_mesh_asset_by_uuid(uuid)
    resource = TcMesh.from_uuid(uuid)
    assert resource.is_valid
    assert not tc_mesh_is_loaded(resource)
    assert tc_mesh_ensure_loaded(resource)
    assert tc_mesh_is_loaded(resource)
    assert asset.is_loaded


@pytest.mark.parametrize("consumer", ["raycast", "renderer", "vertices"])
def test_scene_mesh_reference_stays_lazy_until_geometry_is_used(tmp_path: Path, consumer: str, plugin_manager) -> None:
    from termin.bootstrap import bootstrap_player
    from termin.geombase import Ray3, Vec3
    from termin.mesh.components import MeshComponent
    from termin.render import RENDER_PHASE_NORMAL
    from termin.render_components import MeshRenderer
    from termin.scene import TcScene

    bootstrap_player()
    uuid = str(uuid4())
    reference = {"type": "uuid", "kind": "tc_mesh", "uuid": uuid, "name": "scene hint"}
    data = {
        "entities": [{
            "uuid": str(uuid4()),
            "name": "Model",
            "components": [
                {"type": "MeshComponent", "data": {"mesh": reference}},
                {"type": "MeshRenderer", "data": {}},
            ],
        }]
    }
    scene = TcScene.create("mesh authoring")
    try:
        scene.load_from_data(data)
        entity = scene.find_entity_by_name("Model")
        mesh = entity.get_component(MeshComponent).mesh
        renderer = entity.get_component(MeshRenderer)
        assert mesh.uuid == uuid
        assert not tc_mesh_is_loaded(mesh)
        components = scene.serialize()["entities"][0]["components"]
        assert next(c["data"]["mesh"] for c in components if c["type"] == "MeshComponent") == reference
        if consumer == "raycast":
            ray = Ray3(Vec3(0.25, 0.25, 1.0), Vec3.down())
            assert mesh.raycast(ray) is None
            assert not tc_mesh_is_loaded(mesh)

        path = tmp_path / "triangle.obj"
        plugin_manager.register_file(PreLoadResult(
            resource_type="mesh", path=str(path), content=None, uuid=uuid,
            spec_data={"uuid": uuid, "axis_x": "x", "axis_y": "y", "axis_z": "z"},
        ))
        asset = plugin_manager.get_mesh_asset_by_uuid(uuid)
        assert mesh.name == asset.name
        assert plugin_manager.get_mesh(asset.name).uuid == uuid
        assert plugin_manager.get_mesh_by_uuid(uuid).uuid == uuid
        assert plugin_manager.find_mesh_name(mesh) == asset.name
        assert plugin_manager.find_mesh_uuid(mesh) == uuid
        assert not asset.is_loaded
        assert not tc_mesh_is_loaded(mesh)

        path.write_text(TRIANGLE_OBJ, encoding="utf-8")
        with patch.object(asset, "prepare_geometry", wraps=asset.prepare_geometry) as load:
            if consumer == "raycast":
                assert mesh.raycast(ray) is not None
            elif consumer == "renderer":
                from termin.mesh import MeshLoadRequest, MeshLoadStatus

                # The phase query enqueues a cold mesh. Only the test joins.
                _ = renderer.phase_mask
                assert MeshLoadRequest(mesh, deferred=True).wait() == MeshLoadStatus.LOADED
                assert renderer.phase_mask & RENDER_PHASE_NORMAL
            else:
                assert mesh.vertices.shape == (3, 3)
            assert tc_mesh_is_loaded(mesh)
            assert mesh.vertex_count == 3
            assert mesh.triangle_count == 1
            assert renderer.phase_mask & RENDER_PHASE_NORMAL
            load.assert_called_once()
    finally:
        scene.destroy()


def test_mesh_asset_registered_after_geometry_retains_resident_payload(tmp_path, plugin_manager, triangle) -> None:
    uuid = str(uuid4())
    mesh = TcMesh.from_mesh3(triangle, "generator label", uuid)
    plugin_manager.register_file(PreLoadResult(
        resource_type="mesh", path=str(tmp_path / "triangle.obj"), content=None,
        uuid=uuid, spec_data={"uuid": uuid},
    ))
    asset = plugin_manager.get_mesh_asset_by_uuid(uuid)
    assert asset.is_loaded
    assert mesh.name == asset.name
    assert asset.mesh_data.uuid == uuid
    del mesh
    assert asset.mesh_data.triangle_count == 1
    assert plugin_manager.get_mesh(asset.name).uuid == uuid
    unrelated = TcMesh.from_mesh3(triangle, asset.name, str(uuid4()))
    assert plugin_manager.find_mesh_name(unrelated) is None


def test_catalog_balances_owners_when_mesh_uuid_is_reused(tmp_path: Path) -> None:
    from termin.mesh import tc_mesh_get_all_info

    key = str(uuid4())
    path = tmp_path / "Ship.obj"
    path.write_text(TRIANGLE_OBJ, encoding="utf-8")
    registration = PreLoadResult(
        resource_type="mesh", path=str(path), content=None, uuid=key, spec_data={"uuid": key}
    )

    def counts():
        gc.collect()
        return sorted(info["ref_count"] for info in tc_mesh_get_all_info() if info["uuid"] == key)

    manager = DefaultResourceManager()
    try:
        assert manager.register_file(registration)
        asset = manager.get_mesh_asset_by_uuid(key)
        assert counts() == [1]
        assert asset.ensure_loaded()
        external = TcMesh.from_uuid(key)
        retained = external.mesh
        assert counts() == [2]
        assert manager.unregister_file(registration)
        assert asset.cached_data is None
        assert counts() == [1]
        assert not TcMesh.from_uuid(key).is_valid
        assert manager.register_file(registration)
        replacement = manager.get_mesh_asset_by_uuid(key)
        assert counts() == [1, 1]
        assert manager.find_mesh_name(external) is None
        assert manager.find_mesh_name(replacement.cached_data) == replacement.name
        del external
        assert counts() == [1]
        assert retained.ref_count == 0 and retained.vertex_count == 3
    finally:
        manager.clear_runtime_state()
    assert counts() == []


def test_builtin_registry_generates_only_the_requested_mesh(monkeypatch, plugin_manager) -> None:
    from termin.default_assets.builtin_uuids import BUILTIN_UUIDS

    names = ("Cube", "Sphere", "Plane", "Cylinder")
    for name in names:
        monkeypatch.setitem(BUILTIN_UUIDS, name, str(uuid4()))
    assert plugin_manager.register_builtin_meshes() == list(names)
    assert plugin_manager.register_builtin_meshes() == []
    handles = {name: plugin_manager.get_mesh(name) for name in names}
    assert all(not tc_mesh_is_loaded(mesh) for mesh in handles.values())
    assert handles["Cube"].triangle_count == 12
    assert plugin_manager.get_mesh_by_uuid(BUILTIN_UUIDS["Cube"]).triangle_count == 12
    assert all(not tc_mesh_is_loaded(handles[name]) for name in names[1:])


@pytest.fixture
def watched_mesh(tmp_path, plugin_manager):
    path = tmp_path / "Ship.obj"
    path.write_text(TRIANGLE_OBJ, encoding="utf-8")
    notifications, events = [], []
    watcher = PluginPreLoader(create_import_plugin(), plugin_manager, lambda kind, name: notifications.append((kind, name)))
    subscription = plugin_manager.subscribe_asset_reloaded(events.append)
    try:
        assert watcher.on_file_added(str(path))
        notifications.clear()
        spec = read_spec_file(str(path))
        asset = plugin_manager.get_mesh_asset_by_uuid(spec["uuid"])
        yield path, watcher, asset, notifications, events
    finally:
        subscription.close()


def test_mesh_file_reload_reports_failure_and_recovers(watched_mesh, plugin_manager) -> None:
    path, watcher, asset, notifications, events = watched_mesh
    uuid = asset.uuid
    assert asset.ensure_loaded()
    mesh = asset.mesh_data
    vertices = mesh.vertices.copy()
    version = asset.version

    path.write_text("broken", encoding="utf-8")
    assert write_spec_file(str(path), {"uuid": uuid, "scale": 2.0})
    assert plugin_manager.reload_file(watcher.preload(str(path))) is False
    assert watcher.on_file_changed(str(path)) is False
    assert asset.is_loaded and asset.version == version
    assert asset._scale == 1.0
    np.testing.assert_array_equal(mesh.vertices, vertices)
    assert not notifications and not events

    path.write_text(TRIANGLE_OBJ.replace("v 1", "v 3"), encoding="utf-8")
    assert watcher.on_file_changed(str(path)) is True
    assert asset.version == version + 1
    assert np.abs(mesh.vertices).max() == pytest.approx(6)
    assert [(event.uuid, event.version) for event in events] == [(uuid, asset.version)]
    assert notifications == [("mesh", asset.name)]


def test_mesh_watcher_skips_lazy_load_own_save_and_unchanged_version(watched_mesh) -> None:
    path, watcher, asset, notifications, events = watched_mesh
    spec = read_spec_file(str(path))
    assert write_spec_file(str(path), {**spec, "scale": 2.0})
    assert watcher.on_file_changed(str(path)) is True
    assert not asset.is_loaded
    assert not notifications and not events
    assert asset.ensure_loaded()
    assert np.abs(asset.mesh_data.vertices).max() == pytest.approx(2)
    version = asset.version
    asset.mark_just_saved()
    with patch.object(asset, "reload", return_value=True) as reload_asset:
        assert watcher.on_file_changed(str(path)) is True
        reload_asset.assert_not_called()
        assert watcher.on_file_changed(str(path)) is True
        reload_asset.assert_called_once_with()
    assert asset.version == version
    assert not notifications and not events
