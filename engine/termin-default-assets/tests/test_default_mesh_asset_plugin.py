import gc
from pathlib import Path
from unittest.mock import patch
from uuid import uuid4

import numpy as np
import pytest

from termin_assets import (
    AssetContext,
    AssetTypeRegistry,
    PluginPreLoader,
    PreLoadResult,
    read_spec_file,
    set_resource_manager_factory,
    write_spec_file,
)
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.default_assets.mesh.asset import MeshAsset
from termin.default_assets.mesh.asset_plugin import (
    create_import_plugin,
    create_runtime_plugin,
    register_mesh_import_plugin,
    register_mesh_runtime_plugin,
)
from termin.default_assets.mesh.mesh_spec import DEFAULT_AXIS_X, DEFAULT_AXIS_Y, DEFAULT_AXIS_Z, MeshSpec
from termin.mesh import Mesh3, TcMesh, tc_mesh_ensure_loaded, tc_mesh_is_loaded


class FakeResourceManager:
    def __init__(self) -> None:
        self.by_name = {}
        self.by_uuid = {}

    def get_runtime_asset(self, type_id: str, name: str):
        return self.by_name.get((type_id, name))

    def get_runtime_asset_by_uuid(self, type_id: str, uuid: str):
        return self.by_uuid.get((type_id, uuid))

    def register_runtime_asset(self, type_id: str, name: str, asset, *, source_path=None, uuid=None) -> None:
        self.by_name[(type_id, name)] = asset
        if uuid is not None:
            self.by_uuid[(type_id, uuid)] = asset


class FakeLoadedMeshAsset:
    is_loaded = True

    def __init__(self) -> None:
        self.parsed_spec = None
        self.reload_count = 0

    def should_reload_from_file(self) -> bool:
        return True

    def reload_with_spec(self, spec_data) -> bool:
        self.parsed_spec = spec_data
        self.reload_count += 1
        return True


def test_mesh_asset_wraps_mesh3() -> None:
    mesh3 = Mesh3(
        vertices=np.array(
            [
                [0.0, 0.0, 0.0],
                [1.0, 0.0, 0.0],
                [0.0, 1.0, 0.0],
            ],
            dtype=np.float32,
        ),
        triangles=np.array([[0, 1, 2]], dtype=np.uint32),
        name="triangle",
    )

    asset = MeshAsset.from_mesh3(mesh3, name="triangle", source_path="/tmp/triangle.obj")

    assert asset.name == "triangle"
    assert asset.mesh_data is not None
    assert asset.mesh_data.is_valid
    assert asset.get_vertex_count() == 3
    assert asset.get_triangle_count() == 1
    assert asset.source_path == Path("/tmp/triangle.obj")
def test_mesh_spec_defaults_live_in_default_assets() -> None:
    spec = MeshSpec()

    assert spec.axis_x == DEFAULT_AXIS_X
    assert spec.axis_y == DEFAULT_AXIS_Y
    assert spec.axis_z == DEFAULT_AXIS_Z


def test_mesh_plugins_register_with_asset_registry() -> None:
    registry = AssetTypeRegistry()

    register_mesh_import_plugin(registry)
    register_mesh_runtime_plugin(registry)

    assert registry.get_import("mesh") is not None
    assert registry.get_runtime("mesh") is not None
    assert registry.get_for_extension(".OBJ")[0].type_id == "mesh"


def test_mesh_runtime_plugin_registers_lazy_asset() -> None:
    resource_manager = FakeResourceManager()
    result = PreLoadResult(
        resource_type="mesh",
        path="/tmp/triangle.obj",
        uuid="mesh-uuid",
        spec_data={"scale": 2.0},
    )

    create_runtime_plugin().register(
        AssetContext(resource_manager=resource_manager, name="triangle", uuid="mesh-uuid"),
        result,
    )

    asset = resource_manager.get_runtime_asset("mesh", "triangle")
    assert isinstance(asset, MeshAsset)
    assert asset.uuid == "mesh-uuid"
    assert asset.source_path == Path("/tmp/triangle.obj")
    assert asset._scale == 2.0


def test_mesh_native_resource_lazy_loads_by_canonical_uuid(tmp_path: Path) -> None:
    mesh_path = tmp_path / "triangle.obj"
    mesh_path.write_text(
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n",
        encoding="utf-8",
    )
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    try:
        manager.register_file(
            PreLoadResult(
                resource_type="mesh",
                path=str(mesh_path),
                content=None,
                uuid="lazy-mesh-uuid",
                spec_data={"uuid": "lazy-mesh-uuid"},
            )
        )

        asset = manager.get_mesh_asset_by_uuid("lazy-mesh-uuid")
        resource = TcMesh.from_uuid("lazy-mesh-uuid")
        assert asset is not None
        assert resource.is_valid
        assert not tc_mesh_is_loaded(resource)

        assert tc_mesh_ensure_loaded(resource)
        assert tc_mesh_is_loaded(resource)
        assert asset.is_loaded
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


