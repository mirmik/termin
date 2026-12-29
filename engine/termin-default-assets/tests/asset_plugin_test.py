from pathlib import Path
from unittest.mock import Mock

import numpy as np
import pytest

from termin.default_assets.resource_manager import DefaultResourceManager
from termin.default_assets.audio.asset import AudioClipAsset
from termin.default_assets.mesh.asset import MeshAsset
from termin_assets import AssetContext, PreLoadResult, get_resource_manager, set_resource_manager_factory


def test_resource_manager_reset_restores_process_factory() -> None:
    set_resource_manager_factory(None)

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()

    try:
        assert get_resource_manager() is rm
    finally:
        DefaultResourceManager.shutdown_instance()


def test_packaged_resource_manager_is_shared_without_claiming_native_loaders() -> None:
    from termin.base import clear_resource_loader, request_resource_load, set_resource_loader

    DefaultResourceManager.shutdown_instance()
    set_resource_manager_factory(None)
    set_resource_loader(lambda uuid: uuid == "packaged")
    try:
        manager = DefaultResourceManager.initialize_for_package()
        assert DefaultResourceManager.instance() is manager
        assert get_resource_manager() is manager
        with pytest.raises(RuntimeError, match="unclaimed resource catalog"):
            DefaultResourceManager.initialize_for_package()
        assert request_resource_load("packaged")
        DefaultResourceManager.shutdown_instance()
        assert get_resource_manager() is None
        assert request_resource_load("packaged")
    finally:
        DefaultResourceManager.shutdown_instance()
        clear_resource_loader()


@pytest.mark.parametrize(("type_id", "filename", "asset_type"), [
    ("mesh", "triangle.obj", MeshAsset),
    ("audio_clip", "impact.wav", AudioClipAsset),
])
def test_register_file_declares_lazy_asset_by_name_and_uuid(plugin_manager, tmp_path, type_id, filename, asset_type):
    path = tmp_path / filename
    uuid = f"plugin-{type_id}-uuid"
    result = PreLoadResult(type_id, str(path), uuid=uuid, spec_data={"uuid": uuid})
    plugin_manager.register_file(result)

    asset = plugin_manager.get_runtime_asset(type_id, path.stem)
    assert isinstance(asset, asset_type)
    assert plugin_manager.get_asset_by_uuid(uuid) is asset
    assert asset.uuid == uuid
    assert asset.source_path == path
    assert not asset.is_loaded


@pytest.mark.parametrize(("type_id", "spec"), [("mesh", {"scale": 2.0}), ("texture", {"flip_y": False})])
def test_reload_passes_spec_to_the_asset_with_matching_uuid(plugin_manager, type_id, spec):
    plugin = plugin_manager.asset_type_plugins.get_runtime(type_id)
    manager = Mock()
    asset = manager.get_runtime_asset_by_uuid.return_value
    same_name_asset = manager.get_runtime_asset.return_value
    asset.is_loaded = True
    asset.should_reload_from_file.return_value = True
    asset.reload_with_spec.return_value = True
    context = AssetContext(resource_manager=manager, name="shared", uuid="target-uuid")
    result = PreLoadResult(type_id, "shared", uuid=context.uuid, spec_data=spec)

    assert plugin.reload(context, result)
    manager.get_runtime_asset_by_uuid.assert_called_once_with(type_id, context.uuid)
    same_name_asset.reload_with_spec.assert_not_called()
    asset.reload_with_spec.assert_called_once_with(spec)


def test_mesh_reload_updates_existing_tc_mesh_data(plugin_manager, tmp_path):
    path = tmp_path / "scaled.obj"
    path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    uuid = "mesh-reload-existing-tc-mesh"

    def scaled_mesh(scale):
        return PreLoadResult("mesh", str(path), uuid=uuid, spec_data={"uuid": uuid, "scale": scale})

    plugin_manager.register_file(scaled_mesh(2.0))
    asset = plugin_manager.get_mesh_asset("scaled")
    mesh = asset.data
    assert mesh.is_valid
    version = mesh.version
    vertices = np.array([[0, 0, 0], [1, 0, 0], [0, 0, 1]], dtype=np.float32)
    np.testing.assert_allclose(mesh.vertices, vertices * 2)

    plugin_manager.reload_file(scaled_mesh(3.0))
    assert asset.data.uuid == mesh.uuid == uuid
    assert mesh.version > version
    np.testing.assert_allclose(mesh.vertices, vertices * 3)


