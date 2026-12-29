from pathlib import Path

from termin_assets import PreLoadResult
from termin.default_assets.navmesh.asset import NavMeshAsset
from termin.default_assets.navmesh.handle import NavMeshHandle
from termin.navmesh._navmesh_native import TcNavMesh
from termin.navmesh.persistence import NavMeshPersistence
from termin.navmesh.types import NavMesh


def test_navmesh_asset_wraps_navmesh() -> None:
    navmesh = NavMesh(name="source_navmesh")

    asset = NavMeshAsset.from_navmesh(navmesh, source_path="/tmp/source.navmesh")

    assert asset.name == "source_navmesh"
    assert asset.navmesh is navmesh
    assert asset.source_path == Path("/tmp/source.navmesh")
    assert NavMeshHandle is TcNavMesh
    by_name = NavMeshHandle.from_name(asset.name)
    by_uuid = NavMeshHandle.from_uuid(asset.uuid)
    assert by_name.is_valid and by_uuid.is_valid
    assert by_name.uuid == by_uuid.uuid == asset.uuid


def test_navmesh_native_resource_lazy_loads_by_canonical_uuid(tmp_path: Path, plugin_manager) -> None:
    path = tmp_path / "lazy.navmesh"
    NavMeshPersistence.save(NavMesh(name="lazy"), path)
    uuid = "lazy-navmesh-uuid"
    plugin_manager.register_file(PreLoadResult("navmesh", str(path), uuid=uuid, spec_data={"uuid": uuid}))

    asset = plugin_manager.get_navmesh_asset_by_uuid(uuid)
    resource = TcNavMesh.from_uuid(uuid)
    assert resource.is_valid
    assert not asset.is_loaded
    assert resource.ensure_loaded()
    assert asset.is_loaded
