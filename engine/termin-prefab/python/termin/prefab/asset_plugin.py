"""Prefab asset plugins."""

from __future__ import annotations

import json
from collections.abc import Callable, Iterable
from typing import TYPE_CHECKING

from termin.base import log

if TYPE_CHECKING:
    from termin.scene import TcScene
    from termin_assets import (
        AssetContext, AssetReloadEvent, AssetReloadSubscription,
        AssetRuntimeManager, AssetTypeRegistry, PreLoadResult,
    )


def subscribe_prefab_reloads(
    resource_manager: AssetRuntimeManager,
    scenes: Callable[[], Iterable[TcScene]],
) -> AssetReloadSubscription:
    """Reconcile the owner's current scenes on successful file reloads."""
    def on_reload(event: AssetReloadEvent) -> None:
        if event.type_id != "prefab":
            return
        asset = resource_manager.get_runtime_asset_by_uuid(event.type_id, event.uuid)
        if asset is not None and asset.version == event.version:
            asset.apply_to_scenes(scenes())

    return resource_manager.subscribe_asset_reloaded(on_reload)


class PrefabImportPlugin:
    """Import-side plugin for prefab files."""

    type_id = "prefab"
    extensions = {".prefab"}
    priority = 30

    def preload(self, path: str) -> "PreLoadResult | None":
        from termin_assets import PreLoadResult

        try:
            with open(path, "r", encoding="utf-8") as f:
                content = f.read()

            uuid = None
            try:
                data = json.loads(content)
                uuid = data.get("uuid")
            except json.JSONDecodeError:
                log.debug(f"[PrefabImportPlugin] Failed to parse JSON for UUID extraction: {path}")

            return PreLoadResult(
                resource_type=self.type_id,
                path=path,
                content=content,
                uuid=uuid,
            )

        except Exception:
            log.error(f"[PrefabImportPlugin] Failed to read {path}", exc_info=True)
            return None


class PrefabRuntimePlugin:
    """Runtime-side plugin for prefab registration and reload."""

    type_id = "prefab"

    def register(self, context: "AssetContext", result: "PreLoadResult") -> None:
        from termin.prefab.asset import PrefabAsset

        rm = context.resource_manager
        name = context.name
        asset = None
        candidate = rm.get_prefab_by_uuid(context.uuid)
        if isinstance(candidate, PrefabAsset):
            asset = candidate

        if asset is None:
            asset = PrefabAsset(
                data=None,
                name=name,
                source_path=result.path,
                uuid=context.uuid,
            )

        rm.register_prefab(name, asset, source_path=result.path)

    def reload(self, context: "AssetContext", result: "PreLoadResult") -> None:
        from termin.prefab.asset import PrefabAsset

        rm = context.resource_manager
        name = context.name
        asset = rm.get_runtime_asset_by_uuid(self.type_id, context.uuid)
        if asset is None:
            return

        if not asset.is_loaded:
            return

        if not asset.should_reload_from_file():
            return

        new_asset = PrefabAsset.from_file(result.path, name=name)
        asset.update_from(new_asset)

    def unregister(self, context: "AssetContext", result: "PreLoadResult") -> None:
        context.resource_manager.unregister_runtime_asset_by_uuid(self.type_id, context.uuid)


class PrefabAssetPlugin(PrefabImportPlugin, PrefabRuntimePlugin):
    """Compatibility combined prefab plugin."""


def create_import_plugin() -> PrefabImportPlugin:
    return PrefabImportPlugin()


def create_runtime_plugin() -> PrefabRuntimePlugin:
    return PrefabRuntimePlugin()


def register_prefab_import_plugin(registry: "AssetTypeRegistry") -> None:
    registry.register_import(PrefabImportPlugin())


def register_prefab_runtime_plugin(registry: "AssetTypeRegistry") -> None:
    registry.register_runtime(PrefabRuntimePlugin())


def register_prefab_asset_plugin(registry: "AssetTypeRegistry") -> None:
    register_prefab_import_plugin(registry)
    register_prefab_runtime_plugin(registry)
