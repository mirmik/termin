from __future__ import annotations

from uuid import uuid4

from termin_assets import AssetCatalog, AssetContext, PreLoadResult
from termin.foliage import FoliageDataImportPlugin, FoliageInstance, TcFoliageData
from termin.foliage.asset_plugin import FoliageDataRuntimePlugin


class _ResourceManager:
    def __init__(self) -> None:
        self.external_assets = AssetCatalog()


def test_runtime_plugin_declares_native_foliage_data() -> None:
    TcFoliageData.clear_registry_for_tests()
    uuid = "00000000-0005-0000-0003-000000000001"
    path = "/tmp/foliage_data.tfoliage"
    rm = _ResourceManager()
    context = AssetContext(resource_manager=rm, name="foliage_data", uuid=uuid)
    result = PreLoadResult(
        resource_type="foliage_data",
        path=path,
        content=None,
        uuid=uuid,
        spec_data={"uuid": uuid},
    )

    FoliageDataRuntimePlugin().register(context, result)

    record = rm.external_assets.get_by_uuid("foliage_data", uuid)
    assert record is not None
    assert record.path == path

    handle = TcFoliageData.from_uuid(uuid)
    assert handle.is_valid
    assert handle.name == "foliage_data"
    assert handle.source_path == path
    TcFoliageData.clear_registry_for_tests()


def test_save_before_load_cannot_replace_existing_placements_with_empty_file(tmp_path):
    path = tmp_path / "orchard.tfoliage"
    writer = TcFoliageData.declare(str(uuid4()), "orchard", str(path))
    assert writer.set_instances([FoliageInstance()])
    assert writer.save()
    original = path.read_bytes()

    unopened = TcFoliageData.declare(str(uuid4()), "orchard copy", str(path))
    assert not unopened.is_loaded
    assert not unopened.save()
    assert path.read_bytes() == original
    assert unopened.ensure_loaded()
    assert unopened.instance_count == 1
    assert unopened.set_instances([])
    assert unopened.save()
    assert writer.reload()
    assert writer.instance_count == 0


def test_runtime_reload_rereads_loaded_placements_and_preserves_lazy_ones(tmp_path):
    result = FoliageDataImportPlugin().create_asset(str(tmp_path), "Trees")
    context = AssetContext(resource_manager=_ResourceManager(), name="Trees", uuid=result.uuid)
    plugin = FoliageDataRuntimePlugin()
    plugin.register(context, result)
    handle = TcFoliageData.from_uuid(context.uuid)
    assert handle.is_valid and not handle.is_loaded
    plugin.reload(context, result)
    assert not handle.is_loaded
    assert handle.ensure_loaded()
    assert handle.instance_count == 0

    writer = TcFoliageData.declare(str(uuid4()), "external edit", result.path)
    assert writer.set_instances([FoliageInstance(), FoliageInstance()])
    assert writer.save()
    version = handle.version
    plugin.reload(context, result)
    assert handle.instance_count == 2
    assert handle.version == version + 1

    version = handle.version
    (tmp_path / "Assets" / "Foliage" / "Trees.tfoliage").write_bytes(b"incomplete")
    assert plugin.reload(context, result) is False
    assert handle.instance_count == 2
    assert handle.version == version
