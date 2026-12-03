"""Source assets for TileMapRenderer2D and the tile painting tools."""

from __future__ import annotations

from hashlib import sha256
from pathlib import Path
from tempfile import NamedTemporaryFile
from typing import TYPE_CHECKING

from termin.base import log
from termin.default_assets.render.sprite_plugin import SpriteDescriptorImportPlugin

if TYPE_CHECKING:
    from termin_assets import AssetContext, PreLoadResult


# A delayed watcher event from our own save must not undo newer in-memory edits.
_authored_revisions: dict[tuple[Path, str], bytes] = {}


def _revision_digest(text: str) -> bytes:
    return sha256(text.rstrip().encode("utf-8")).digest()


class TileSetImportPlugin(SpriteDescriptorImportPlugin):
    type_id = "tile_set_asset"
    extensions = {".tileset"}


class TileMapImportPlugin(SpriteDescriptorImportPlugin):
    type_id = "tile_map_asset"
    extensions = {".tilemap"}


class TileDescriptorRuntimePlugin:
    type_id: str

    def register(self, context: AssetContext, result: PreLoadResult) -> None:
        from termin_assets import AssetRecord

        try:
            path = Path(result.path).resolve()
            text = path.read_text(encoding="utf-8")
            asset = self.asset_type().declare(context.uuid, context.name, result.path)
            revision_key = (path, context.uuid)
            authored_revision = _authored_revisions.get(revision_key)
            authored = authored_revision is not None and authored_revision == _revision_digest(text)
            if not (asset.is_loaded and authored):
                if not asset.load_json(text):
                    raise ValueError(f"{self.type_id} descriptor rejected: {result.path}")
                _authored_revisions.pop(revision_key, None)
        except (OSError, ValueError, RuntimeError):
            log.error(f"Failed to load {self.type_id} '{context.uuid}' from {result.path}", exc_info=True)
            raise

        context.resource_manager.external_assets.upsert(
            AssetRecord(
                type_id=self.type_id,
                uuid=context.uuid,
                name=context.name,
                path=result.path,
                spec_data=result.spec_data,
            )
        )

    def reload(self, context: AssetContext, result: PreLoadResult) -> bool:
        self.register(context, result)
        return True

    def unregister(self, context: AssetContext, result: PreLoadResult) -> None:
        asset = self.asset_type().from_uuid(context.uuid)
        if asset.is_loaded:
            asset.unload()
        _authored_revisions.pop((Path(result.path).resolve(), context.uuid), None)
        context.resource_manager.external_assets.remove(self.type_id, context.uuid)


class TileSetRuntimePlugin(TileDescriptorRuntimePlugin):
    type_id = "tile_set_asset"

    @staticmethod
    def asset_type():
        from termin.render_components import TcTileSetAsset

        return TcTileSetAsset


class TileMapRuntimePlugin(TileDescriptorRuntimePlugin):
    type_id = "tile_map_asset"

    @staticmethod
    def asset_type():
        from termin.render_components import TcTileMapAsset

        return TcTileMapAsset


def persist_tile_descriptor(path: str | Path, text: str, *, authored_uuid: str | None = None) -> None:
    """Write a descriptor atomically. Pass its UUID when saving an edited native asset."""
    path = Path(path)
    temporary_path = None
    try:
        with NamedTemporaryFile(
            mode="w", encoding="utf-8", dir=path.parent, prefix=f".{path.name}.", suffix=".tmp", delete=False
        ) as stream:
            temporary_path = Path(stream.name)
            stream.write(text)
            if not text.endswith("\n"):
                stream.write("\n")
        temporary_path.replace(path)
        if authored_uuid is not None:
            _authored_revisions[path.resolve(), authored_uuid] = _revision_digest(text)
    except OSError:
        log.error(f"Failed to write tile descriptor {path}", exc_info=True)
        raise
    finally:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)
