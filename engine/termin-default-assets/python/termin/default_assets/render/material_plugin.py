"""Material asset plugins."""

from __future__ import annotations

import json
from typing import TYPE_CHECKING

from termin.base import log

if TYPE_CHECKING:
    from termin_assets import AssetContext, AssetTypeRegistry, PreLoadResult


class MaterialImportPlugin:
    """Import-side plugin for material files."""

    type_id = "material"
    extensions = {".material"}
    priority = 20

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
                log.debug(f"[MaterialImportPlugin] Failed to parse JSON for UUID extraction: {path}")

            return PreLoadResult(
                resource_type=self.type_id,
                path=path,
                content=content,
                uuid=uuid,
            )

        except Exception:
            log.error(f"[MaterialImportPlugin] Failed to read {path}", exc_info=True)
            return None


class MaterialRuntimePlugin:
    """Runtime-side plugin for material registration and reload."""

    type_id = "material"

    def register(self, context: "AssetContext", result: "PreLoadResult") -> None:
        from termin.default_assets.render.material_asset import MaterialAsset

        rm = context.resource_manager
        name = context.name
        asset = None
        candidate = rm.get_runtime_asset_by_uuid(self.type_id, context.uuid)
        if isinstance(candidate, MaterialAsset):
            asset = candidate

        if asset is None:
            asset = MaterialAsset(
                material=None,
                name=name,
                source_path=result.path,
                uuid=context.uuid,
            )

        asset.declare_runtime_material()
        if not asset.is_loaded:
            asset.stage_source(result.content)
        rm.register_material_asset(name, asset, source_path=result.path)

    def reload(self, context: "AssetContext", result: "PreLoadResult") -> bool:
        rm = context.resource_manager
        asset = rm.get_runtime_asset_by_uuid(self.type_id, context.uuid)
        if asset is None:
            return False

        if not asset.should_reload_from_file():
            return True

        if asset.is_loaded:
            return asset.reload()
        asset.stage_source(result.content)
        return True

    def unregister(self, context: "AssetContext", result: "PreLoadResult") -> None:
        context.resource_manager.unregister_runtime_asset_by_uuid(self.type_id, context.uuid)


class MaterialAssetPlugin(MaterialImportPlugin, MaterialRuntimePlugin):
    """Compatibility combined material plugin."""


def create_import_plugin() -> MaterialImportPlugin:
    return MaterialImportPlugin()


def create_runtime_plugin() -> MaterialRuntimePlugin:
    return MaterialRuntimePlugin()


def register_material_import_plugin(registry: "AssetTypeRegistry") -> None:
    registry.register_import(MaterialImportPlugin())


def register_material_runtime_plugin(registry: "AssetTypeRegistry") -> None:
    registry.register_runtime(MaterialRuntimePlugin())


def register_material_asset_plugin(registry: "AssetTypeRegistry") -> None:
    register_material_import_plugin(registry)
    register_material_runtime_plugin(registry)
