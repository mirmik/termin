"""Base smart reference for assets and direct resources."""

from __future__ import annotations

import atexit
from concurrent.futures import ThreadPoolExecutor
from typing import Callable, Generic, TypeVar

from termin.base import clear_resource_loader, log, set_resource_loader
from termin_assets.asset import Asset

T = TypeVar("T")
AssetT = TypeVar("AssetT", bound=Asset)

_resource_manager_factory: Callable[[], object] | None = None
_source_loaders_enabled = False
_providers: list[Callable] = []
_detach: list[Callable[[], None]] = []
_executor: ThreadPoolExecutor | None = None


def register_resource_provider(install: Callable) -> None:
    """Bind a typed adapter to the current and future catalog lifetimes.

    Installation and factory replacement are serialized bootstrap operations.
    The adapter captures the supplied factory, never the next global factory.
    """
    _providers.append(install)
    if _source_loaders_enabled:
        _detach.append(install(_resource_manager_factory, _executor.submit))


def shutdown_resource_providers() -> None:
    """Detach first, then drain frame submissions before native teardown."""
    global _executor
    set_resource_manager_factory(None)
    if _executor is not None:
        _executor.shutdown(wait=True, cancel_futures=True)
        _executor = None


atexit.register(shutdown_resource_providers)


def _load_resource_by_uuid(uuid: str) -> bool:
    resource_manager = get_resource_manager()
    if resource_manager is None:
        log.error(f"[ResourceLoader] No canonical ResourceManager for UUID '{uuid}'")
        return False

    try:
        asset = resource_manager.get_asset_by_uuid(uuid)
    except Exception:
        log.error(
            f"[ResourceLoader] ResourceManager lookup failed for UUID '{uuid}'",
            exc_info=True,
        )
        return False

    if asset is None:
        log.error(f"[ResourceLoader] No canonical Asset for UUID '{uuid}'")
        return False

    try:
        if asset.ensure_loaded():
            return True
    except Exception:
        log.error(
            f"[ResourceLoader] Asset.ensure_loaded() raised for UUID '{uuid}'",
            exc_info=True,
        )
        return False

    log.error(f"[ResourceLoader] Asset.ensure_loaded() failed for UUID '{uuid}'")
    return False


def set_resource_manager_factory(
    factory: Callable[[], object] | None, *, install_source_loaders: bool = True,
) -> None:
    """Publish a catalog. A packaged host owns the native loaders independently."""
    global _resource_manager_factory, _source_loaders_enabled, _executor
    while _detach:
        _detach.pop()()
    if _source_loaders_enabled:
        clear_resource_loader()
    _resource_manager_factory = factory
    _source_loaders_enabled = factory is not None and install_source_loaders
    if _source_loaders_enabled:
        if _executor is None:
            _executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="resource-load")
        for install in _providers:
            _detach.append(install(factory, _executor.submit))
        set_resource_loader(_load_resource_by_uuid)


def get_resource_manager() -> object | None:
    """Return the configured process resource manager, if one is registered."""
    factory = _resource_manager_factory
    return factory() if factory is not None else None


def _resource_manager_getter(resource_manager: object, getter_name: str) -> Callable:
    try:
        getter = getattr(resource_manager, getter_name)
    except AttributeError:
        log.error(
            f"Resource manager {type(resource_manager).__name__} does not expose {getter_name}()",
            exc_info=True,
        )
        raise
    if not callable(getter):
        log.error(
            f"Resource manager {type(resource_manager).__name__}.{getter_name} is not callable"
        )
        raise TypeError(
            f"Resource manager {type(resource_manager).__name__}.{getter_name} is not callable"
        )
    return getter


class ResourceHandle(Generic[T, AssetT]):
    """
    Base smart reference to a resource.

    Handles can store either a direct raw resource or an Asset wrapper.
    """

    _asset_getter: str = ""
    _asset_by_uuid_getter: str = ""

    def __init__(self):
        self._direct: T | None = None
        self._asset: AssetT | None = None

    @classmethod
    def from_name(cls, name: str) -> "ResourceHandle[T, AssetT]":
        """Create handle by name using the configured resource manager factory."""
        if not cls._asset_getter:
            return cls()
        resource_manager = get_resource_manager()
        if resource_manager is None:
            return cls()
        getter = _resource_manager_getter(resource_manager, cls._asset_getter)

        asset = getter(name)
        if asset is not None:
            return cls.from_asset(asset)
        return cls()

    @classmethod
    def from_asset(cls, asset: AssetT) -> "ResourceHandle[T, AssetT]":
        """Create handle with an Asset."""
        handle = cls()
        handle._init_asset(asset)
        return handle

    @classmethod
    def from_uuid(cls, uuid: str) -> "ResourceHandle[T, AssetT]":
        """Create handle by UUID using the configured resource manager factory."""
        if not cls._asset_by_uuid_getter:
            return cls()
        resource_manager = get_resource_manager()
        if resource_manager is None:
            return cls()
        getter = _resource_manager_getter(resource_manager, cls._asset_by_uuid_getter)

        asset = getter(uuid)
        if asset is not None:
            return cls.from_asset(asset)
        return cls()

    @property
    def is_direct(self) -> bool:
        """True if a direct raw object is stored."""
        return self._direct is not None

    @property
    def is_asset(self) -> bool:
        """True if an Asset is stored."""
        return self._asset is not None

    @property
    def name(self) -> str | None:
        """Resource name from Asset."""
        if self._asset is not None:
            return self._asset.name
        return None

    def get_asset(self) -> AssetT | None:
        """Get stored Asset."""
        return self._asset

    def get(self) -> T | None:
        """Get raw resource, if available."""
        if self._direct is not None:
            return self._direct
        if self._asset is not None:
            return self._get_resource_from_asset(self._asset)
        return None

    def _get_resource_from_asset(self, asset: AssetT) -> T | None:
        """Extract raw resource from Asset."""
        asset.ensure_loaded()
        return asset.resource

    def get_or_none(self) -> T | None:
        """Alias for get()."""
        return self.get()

    def _init_direct(self, resource: T) -> None:
        """Initialize with a direct raw object."""
        self._direct = resource
        self._asset = None

    def _init_asset(self, asset: AssetT) -> None:
        """Initialize with an Asset."""
        self._direct = None
        self._asset = asset

    def serialize(self) -> dict:
        """Serialize for scene saving."""
        if self._direct is not None:
            return self._serialize_direct()
        if self._asset is not None:
            result = {
                "uuid": self._asset.uuid,
                "name": self._asset.name,
            }
            if self._asset.source_path:
                result["type"] = "path"
                result["path"] = str(self._asset.source_path)
            else:
                result["type"] = "named"
            return result
        return {"type": "none"}

    def _serialize_direct(self) -> dict:
        """Serialize direct raw object. Subclasses should override."""
        return {"type": "direct_unsupported"}