def test_resource_manager_runtime_asset_api_registers_mesh(tmp_path) -> None:
    mesh_path = tmp_path / "runtime_api_probe.obj"
    mesh_path.write_text("", encoding="utf-8")
    rm = DefaultResourceManager()
    asset = MeshAsset(
        mesh_data=None,
        name="runtime_api_probe",
        source_path=mesh_path,
        uuid="runtime-api-mesh-uuid",
    )

    rm.register_runtime_asset("mesh", "runtime_api_probe", asset, source_path=str(mesh_path), uuid=asset.uuid)

    assert rm.get_runtime_asset("mesh", "runtime_api_probe") is asset
    assert rm.get_runtime_asset_by_uuid("mesh", "runtime-api-mesh-uuid") is asset
    assert rm.get_mesh_asset("runtime_api_probe") is asset


def _register_glb(manager, name, resources):
    uuid = f"glb-{name}-uuid"
    path = Path(f"/tmp/{name}.glb")
    manager.register_file(PreLoadResult(
        "glb", str(path), uuid=uuid, spec_data={"uuid": uuid, "resources": resources},
    ))
    asset = manager.get_runtime_asset("glb", name)
    assert asset is manager.get_runtime_asset_by_uuid("glb", uuid)
    assert asset is manager.get_asset_by_uuid(uuid)
    assert asset.source_path == path
    assert asset.uuid == uuid
    return asset


def test_glb_child_resources_lazy_load_through_canonical_uuid_bridge(plugin_manager) -> None:
    from termin.animation._animation_native import (
        tc_animation_ensure_loaded,
        tc_animation_is_loaded,
    )
    from termin.skeleton._skeleton_native import tc_skeleton_is_loaded
    from termin.mesh import Mesh3, tc_mesh_ensure_loaded, tc_mesh_is_loaded

    glb_asset = _register_glb(plugin_manager, "robot", {
        "meshes": {"Body": "glb-mesh-child-uuid"},
        "skeletons": {"skeleton": "glb-skeleton-child-uuid"},
        "animations": {"Walk": "glb-animation-child-uuid"},
    })
    mesh_asset = plugin_manager.get_mesh_asset_by_uuid("glb-mesh-child-uuid")
    skeleton_asset = plugin_manager.get_skeleton_asset_by_uuid("glb-skeleton-child-uuid")
    animation_asset = plugin_manager.get_animation_clip_asset_by_uuid("glb-animation-child-uuid")
    for key, child in (("Body", mesh_asset), ("skeleton", skeleton_asset), ("Walk", animation_asset)):
        assert child is not None, key
        assert child.name == f"robot_{key}"
        assert child.embedded_parent is glb_asset
        assert child.embedded_parent_key == key

    mesh = mesh_asset.cached_data
    skeleton = skeleton_asset.cached_data
    animation = animation_asset.cached_data
    assert mesh is not None
    assert skeleton is not None
    assert animation is not None

    def prepare_child(key, child, context):
        assert key == "Body" and child is mesh_asset
        assert context.matches(mesh)
        return Mesh3(
            vertices=np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], dtype=np.float32),
            triangles=np.array([[0, 1, 2]], dtype=np.uint32),
        )

    def load_parent() -> bool:
        glb_asset._loaded = True
        skeleton_asset.set_runtime_data(skeleton, loaded=True)
        animation_asset.set_runtime_data(animation, loaded=True)
        return True

    glb_asset.prepare_child_mesh = prepare_child
    glb_asset._load = load_parent

    assert not tc_mesh_is_loaded(mesh)
    assert tc_mesh_ensure_loaded(mesh)
    assert mesh.version == 1
    assert mesh.triangle_count == 1
    assert not glb_asset.is_loaded
    assert skeleton.ensure_loaded()
    assert tc_animation_ensure_loaded(animation)
    assert tc_mesh_is_loaded(mesh)
    assert tc_skeleton_is_loaded(skeleton)
    assert tc_animation_is_loaded(animation)


def test_glb_animation_child_asset_names_are_scoped_by_parent_glb(plugin_manager):
    parents = {
        name: _register_glb(plugin_manager, name, {"animations": {"Walk": f"{name}-walk-uuid"}})
        for name in ("robot", "guard")
    }
    for name, parent in parents.items():
        walk = plugin_manager.get_animation_clip_asset_by_uuid(f"{name}-walk-uuid")
        assert walk is not None
        assert walk.name == f"{name}_Walk"
        assert walk.embedded_parent is parent
        assert walk.embedded_parent_key == "Walk"
        assert plugin_manager.get_animation_clip_asset(walk.name) is walk
