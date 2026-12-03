import json
from pathlib import Path
from types import SimpleNamespace

import pytest

from termin.default_assets.render.tile_map_plugin import (
    TileMapImportPlugin,
    TileMapRuntimePlugin,
    TileSetImportPlugin,
    TileSetRuntimePlugin,
    persist_tile_descriptor,
)
from termin.render_components import TcTileMapAsset, TcTileSetAsset
from termin_assets import AssetCatalog, AssetContext, AssetIdentityPolicy, write_spec_file


@pytest.mark.parametrize(
    "filename,import_plugin,runtime_plugin,asset_type,data",
    [
        (
            "palette.tileset", TileSetImportPlugin, TileSetRuntimePlugin, TcTileSetAsset,
            {
                "format": "termin.tileset", "version": 1,
                "tiles": [{
                    "id": "terrain",
                    "sprite": {"type": "uuid", "kind": "sprite_asset", "uuid": "sprite-a"},
                    "collision": {"points": [[0, 0], [1, 0], [1, 1]]},
                    "metadata": {"terrain": "stone"},
                }],
            },
        ),
        (
            "level.tilemap", TileMapImportPlugin, TileMapRuntimePlugin, TcTileMapAsset,
            {
                "format": "termin.tilemap", "version": 1,
                "tileset": {"type": "uuid", "kind": "tile_set_asset", "uuid": "palette"},
                "cell_size": [1.5, 2],
                "layers": [
                    {"name": "Ground", "sorting_layer": 0, "order_in_layer": 0, "visible": True, "chunks": [{
                        "x": -1, "y": 2, "cells": [{
                            "x": 15, "y": 0, "tile": "terrain", "flip_x": True, "flip_y": False, "rotation": 1,
                        }],
                    }]},
                    {"name": "Objects", "sorting_layer": 4, "order_in_layer": 2, "visible": False, "chunks": []},
                ],
            },
        ),
    ],
)
def test_tile_descriptor_roundtrips_with_persistent_uuid(
    tmp_path: Path, filename, import_plugin, runtime_plugin, asset_type, data,
) -> None:
    path = tmp_path / filename
    uuid = f"plugin-{filename}"
    persist_tile_descriptor(path, json.dumps(data))
    assert write_spec_file(str(path), {"uuid": uuid})
    result = import_plugin().preload(str(path))
    assert result.identity_policy is AssetIdentityPolicy.GENERATE_SIDECAR
    assert result.uuid == uuid

    catalog = AssetCatalog()
    context = AssetContext(resource_manager=SimpleNamespace(external_assets=catalog), name=path.stem, uuid=uuid)
    plugin = runtime_plugin()
    plugin.register(context, result)
    asset = asset_type.from_uuid(uuid)
    assert asset.is_loaded and asset.uuid == uuid
    assert catalog.get_by_uuid(result.resource_type, uuid).path == str(path)
    saved = json.loads(asset.to_json())
    assert saved["format"] == data["format"]
    if "tiles" in data:
        assert saved["tiles"][0]["id"] == "terrain"
        assert saved["tiles"][0]["sprite"]["uuid"] == "sprite-a"
        assert saved["tiles"][0]["collision"] == data["tiles"][0]["collision"]
        assert saved["tiles"][0]["metadata"] == data["tiles"][0]["metadata"]
    else:
        assert saved["tileset"]["uuid"] == "palette"
        assert saved["cell_size"] == data["cell_size"]
        assert saved["layers"] == data["layers"]

    persist_tile_descriptor(path, asset.to_json(), authored_uuid=uuid)
    edited = json.loads(asset.to_json())
    if "tiles" in edited:
        edited["tiles"][0]["metadata"]["terrain"] = "mud"
    else:
        edited["layers"][0]["order_in_layer"] = 8
    assert asset.load_json(json.dumps(edited))
    assert plugin.reload(context, result)
    assert json.loads(asset.to_json()) == edited

    persist_tile_descriptor(path, "{}")
    with pytest.raises(ValueError):
        plugin.reload(context, result)
    assert asset.is_loaded
    assert json.loads(asset.to_json()) == edited

    # A third-party file change with new content replaces the in-memory data.
    external = json.loads(json.dumps(saved))
    if "tiles" in external:
        external["tiles"][0]["metadata"]["terrain"] = "grass"
    else:
        external["layers"][0]["order_in_layer"] = 12
    persist_tile_descriptor(path, json.dumps(external))
    assert plugin.reload(context, result)
    assert json.loads(asset.to_json()) == external

    plugin.unregister(context, result)
    assert not asset.is_loaded
    assert catalog.get_by_uuid(result.resource_type, uuid) is None
