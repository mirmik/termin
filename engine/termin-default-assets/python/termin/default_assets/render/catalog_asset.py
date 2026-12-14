"""Shared access policy for render assets with a retained native declaration."""

from __future__ import annotations

from pathlib import Path
from typing import TypeVar

from termin_assets import DataAsset
from termin.default_assets.render import resource_loading

T = TypeVar("T")


class CatalogRenderAsset(DataAsset[T]):
    """Keep local imports synchronous and route catalog reads through their provider."""

    def __init__(
        self,
        data: T | None = None,
        name: str = "asset",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ):
        super().__init__(data=data, name=name, source_path=source_path, uuid=uuid)
        self._unpublished = False
        self._coordinated = False

    def _load(self) -> bool:
        if self._unpublished:
            return False
        if self._loaded:
            return True
        if not resource_loading.is_catalog_asset(self):
            return super()._load()
        return resource_loading.request(self).status == resource_loading.LoadStatus.LOADED

    def reload(self) -> bool:
        if self._unpublished or self._source_path is None:
            return False
        if not resource_loading.is_catalog_asset(self):
            return super().reload()
        return resource_loading.request(self, reload=True).status == resource_loading.LoadStatus.LOADED

    @DataAsset.data.getter
    def data(self) -> T | None:
        """Only expose loaded data. A pending request still owns an empty declaration."""
        return self._data if self.ensure_loaded() else None
