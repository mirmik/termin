"""Mesh asset plugin."""

from __future__ import annotations

from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from termin_assets import AssetContext, AssetTypeRegistry, PreLoadResult


class MeshImportPlugin:
    """Import-side plugin for standalone mesh source files."""

    type_id = "mesh"
    extensions = {".stl", ".obj"}
    priority = 10

    def preload(self, path: str) -> "PreLoadResult | None":
        from termin_assets import AssetIdentityPolicy, PreLoadResult, read_spec_file

        spec_data = read_spec_file(path)
        uuid = spec_data.get("uuid") if spec_data else None
        return PreLoadResult(
            resource_type=self.type_id,
            path=path,
            content=None,
            uuid=uuid,
            spec_data=spec_data,
            identity_policy=AssetIdentityPolicy.GENERATE_SIDECAR,
        )


class MeshRuntimePlugin:
    """Runtime-side plugin handling standalone mesh asset registration and reload."""

    type_id = "mesh"

    def register(self, context: "AssetContext", result: "PreLoadResult") -> None:
        from termin.default_assets.mesh.asset import MeshAsset

        rm = context.resource_manager
        name = context.name
        asset = None
        candidate = rm.get_runtime_asset_by_uuid(self.type_id, context.uuid)
        if isinstance(candidate, MeshAsset):
            asset = candidate

        if asset is None:
            asset = MeshAsset(
                mesh_data=None,
                name=name,
                source_path=result.path,
                uuid=context.uuid,
            )

        asset.parse_spec(result.spec_data)
        rm.register_runtime_asset(self.type_id, name, asset, source_path=result.path, uuid=context.uuid)

    def reload(self, context: "AssetContext", result: "PreLoadResult") -> bool:
        rm = context.resource_manager
        asset = rm.get_runtime_asset_by_uuid(self.type_id, context.uuid)
        if asset is None:
            return False

        if not asset.is_loaded:
            asset.parse_spec(result.spec_data)
            return True

        if not asset.should_reload_from_file():
            return True

        return asset.reload_with_spec(result.spec_data)

    def unregister(self, context: "AssetContext", result: "PreLoadResult") -> None:
        from termin.base import log

        asset = context.resource_manager.unregister_runtime_asset_by_uuid(self.type_id, context.uuid)
        if asset is not None:
            mesh = asset.cached_data
            if mesh is not None and mesh.is_valid and not mesh._unpublish():
                log.warn(f"[MeshAsset] Already unpublished mesh '{context.uuid}'")
            asset.unload()


class MeshAssetPlugin(MeshImportPlugin, MeshRuntimePlugin):
    """Compatibility combined mesh plugin."""


def create_import_plugin() -> MeshImportPlugin:
    return MeshImportPlugin()


def create_runtime_plugin() -> MeshRuntimePlugin:
    return MeshRuntimePlugin()


def register_mesh_import_plugin(registry: "AssetTypeRegistry") -> None:
    registry.register_import(MeshImportPlugin())


def register_mesh_runtime_plugin(registry: "AssetTypeRegistry") -> None:
    registry.register_runtime(MeshRuntimePlugin())


def register_mesh_asset_plugin(registry: "AssetTypeRegistry") -> None:
    register_mesh_import_plugin(registry)
    register_mesh_runtime_plugin(registry)
