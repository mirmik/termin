"""AssetRegistry factories for default Termin asset types."""

from __future__ import annotations


class DefaultAssetRegistryFactoryMixin:
    """Create runtime registries for asset types owned by default-assets.

    The host resource manager provides the canonical ``_asset_store`` and stores registry
    attributes. Keeping the factories here lets application hosts assemble a
    concrete manager without making ``termin-app`` own default asset type
    wiring.
    """

    def _create_prefab_registry(self):
        """Create AssetRegistry for prefabs."""
        from termin_assets import AssetRegistry

        def data_from_asset(asset):
            return asset

        def data_to_asset(data):
            for asset in self._prefab_registry.iter_assets():
                if asset is data:
                    return asset
            return None

        def get_asset_class():
            from termin.prefab.asset import PrefabAsset
            return PrefabAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_material_registry(self):
        """Create AssetRegistry for materials."""
        from termin_assets import AssetRegistry
        from termin.materials import TcMaterial

        def data_from_asset(asset):
            cached = asset.cached_data
            if cached is not None and cached.is_valid:
                return cached
            if asset.source_path is not None:
                material = asset.declare_runtime_material()
            else:
                material = TcMaterial.from_uuid(asset.uuid)
            return material if material.is_valid else None

        def data_to_asset(data):
            if not isinstance(data, TcMaterial) or not data.is_valid:
                return None
            asset = self._material_registry.get_asset_by_uuid(data.uuid)
            if asset is None:
                return None
            current = asset.cached_data
            if current is None:
                current = TcMaterial.from_uuid(data.uuid)
            return asset if current._same_record(data) else None

        def get_asset_class():
            from termin.default_assets.render.material_asset import MaterialAsset
            return MaterialAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_shader_registry(self):
        """Create AssetRegistry for shader programs."""
        from termin_assets import AssetRegistry
        from termin.base import log
        from termin.default_assets.render.shader_asset import ShaderAsset
        from termin.graphics import TcShaderProgram

        class ShaderRegistry(AssetRegistry[ShaderAsset, TcShaderProgram]):
            def register(self, name, asset, source_path=None, uuid=None):
                program = asset.cached_data
                if program is None or not program.is_valid or program.is_pinned or program.uuid != (uuid or asset.uuid):
                    log.error(f"[ShaderRegistry] Invalid program declaration for shader '{asset.uuid}'")
                    raise ValueError(f"Invalid program declaration for shader '{asset.uuid}'")
                super().register(name, asset, source_path, uuid)

            def unregister_by_uuid(self, uuid):
                asset = super().unregister_by_uuid(uuid)
                if asset is not None:
                    asset.unpublish()
                return asset

        def data_from_asset(asset):
            return asset.program

        def data_to_asset(data):
            if not isinstance(data, TcShaderProgram) or not data.is_valid:
                return None
            asset = self._shader_registry.get_asset_by_uuid(data.uuid)
            if asset is None or asset.cached_data is None:
                return None
            return asset if asset.cached_data._same_record(data) else None

        return ShaderRegistry(
            asset_class=ShaderAsset,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_mesh_registry(self):
        """Create AssetRegistry for meshes."""
        from termin_assets import AssetRegistry
        from termin.default_assets.mesh.asset import MeshAsset
        from termin.mesh import TcMesh

        def data_from_asset(asset: MeshAsset) -> TcMesh | None:
            mesh = asset.cached_data
            if mesh is not None and mesh.is_valid:
                return mesh
            if asset.source_path is not None or asset.embedded_parent is not None:
                return asset.declare_runtime_mesh()
            mesh = TcMesh.from_uuid(asset.uuid)
            return mesh if mesh.is_valid else None

        def data_to_asset(mesh: TcMesh) -> MeshAsset | None:
            if mesh is None or not mesh.is_valid:
                return None
            canonical = self._mesh_registry.get_asset_by_uuid(mesh.uuid)
            if canonical is not None:
                current = canonical.cached_data
                if current is None:
                    current = TcMesh.from_uuid(mesh.uuid)
                return canonical if current._same_record(mesh) else None
            for asset in self._mesh_registry.iter_assets():
                cached = asset.cached_data
                if cached is not None and cached._same_record(mesh):
                    return asset
            return None

        return AssetRegistry[MeshAsset, TcMesh](
            asset_class=MeshAsset,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_texture_registry(self):
        """Create AssetRegistry for textures."""
        from termin_assets import AssetRegistry
        from termin.default_assets.render.texture_asset import TextureAsset
        from termin.graphics import TcTexture

        class TextureRegistry(AssetRegistry[TextureAsset, TcTexture]):
            """Tie native declaration ownership to UUID membership, including lazy entries."""

            def register(self, name, asset, source_path=None, uuid=None):
                previous = self.get_asset_by_uuid(uuid or asset.uuid)
                super().register(name, asset, source_path, uuid)
                try:
                    asset.declare_runtime_texture()
                except Exception:
                    if previous is None:
                        super().unregister_by_uuid(asset.uuid)
                    raise

            def unregister_by_uuid(self, uuid):
                asset = super().unregister_by_uuid(uuid)
                if asset is not None:
                    asset.unpublish()
                return asset

        def data_to_asset(texture: TcTexture) -> TextureAsset | None:
            if texture is None or not texture.is_valid:
                return None
            asset = self._texture_registry.get_asset_by_uuid(texture.uuid)
            if asset is None or asset.cached_data is None:
                return None
            return asset if asset.cached_data._same_record(texture) else None

        return TextureRegistry(
            asset_class=TextureAsset,
            asset_store=self._asset_store,
            data_from_asset=TextureAsset.declare_runtime_texture,
            data_to_asset=data_to_asset,
        )

    def _create_voxel_grid_registry(self):
        """Create AssetRegistry for voxel grids."""
        from termin_assets import AssetRegistry
        from termin.voxels._voxels_native import TcVoxelGrid

        def data_from_asset(asset):
            return TcVoxelGrid.from_uuid(asset.uuid)

        def data_to_asset(data: TcVoxelGrid):
            if not isinstance(data, TcVoxelGrid) or not data.is_valid:
                return None
            for asset in self._voxel_grid_registry.iter_assets():
                if asset.uuid == data.uuid:
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.voxels.asset import VoxelGridAsset
            return VoxelGridAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_navmesh_registry(self):
        """Create AssetRegistry for navmeshes."""
        from termin_assets import AssetRegistry
        from termin.navmesh._navmesh_native import TcNavMesh

        def data_from_asset(asset):
            return TcNavMesh.from_uuid(asset.uuid)

        def data_to_asset(data: TcNavMesh):
            if not isinstance(data, TcNavMesh) or not data.is_valid:
                return None
            for asset in self._navmesh_registry.iter_assets():
                if asset.uuid == data.uuid:
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.navmesh.asset import NavMeshAsset
            return NavMeshAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_animation_clip_registry(self):
        """Create AssetRegistry for animation clips."""
        from termin_assets import AssetRegistry
        from termin.animation import TcAnimationClip
        from termin.animation._animation_native import tc_animation_declare

        def data_from_asset(asset):
            clip = TcAnimationClip.from_uuid(asset.uuid)
            if clip.is_valid:
                return clip
            if asset.source_path is not None or asset.embedded_parent is not None:
                return tc_animation_declare(asset.uuid, asset.name)
            return None

        def data_to_asset(data):
            if not isinstance(data, TcAnimationClip) or not data.is_valid:
                return None
            for asset in self._animation_clip_registry.iter_assets():
                if asset.uuid == data.uuid:
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.animation.asset import AnimationClipAsset
            return AnimationClipAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_skeleton_registry(self):
        """Create AssetRegistry for skeletons."""
        from termin_assets import AssetRegistry
        from termin.skeleton import TcSkeleton
        from termin.skeleton._skeleton_native import tc_skeleton_declare

        def data_from_asset(asset):
            skeleton = TcSkeleton.from_uuid(asset.uuid)
            if skeleton.is_valid:
                return skeleton
            if asset.source_path is not None or asset.embedded_parent is not None:
                return tc_skeleton_declare(asset.uuid, asset.name)
            return None

        def data_to_asset(data):
            if not isinstance(data, TcSkeleton) or not data.is_valid:
                return None
            for asset in self._skeleton_registry.iter_assets():
                if asset.uuid == data.uuid:
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.skeleton.asset import SkeletonAsset
            return SkeletonAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_audio_clip_registry(self):
        """Create AssetRegistry for audio clips."""
        from termin_assets import AssetRegistry
        from termin.audio import TcAudioClip

        def data_from_asset(asset):
            return asset.clip

        def data_to_asset(clip):
            if not isinstance(clip, TcAudioClip) or not clip.is_valid:
                return None
            for asset in self._audio_clip_registry.iter_assets():
                if asset.uuid == clip.uuid:
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.audio.asset import AudioClipAsset
            return AudioClipAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_ui_registry(self):
        """Create AssetRegistry for native UI document sources."""
        from termin_assets import AssetRegistry
        from termin.gui_native import UiDocumentAsset

        def data_from_asset(asset):
            return asset.resource

        def data_to_asset(document):
            if not isinstance(document, UiDocumentAsset) or not document.valid:
                return None
            for asset in self._ui_registry.iter_assets():
                if asset.uuid == document.uuid:
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.ui.document_asset import UiDocumentSourceAsset
            return UiDocumentSourceAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )

    def _create_pipeline_registry(self):
        """Create AssetRegistry for render pipelines."""
        from termin_assets import AssetRegistry

        def data_from_asset(asset):
            return asset.canonical_resource

        def data_to_asset(data):
            data_uuid = data.uuid if data is not None else None
            for asset in self._pipeline_registry.iter_assets():
                resource = asset.cached_data
                if resource is data or (data_uuid and resource is not None and resource.uuid == data_uuid):
                    return asset
            return None

        def get_asset_class():
            from termin.default_assets.render.pipeline_asset import PipelineAsset
            return PipelineAsset

        return AssetRegistry(
            asset_class=get_asset_class,
            asset_store=self._asset_store,
            data_from_asset=data_from_asset,
            data_to_asset=data_to_asset,
        )