@pytest.mark.parametrize("consumer", ["raycast", "renderer", "vertices"])
def test_scene_mesh_reference_stays_lazy_until_geometry_is_used(tmp_path: Path, consumer: str) -> None:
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
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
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
        manager.register_file(PreLoadResult(
            resource_type="mesh", path=str(path), content=None, uuid=uuid,
            spec_data={"uuid": uuid, "axis_x": "x", "axis_y": "y", "axis_z": "z"},
        ))
        asset = manager.get_mesh_asset_by_uuid(uuid)
        assert mesh.name == asset.name
        assert manager.get_mesh(asset.name).uuid == uuid
        assert manager.get_mesh_by_uuid(uuid).uuid == uuid
        assert manager.find_mesh_name(mesh) == asset.name
        assert manager.find_mesh_uuid(mesh) == uuid
        assert not asset.is_loaded
        assert not tc_mesh_is_loaded(mesh)

        path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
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
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def test_mesh_asset_registered_after_geometry_retains_resident_payload(tmp_path: Path) -> None:
    uuid = str(uuid4())
    mesh3 = Mesh3(
        vertices=np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], dtype=np.float32),
        triangles=np.array([[0, 1, 2]], dtype=np.uint32),
    )
    mesh = TcMesh.from_mesh3(mesh3, "generator label", uuid)
    manager = DefaultResourceManager()
    try:
        manager.register_file(PreLoadResult(
            resource_type="mesh", path=str(tmp_path / "triangle.obj"), content=None,
            uuid=uuid, spec_data={"uuid": uuid},
        ))
        asset = manager.get_mesh_asset_by_uuid(uuid)
        assert asset.is_loaded
        assert mesh.name == asset.name
        assert asset.mesh_data.uuid == uuid
        del mesh
        assert asset.mesh_data.triangle_count == 1
        assert manager.get_mesh(asset.name).uuid == uuid
        unrelated = TcMesh.from_mesh3(mesh3, asset.name, str(uuid4()))
        assert manager.find_mesh_name(unrelated) is None
    finally:
        manager.clear_runtime_state()


def test_catalog_balances_owners_when_mesh_uuid_is_reused(tmp_path: Path) -> None:
    from termin.mesh import tc_mesh_get_all_info

    key = str(uuid4())
    path = tmp_path / "Ship.obj"
    path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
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


def test_builtin_registry_generates_only_the_requested_mesh(monkeypatch) -> None:
    from termin.default_assets.builtin_uuids import BUILTIN_UUIDS

    names = ("Cube", "Sphere", "Plane", "Cylinder")
    for name in names:
        monkeypatch.setitem(BUILTIN_UUIDS, name, str(uuid4()))
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    try:
        assert manager.register_builtin_meshes() == list(names)
        assert manager.register_builtin_meshes() == []
        handles = {name: manager.get_mesh(name) for name in names}
        assert all(not tc_mesh_is_loaded(mesh) for mesh in handles.values())
        assert handles["Cube"].triangle_count == 12
        assert manager.get_mesh_by_uuid(BUILTIN_UUIDS["Cube"]).triangle_count == 12
        assert all(not tc_mesh_is_loaded(handles[name]) for name in names[1:])
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def test_mesh_runtime_reload_stays_in_asset_layer() -> None:
    resource_manager = FakeResourceManager()
    asset = FakeLoadedMeshAsset()
    same_name_asset = FakeLoadedMeshAsset()
    resource_manager.by_name[("mesh", "triangle")] = same_name_asset
    resource_manager.by_uuid[("mesh", "mesh-uuid")] = asset
    result = PreLoadResult(
        resource_type="mesh",
        path="/tmp/triangle.obj",
        uuid="mesh-uuid",
        spec_data={"scale": 2.0},
    )

    assert create_runtime_plugin().reload(
        AssetContext(resource_manager=resource_manager, name="triangle", uuid="mesh-uuid"),
        result,
    )

    assert asset.parsed_spec == {"scale": 2.0}
    assert asset.reload_count == 1
    assert same_name_asset.reload_count == 0


def test_mesh_file_reload_reports_failure_and_recovers(tmp_path: Path) -> None:
    path = tmp_path / "Ship.obj"
    triangle = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"
    path.write_text(triangle, encoding="utf-8")
    manager = DefaultResourceManager()
    events = []
    notifications = []
    subscription = manager.subscribe_asset_reloaded(events.append)
    watcher = PluginPreLoader(create_import_plugin(), manager, lambda kind, name: notifications.append((kind, name)))
    try:
        assert watcher.on_file_added(str(path))
        notifications.clear()
        uuid = read_spec_file(str(path))["uuid"]
        asset = manager.get_mesh_asset_by_uuid(uuid)
        assert asset.ensure_loaded()
        mesh = asset.mesh_data
        vertices = mesh.vertices.copy()
        version = asset.version

        path.write_text("broken", encoding="utf-8")
        assert write_spec_file(str(path), {"uuid": uuid, "scale": 2.0})
        assert manager.reload_file(watcher.preload(str(path))) is False
        assert watcher.on_file_changed(str(path)) is False
        assert asset.is_loaded and asset.version == version
        assert asset._scale == 1.0
        np.testing.assert_array_equal(mesh.vertices, vertices)
        assert not notifications and not events

        path.write_text(triangle.replace("v 1", "v 3"), encoding="utf-8")
        assert watcher.on_file_changed(str(path)) is True
        assert asset.version == version + 1
        assert np.abs(mesh.vertices).max() == pytest.approx(6)
        assert [(event.uuid, event.version) for event in events] == [(uuid, asset.version)]
        assert notifications == [("mesh", asset.name)]
    finally:
        subscription.close()
        manager.clear_runtime_state()


def test_mesh_watcher_skips_lazy_load_own_save_and_unchanged_version(tmp_path: Path) -> None:
    path = tmp_path / "Ship.obj"
    path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    manager = DefaultResourceManager()
    events = []
    notifications = []
    subscription = manager.subscribe_asset_reloaded(events.append)
    watcher = PluginPreLoader(create_import_plugin(), manager, lambda kind, name: notifications.append((kind, name)))
    try:
        assert watcher.on_file_added(str(path))
        notifications.clear()
        spec = read_spec_file(str(path))
        asset = manager.get_mesh_asset_by_uuid(spec["uuid"])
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
    finally:
        subscription.close()
        manager.clear_runtime_state()


def test_mesh_entry_point_factories() -> None:
    assert create_import_plugin().type_id == "mesh"
    assert create_runtime_plugin().type_id == "mesh"
