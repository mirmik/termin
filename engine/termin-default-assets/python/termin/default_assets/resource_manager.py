"""Default Termin ResourceManager implementation."""

from __future__ import annotations

import atexit
from typing import TYPE_CHECKING

from termin_assets import AssetRuntimeManager

from termin.default_assets.resource_api import DefaultAssetResourceMixin
from termin.default_assets.resource_accessors import DefaultResourceAccessorsMixin
from termin.default_assets.resource_registries import DefaultAssetRegistryFactoryMixin
from termin.default_assets.resource_serialization import DefaultSerializationMixin

if TYPE_CHECKING:
    from termin.default_assets.animation.asset import AnimationClipAsset
    from termin.default_assets.audio.asset import AudioClipAsset
    from termin.default_assets.mesh.asset import MeshAsset
    from termin.default_assets.navmesh.asset import NavMeshAsset
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.shader_asset import ShaderAsset
    from termin.default_assets.render.texture_asset import TextureAsset
    from termin.default_assets.voxels.asset import VoxelGridAsset
    from termin.prefab.asset import PrefabAsset
    from termin.default_assets.skeleton.asset import SkeletonAsset


class DefaultResourceManagerBase(DefaultAssetRegistryFactoryMixin, AssetRuntimeManager):
    """Base class assembling default canonical asset registries."""

    _instance: "DefaultResourceManagerBase | None" = None

    def __init__(self):
        super().__init__()

        self._prefab_registry = self._create_prefab_registry()
        self._material_registry = self._create_material_registry()
        self._shader_registry = self._create_shader_registry()
        self._mesh_registry = self._create_mesh_registry()
        self._texture_registry = self._create_texture_registry()
        self._voxel_grid_registry = self._create_voxel_grid_registry()
        self._navmesh_registry = self._create_navmesh_registry()
        self._animation_clip_registry = self._create_animation_clip_registry()
        self._skeleton_registry = self._create_skeleton_registry()
        self._audio_clip_registry = self._create_audio_clip_registry()
        self._ui_registry = self._create_ui_registry()
        self._pipeline_registry = self._create_pipeline_registry()

        for type_id, registry in {
            "prefab": self._prefab_registry,
            "material": self._material_registry,
            "shader": self._shader_registry,
            "mesh": self._mesh_registry,
            "texture": self._texture_registry,
            "voxel_grid": self._voxel_grid_registry,
            "navmesh": self._navmesh_registry,
            "animation_clip": self._animation_clip_registry,
            "skeleton": self._skeleton_registry,
            "audio_clip": self._audio_clip_registry,
            "ui": self._ui_registry,
            "pipeline": self._pipeline_registry,
        }.items():
            self.register_runtime_asset_registry(type_id, registry)

        self._register_builtin_asset_type_plugins()

    def _register_builtin_asset_type_plugins(self) -> None:
        self.register_default_asset_type_plugins()

    def unregister_runtime_asset(
        self,
        type_id: str,
        name: str,
        *,
        uuid: str | None = None,
    ):
        """Remove a runtime asset from its canonical registry."""
        asset = super().unregister_runtime_asset(type_id, name, uuid=uuid)
        if type_id == "material" and asset is not None:
            asset.unpublish()
        if type_id == "ui" and asset is not None and not asset.remove_native():
            from termin.base import log

            log.error(
                f"[DefaultResourceManager] Failed to remove native UI document "
                f"'{asset.name}' ({asset.uuid})"
            )
        return asset

    def unregister_runtime_asset_by_uuid(self, type_id: str, uuid: str):
        """Remove canonical UUID membership."""
        asset = self.get_runtime_asset_by_uuid(type_id, uuid)
        if asset is None:
            return None
        return self.unregister_runtime_asset(type_id, asset.name, uuid=uuid)

    def rename_runtime_asset(self, type_id: str, uuid: str, name: str) -> bool:
        return super().rename_runtime_asset(type_id, uuid, name)

    @property
    def _prefab_assets(self) -> dict[str, "PrefabAsset"]:
        return self._prefab_registry.unique_assets_by_name

    @property
    def _material_assets(self) -> dict[str, "MaterialAsset"]:
        return self._material_registry.unique_assets_by_name

    @property
    def _shader_assets(self) -> dict[str, "ShaderAsset"]:
        return self._shader_registry.unique_assets_by_name

    @property
    def _mesh_assets(self) -> dict[str, "MeshAsset"]:
        return self._mesh_registry.unique_assets_by_name

    @property
    def _texture_assets(self) -> dict[str, "TextureAsset"]:
        return self._texture_registry.unique_assets_by_name

    @property
    def _voxel_grid_assets(self) -> dict[str, "VoxelGridAsset"]:
        return self._voxel_grid_registry.unique_assets_by_name

    @property
    def _navmesh_assets(self) -> dict[str, "NavMeshAsset"]:
        return self._navmesh_registry.unique_assets_by_name

    @property
    def _animation_clip_assets(self) -> dict[str, "AnimationClipAsset"]:
        return self._animation_clip_registry.unique_assets_by_name

    @property
    def _skeleton_assets(self) -> dict[str, "SkeletonAsset"]:
        return self._skeleton_registry.unique_assets_by_name

    @property
    def _audio_clip_assets(self) -> dict[str, "AudioClipAsset"]:
        return self._audio_clip_registry.unique_assets_by_name

    @classmethod
    def instance(cls) -> "DefaultResourceManagerBase":
        if cls._instance is None:
            return cls._create_instance(install_source_loaders=True)
        return cls._instance

    @classmethod
    def initialize_for_package(cls) -> "DefaultResourceManagerBase":
        """Publish the Python catalog before importing game modules.

        RuntimePackageLoader owns the native resource stores. Game code and
        automation can still share Python assets without claiming those stores.
        """
        from termin_assets import get_resource_manager

        if cls._instance is not None or get_resource_manager() is not None:
            raise RuntimeError("Packaged player requires an unclaimed resource catalog")
        return cls._create_instance(install_source_loaders=False)

    @classmethod
    def _create_instance(cls, *, install_source_loaders: bool) -> "DefaultResourceManagerBase":
        from termin_assets import set_resource_manager_factory

        cls._instance = cls()
        try:
            set_resource_manager_factory(cls.instance, install_source_loaders=install_source_loaders)
        except BaseException:
            cls.shutdown_instance()
            raise
        return cls._instance

    def clear_runtime_state(self) -> None:
        """Drop runtime asset registries."""
        self._destroy_cached_pipelines()
        self._destroy_native_ui_documents()
        # Embedded assets may survive in parent/child cycles. Release the
        # catalog's ownership now, leaving independent scene references alive.
        for mesh_asset in self._mesh_registry.iter_assets():
            mesh_asset.unload()
        for material_asset in self._material_registry.iter_assets():
            material_asset.unpublish()

        for registry in list(self._runtime_asset_registries.values()):
            registry.clear()
        self._asset_store.clear()
        self.external_assets.clear()

    def _destroy_cached_pipelines(self) -> None:
        for asset in list(self._pipeline_registry.iter_assets()):
            # Pipeline assets own strong canonical handles, not mutable
            # execution instances. Dropping the handle releases the resource.
            asset.unload()

    def _destroy_native_ui_documents(self) -> None:
        for asset in tuple(self._ui_registry.iter_assets()):
            if not asset.remove_native():
                from termin.base import log

                log.error(
                    f"[DefaultResourceManager] Failed to remove native UI document "
                    f"'{asset.name}' ({asset.uuid}) during shutdown"
                )

    @classmethod
    def shutdown_instance(cls) -> None:
        """Clear and detach the process-wide default resource manager, if any."""
        instance = cls._instance
        if instance is None:
            return

        from termin_assets.resource_handle import shutdown_resource_providers

        shutdown_resource_providers()
        try:
            instance.clear_runtime_state()
        finally:
            cls._instance = None

    @classmethod
    def _reset_for_testing(cls) -> None:
        cls.shutdown_instance()


class DefaultResourceManager(
    DefaultResourceManagerBase,
    DefaultAssetResourceMixin,
    DefaultResourceAccessorsMixin,
    DefaultSerializationMixin,
):
    """Default asset runtime manager without editor-specific extensions."""

    pass


atexit.register(DefaultResourceManager.shutdown_instance)


__all__ = ["DefaultResourceManager", "DefaultResourceManagerBase"]
