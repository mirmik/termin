"""Termin asset adapter for portable GLB scene data."""

from __future__ import annotations

from contextlib import contextmanager
import json
from pathlib import Path
import threading
import time
from uuid import uuid4
from typing import TYPE_CHECKING, Dict, Iterator, Literal, Protocol, cast

from termin.base import log
from termin_assets import DataAsset, EmbeddedAssetSpec, get_resource_manager

if TYPE_CHECKING:
    from termin_assets import Asset
    from termin.glb.loader import GLBSceneData
    from termin.default_assets.mesh.asset import MeshAsset
    from termin.default_assets.render.texture_asset import TextureAsset
    from termin.default_assets.animation.asset import AnimationClipAsset
    from termin.default_assets.skeleton.asset import SkeletonAsset


class GLBResourceManager(Protocol):
    """Resource-manager surface needed by GLB child asset registration."""

    def get_or_create_embedded_asset(self, spec: EmbeddedAssetSpec):
        ...

    def get_asset_by_uuid(self, uuid: str) -> "Asset | None":
        ...

    def register_asset_uuid_alias(self, alias: str, asset: "Asset") -> None:
        ...

    def unregister_runtime_asset_by_uuid(self, type_id: str, uuid: str) -> "Asset | None":
        ...


class GLBAsset(DataAsset["GLBSceneData"]):
    """
    Asset for GLB model files.

    IMPORTANT: Create through ResourceManager, not directly.
    This ensures proper registration and avoids duplicates.

    GLBAsset is a container that holds:
    - GLBSceneData (raw loaded data)
    - Child MeshAssets for each mesh in the GLB
    - Texture variants for embedded images and incompatible file samplers
    - Child SkeletonAssets for each skin
    - Child AnimationClipAssets for each animation

    Child assets are requested from ResourceManager during spec parsing through
    the generic embedded-asset API. GLBAsset never creates assets directly -
    only ResourceManager is allowed to create assets.
    """

    _uses_binary = True  # GLB is binary format

    def __init__(
        self,
        scene_data: "GLBSceneData | None" = None,
        name: str = "glb",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ):
        super().__init__(data=scene_data, name=name, source_path=source_path, uuid=uuid)

        # Spec settings
        self._normalize_scale: bool = False
        self._convert_to_z_up: bool = True
        self._blender_z_up_fix: bool = False
        # None follows the source-format policy: binary GLB uses cgltf, while
        # JSON glTF keeps the Python external-resource loader. A concrete value
        # is an explicit migration override and never an error fallback.
        self._import_backend_override: Literal["python", "cgltf"] | None = None

        # Child assets (created during spec parsing)
        self._mesh_assets: Dict[str, "MeshAsset"] = {}
        self._texture_assets: dict[str, "TextureAsset"] = {}
        self._mesh_aliases: dict[str, str] = {}
        self._mesh_spec_changed = False
        # A geometry request opens the source without marking the whole
        # model ready or publishing other children from a provider callback.
        self._child_source_lock = threading.Lock()
        self._child_source = None
        self._child_source_stamp = None
        self._skeleton_assets: Dict[str, "SkeletonAsset"] = {}
        self._animation_assets: Dict[str, "AnimationClipAsset"] = {}
        self._resource_manager: GLBResourceManager | None = None

    def set_resource_manager(self, resource_manager: GLBResourceManager) -> None:
        """Set the manager used to create/register GLB child assets."""
        self._resource_manager = resource_manager

    def _child_resource_manager(self) -> GLBResourceManager:
        if self._resource_manager is not None:
            return self._resource_manager
        resource_manager = get_resource_manager()
        if resource_manager is None:
            log.error(
                f"[GLBAsset] Resource manager is not configured; "
                f"cannot register child assets for '{self.name}'"
            )
            raise RuntimeError("Resource manager is not configured for GLB child assets")
        return resource_manager

    def _source_path_string(self) -> str | None:
        return str(self._source_path) if self._source_path else None

    @contextmanager
    def _load_stage(self, stage: str, **fields: object) -> Iterator[None]:
        started_at = time.perf_counter()
        thread_id = threading.get_ident()
        details = "".join(
            f" {key}='{value}'" if isinstance(value, str) else f" {key}={value}"
            for key, value in fields.items()
        )
        source_path = self._source_path_string() or ""
        log.info(
            f"[GLBAsset] stage-begin stage={stage}{details} "
            f"name='{self.name}' path='{source_path}' thread={thread_id}"
        )
        try:
            yield
        except Exception:
            log.error(
                f"[GLBAsset] stage-failed stage={stage}{details} "
                f"duration_ms={(time.perf_counter() - started_at) * 1000.0:.3f} "
                f"name='{self.name}' path='{source_path}' thread={thread_id}",
                exc_info=True,
            )
            raise
        log.info(
            f"[GLBAsset] stage-end stage={stage}{details} "
            f"duration_ms={(time.perf_counter() - started_at) * 1000.0:.3f} "
            f"name='{self.name}' path='{source_path}' thread={thread_id}"
        )

    def _get_or_create_child_asset(
        self,
        type_id: str,
        name: str,
        parent_key: str,
        uuid: str | None,
    ) -> "Asset":
        return self._child_resource_manager().get_or_create_embedded_asset(
            EmbeddedAssetSpec(
                type_id=type_id,
                name=name,
                parent=self,
                parent_key=parent_key,
                source_path=self._source_path_string(),
                uuid=uuid,
            )
        )

    def _animation_asset_name(self, anim_name: str) -> str:
        """Return the global asset name for a GLB-local animation name."""
        return f"{self._name}_{anim_name}"

    # --- Convenience property ---

    @property
    def scene_data(self) -> "GLBSceneData | None":
        """GLB scene data (lazy-loaded)."""
        return self.data

    # --- Spec parsing ---

    def _parse_spec_fields(self, spec_data: dict) -> None:
        """Parse GLB-specific spec fields and create child assets."""
        self._parse_settings(spec_data)
        self._declare_children(spec_data.get("resources", {}))

    def _parse_settings(self, spec_data: dict) -> None:
        self._normalize_scale = spec_data.get("normalize_scale", False)
        self._convert_to_z_up = spec_data.get("convert_to_z_up", True)
        self._blender_z_up_fix = spec_data.get("blender_z_up_fix", False)
        import_backend = spec_data.get("import_backend")
        if import_backend is not None and import_backend not in {"python", "cgltf"}:
            raise ValueError(
                f"GLB import_backend must be 'python' or 'cgltf', got {import_backend!r}"
            )
        self._import_backend_override = import_backend

    def _declare_children(self, resources: dict) -> None:
        mesh_uuids = resources.get("meshes", {})
        self._mesh_aliases = dict(resources.get("mesh_aliases", {}))
        migrated_meshes = self._migrate_mesh_keys(mesh_uuids)
        self._mesh_spec_changed = migrated_meshes != mesh_uuids
        skeleton_uuids = resources.get("skeletons", {})
        animation_uuids = resources.get("animations", {})
        if migrated_meshes:
            self._create_mesh_assets(migrated_meshes)
            self._register_mesh_aliases()
        if skeleton_uuids:
            self._create_skeleton_assets(skeleton_uuids)
        if animation_uuids:
            self._create_animation_assets(animation_uuids)
        for key, uuid in resources.get("textures", {}).items():
            index, encoding = key.split(":")
            self.texture_variant(int(index), encoding, uuid)

    def texture_variant(self, index: int, encoding: str, uuid: str | None = None) -> tuple["TextureAsset", bool]:
        """One child per glTF texture (image + sampler) and channel interpretation."""
        if index < 0 or encoding not in ("srgb", "linear"):
            raise ValueError(f"Invalid texture variant {index}:{encoding} in '{self.name}'")
        key = f"{index}:{encoding}"
        asset = self._texture_assets.get(key)
        if asset is not None:
            if uuid is not None and asset.uuid != uuid:
                raise ValueError(f"Conflicting UUID for texture '{key}' in '{self.name}'")
            return asset, False
        name = f"{self.name}_texture_{index}_{encoding}"
        asset = cast("TextureAsset", self._get_or_create_child_asset("texture", name, key, uuid))
        asset.parse_spec({"encoding": encoding})
        self._texture_assets[key] = asset
        return asset, True

    def save_texture_variants(self) -> None:
        self._save_spec_after_load()

    def _migrate_mesh_keys(self, mesh_uuids: dict[str, str]) -> dict[str, str]:
        if (self._source_path is None or self._effective_import_backend() != "cgltf"
                or not any("\\" in key for key in mesh_uuids)):
            return mesh_uuids

        from termin.glb.native import NativeGLBDocument

        document = NativeGLBDocument(self._source_path)
        names = set(document.mesh_keys)
        old_to_new = dict(zip(document.legacy_mesh_keys, document.mesh_keys, strict=True))
        migrated = dict(mesh_uuids)
        for key in sorted(mesh_uuids):
            if key in names:
                # The actual mesh name can itself contain a literal backslash.
                continue
            canonical_key = old_to_new.get(key)
            if canonical_key is None and "\\" in key:
                # The GLB may already have been re-exported using UTF-8.
                try:
                    canonical_key = json.loads(f'"{key}"')
                except json.JSONDecodeError:
                    continue
            if canonical_key not in names:
                continue
            old_uuid = migrated.pop(key)
            canonical_uuid = migrated.setdefault(canonical_key, old_uuid)
            if old_uuid == canonical_uuid:
                continue
            existing = self._mesh_aliases.get(old_uuid)
            if existing is not None and existing != canonical_uuid:
                raise ValueError(f"Conflicting canonical UUIDs for GLB mesh alias {old_uuid!r}")
            self._mesh_aliases[old_uuid] = canonical_uuid
        return migrated

    def _register_mesh_aliases(self) -> None:
        if not self._mesh_aliases:
            return
        from termin.mesh import tc_mesh_register_uuid_alias

        manager = self._child_resource_manager()
        assets = {asset.uuid: asset for asset in self._mesh_assets.values()}
        for alias, canonical_uuid in self._mesh_aliases.items():
            asset = assets.get(canonical_uuid)
            registered = manager.get_asset_by_uuid(alias)
            if asset is None or (registered is not None and registered is not asset):
                raise ValueError(f"Cannot bind GLB mesh alias {alias!r} to {canonical_uuid!r}")
            if not tc_mesh_register_uuid_alias(alias, asset.cached_data):
                raise ValueError(f"Cannot register native GLB mesh alias {alias!r}")
            manager.register_asset_uuid_alias(alias, asset)

    def _create_mesh_assets(self, mesh_uuids: Dict[str, str]) -> None:
        """Get or create child MeshAssets with UUIDs from spec via ResourceManager.

        Also declares meshes for process-wide UUID lazy loading.
        """
        for mesh_name, mesh_uuid in mesh_uuids.items():
            if mesh_name in self._mesh_assets and self._mesh_assets[mesh_name].uuid == mesh_uuid:
                continue
            full_name = f"{self._name}_{mesh_name}"
            asset = cast(
                "MeshAsset",
                self._get_or_create_child_asset("mesh", full_name, mesh_name, mesh_uuid),
            )
            self._mesh_assets[mesh_name] = asset

            asset.declare_runtime_mesh()

    def _create_skeleton_assets(self, skeleton_uuids: Dict[str, str]) -> None:
        """Get or create child SkeletonAssets with UUIDs from spec via ResourceManager.

        Also declares skeletons for process-wide UUID lazy loading.
        """
        from termin.skeleton._skeleton_native import (
            tc_skeleton_declare,
            tc_skeleton_is_loaded,
        )

        for skeleton_key, skeleton_uuid in skeleton_uuids.items():
            if skeleton_key in self._skeleton_assets and self._skeleton_assets[skeleton_key].uuid == skeleton_uuid:
                continue
            # skeleton_key is "skeleton" or "skeleton_N"
            idx = 0 if skeleton_key == "skeleton" else int(skeleton_key.split("_")[1])
            skeleton_name = f"{self._name}_skeleton" if idx == 0 else f"{self._name}_skeleton_{idx}"

            asset = cast(
                "SkeletonAsset",
                self._get_or_create_child_asset("skeleton", skeleton_name, skeleton_key, skeleton_uuid),
            )
            self._skeleton_assets[skeleton_key] = asset

            # Declare skeleton in tc_skeleton registry if not already loaded
            tc_skel = tc_skeleton_declare(skeleton_uuid, skeleton_name)
            if tc_skel.is_valid:
                asset.set_runtime_data(tc_skel, loaded=tc_skeleton_is_loaded(tc_skel))

    def _create_animation_assets(self, animation_uuids: Dict[str, str]) -> None:
        """Get or create child AnimationClipAssets with UUIDs from spec via ResourceManager.

        Also declares animations for process-wide UUID lazy loading.
        """
        from termin.animation._animation_native import (
            tc_animation_declare,
            tc_animation_is_loaded,
        )

        for anim_name, anim_uuid in animation_uuids.items():
            if anim_name in self._animation_assets and self._animation_assets[anim_name].uuid == anim_uuid:
                continue
            asset_name = self._animation_asset_name(anim_name)
            asset = cast(
                "AnimationClipAsset",
                self._get_or_create_child_asset("animation_clip", asset_name, anim_name, anim_uuid),
            )
            self._animation_assets[anim_name] = asset

            # Keep the runtime clip name GLB-local. AnimationPlayer uses clip.name()
            # as the gameplay key, so callers can still play "Walk" on each player.
            tc_anim = tc_animation_declare(anim_uuid, anim_name)
            if tc_anim.is_valid:
                asset.set_runtime_data(tc_anim, loaded=tc_animation_is_loaded(tc_anim))

    def _build_spec_data(self) -> dict:
        """Build spec data with GLB settings and child UUIDs."""
        spec = super()._build_spec_data()

        # Settings (only non-defaults)
        if self._normalize_scale:
            spec["normalize_scale"] = True
        if not self._convert_to_z_up:
            spec["convert_to_z_up"] = False
        if self._blender_z_up_fix:
            spec["blender_z_up_fix"] = True
        if self._import_backend_override is not None:
            spec["import_backend"] = self._import_backend_override

        # Child asset UUIDs
        resources: Dict[str, Dict[str, str]] = {}

        if self._mesh_assets:
            resources["meshes"] = {
                name: asset.uuid for name, asset in self._mesh_assets.items()
            }
        if self._mesh_aliases:
            resources["mesh_aliases"] = dict(self._mesh_aliases)
        if self._texture_assets:
            resources["textures"] = {key: asset.uuid for key, asset in self._texture_assets.items()}
        if self._skeleton_assets:
            resources["skeletons"] = {
                key: asset.uuid for key, asset in self._skeleton_assets.items()
            }
        if self._animation_assets:
            resources["animations"] = {
                name: asset.uuid for name, asset in self._animation_assets.items()
            }

        if resources:
            spec["resources"] = resources

        return spec

    # --- Content parsing ---

    def _effective_import_backend(self) -> Literal["python", "cgltf"]:
        if self._import_backend_override is not None:
            return self._import_backend_override
        if self._source_path is not None and self._source_path.suffix.lower() == ".glb":
            return "cgltf"
        return "python"

    def _read_file(self) -> bytes:
        """Avoid copying a GLB that the cgltf backend will map read-only."""
        if self._effective_import_backend() == "cgltf":
            return b""
        return super()._read_file()

    def _parse_content(self, content: bytes) -> "GLBSceneData | None":
        """Parse GLB/glTF content."""
        if self._effective_import_backend() == "cgltf":
            from termin.glb.native import NativeGLBDocument, NativeGLBSceneData

            if self._source_path is None:
                raise RuntimeError("cgltf GLB import requires a source path")
            if self._source_path.suffix.lower() != ".glb":
                raise RuntimeError(
                    f"cgltf import currently supports binary .glb only: {self._source_path}"
                )
            document = NativeGLBDocument(self._source_path)
            return NativeGLBSceneData(
                document,
                normalize_scale=self._normalize_scale,
                convert_to_z_up=self._convert_to_z_up,
                blender_z_up_fix=self._blender_z_up_fix,
            )

        from termin.glb.loader import load_glb_file_from_buffer, load_glb_file_normalized

        if self._source_path is not None:
            return load_glb_file_normalized(
                self._source_path,
                normalize_scale=self._normalize_scale,
                convert_to_z_up=self._convert_to_z_up,
                blender_z_up_fix=self._blender_z_up_fix,
            )

        return load_glb_file_from_buffer(
            content,
            normalize_scale=self._normalize_scale,
            convert_to_z_up=self._convert_to_z_up,
            blender_z_up_fix=self._blender_z_up_fix,
        )

    def child_source(self, *, refresh: bool = False):
        """Share a read-only container across mesh, texture and rig builders."""
        if self._source_path is None:
            raise ValueError(f"No source path for '{self.name}'")
        # Only the first reader opens the container. Builders use independent
        # buffers. Never enter ensure_loaded or run a publication under this lock.
        with self._child_source_lock:
            stat = self._source_path.stat()
            stamp = (self._source_path, stat.st_mtime_ns, stat.st_size, self._effective_import_backend(),
                     self._normalize_scale, self._convert_to_z_up, self._blender_z_up_fix)
            if self._child_source_stamp != stamp or refresh:
                # Both path-based backends open the file themselves.
                scene = self._parse_content(b"")
                if scene is None:
                    raise ValueError(f"Cannot open '{self._source_path}'")
                self._child_source, self._child_source_stamp = scene, stamp
            return self._child_source

    def prepare_child_mesh(self, key: str, child: "MeshAsset", context):
        from termin.glb.native import NativeGLBSceneData

        if self._mesh_assets.get(key) is not child or self._source_path is None:
            raise ValueError(f"Unknown mesh '{key}' in '{self.name}'")
        scene = self.child_source(refresh=bool(context.expected_version))
        if isinstance(scene, NativeGLBSceneData):
            document = scene.native_document
            return document.prepare_geometry(document.mesh_keys.index(key), convert_to_z_up=self._convert_to_z_up)
        from termin.glb_adapters.instantiator import _glb_mesh_geometry

        mesh = next((item for item in scene.meshes if item.name == key), None)
        if mesh is None:
            raise ValueError(f"No geometry for '{key}' in '{self.name}'")
        from termin.mesh import TcMeshDraft

        return TcMeshDraft.from_interleaved(**_glb_mesh_geometry(mesh))

    def prepare_child_texture(self, key: str, child: "TextureAsset", context):
        if self._texture_assets.get(key) is not child:
            raise ValueError(f"Unknown texture '{key}' in '{self.name}'")
        scene = self.cached_data if self.is_loaded and not context.reload else self.child_source(refresh=context.reload)
        return self._texture_draft(scene, key, child, context.expected_version)

    def _texture_draft(self, scene, key: str, child: "TextureAsset", revision: int):
        from termin.glb_adapters.instantiator import _native_sampler, prepare_glb_texture

        index = int(key.split(":")[0])
        texture = next((item for item in scene.textures if item.index == index), None)
        if texture is None:
            raise ValueError(f"No texture '{key}' in '{self.name}'")
        return prepare_glb_texture(child.cached_data, revision, texture, child.name,
                                   child.encoding, _native_sampler(texture))

    def unload(self) -> None:
        with self._child_source_lock:
            self._child_source = self._child_source_stamp = None
        super().unload()

    def _child_groups(self):
        return {
            "mesh": self._mesh_assets,
            "texture": self._texture_assets,
            "skeleton": self._skeleton_assets,
            "animation_clip": self._animation_assets,
        }

    def _child_keys(self) -> dict[str, set[str]]:
        return {kind: set(group) for kind, group in self._child_groups().items()}

    def has_loaded_children(self) -> bool:
        return any(asset.is_loaded for group in self._child_groups().values() for asset in group.values())

    def _retire_except(self, keep: dict[str, set[str]]) -> None:
        for kind, group in self._child_groups().items():
            for key in group.keys() - keep.get(kind, set()):
                child = group[key]
                manager = self._child_resource_manager()
                if manager.get_asset_by_uuid(child.uuid) is not child:
                    raise RuntimeError(f"Stale {kind} registration for {child.uuid}")
                handle = child.cached_data
                # The texture registry unpublishes its own declarations.
                if kind != "texture" and handle is not None and handle.is_valid:
                    # An open scene keeps its last payload, but future lookups must miss.
                    if not handle._unpublish():
                        log.warn(f"[GLBAsset] Already unpublished {kind} '{child.uuid}'")
                manager.unregister_runtime_asset_by_uuid(kind, child.uuid)
                child.detach_from_parent()
                del group[key]
        live = {asset.uuid for asset in self._mesh_assets.values()}
        self._mesh_aliases = {key: value for key, value in self._mesh_aliases.items() if value in live}

    def unregister_children(self) -> None:
        self._retire_except({})

    def reload_with_spec(self, spec_data: dict | None) -> bool:
        """Keep the previous declarations and import settings on a failed reload."""
        previous = self._build_spec_data()
        previous_keys = self._child_keys()
        previous_spec_changed = self._mesh_spec_changed
        success = False
        try:
            spec_data = spec_data or {}
            resources = spec_data.get("resources", {})
            if resources.get("mesh_aliases", {}) != self._mesh_aliases:
                raise ValueError(f"Cannot change published mesh aliases while reloading '{self.name}'")
            self.parse_spec(spec_data)
            if self._build_spec_data().get("resources", {}) != resources:
                self._mesh_spec_changed = True
            success = self.reload()
            return success
        finally:
            if not success:
                self._retire_except(previous_keys)
                self._parse_settings(previous)
                self._mesh_aliases = previous.get("resources", {}).get("mesh_aliases", {})
                self._mesh_spec_changed = previous_spec_changed

    def _on_loaded(self) -> None:
        """Prepare the entire model before changing any existing scene payload."""
        from termin.glb.native import NativeGLBSceneData, PreparedMesh

        scene = self._data
        native = isinstance(scene, NativeGLBSceneData)
        previous = self._child_keys()
        active = {kind: set() for kind in previous}
        mesh_assets = []
        mesh_candidates = []
        texture_candidates = []
        rigs = []

        def prepare(kind, key, asset, build, *args, **kwargs):
            if key in active[kind]:
                raise ValueError(f"Duplicate {kind} key '{key}' in '{self.name}'")
            active[kind].add(key)
            current = asset.cached_data
            with self._load_stage(f"prepare-{kind}", child=key):
                if kind == "mesh":
                    if native:
                        candidate = build(*args, asset.uuid, existing=current, **kwargs)
                    else:
                        from termin.mesh import TcMesh, TcMeshDraft

                        target = current if current is not None else TcMesh.get_or_create(asset.uuid)
                        if not target.is_valid or target.uuid != asset.uuid:
                            raise RuntimeError(f"Invalid mesh target for '{key}' in '{self.name}'")
                        expected = target.version
                        draft = TcMeshDraft.from_interleaved(**build(*args))
                        candidate = PreparedMesh(target, expected, draft, key)
                    mesh_assets.append(asset)
                    mesh_candidates.append(candidate)
                    return

                target = str(uuid4()) if current is not None else asset.uuid
                handle = build(*args, target, **kwargs)
                if handle is None or not handle.is_valid or handle.uuid != target:
                    raise RuntimeError(f"Failed to build {kind} '{key}' in '{self.name}'")

                rigs.append((asset, current, handle))

        try:
            if self._texture_assets:
                from termin.glb_adapters.instantiator import _plan_texture_imports

                active["texture"] = self._texture_assets.keys() & {
                    f"{index}:{plan.encoding}" for plan in _plan_texture_imports(scene)
                    for index in plan.texture_indices
                }
                # Previously decoded variants keep their records across reimport.
                # Unused declarations stay lazy.
                for key in sorted(active["texture"]):
                    child = self._texture_assets[key]
                    if child.is_loaded:
                        draft = self._texture_draft(scene, key, child, child.cached_data.revision)
                        texture_candidates.append((child, draft))
            if native:
                document = scene.native_document
                rig_options = dict(
                    normalize_scale=self._normalize_scale,
                    convert_to_z_up=self._convert_to_z_up,
                    blender_z_up_fix=self._blender_z_up_fix,
                )
            else:
                from termin.animation import clip_from_glb
                from termin.glb_adapters.instantiator import _glb_mesh_geometry, _glb_skin_to_tc_skeleton

            for mesh in scene.meshes:
                key = mesh.resource_key if native else mesh.name
                asset = self._mesh_assets.get(key) or self._create_new_mesh_asset(key, mesh.name)
                if native:
                    prepare("mesh", key, asset, document.prepare_mesh, mesh.native_index,
                            name=asset.name, convert_to_z_up=self._convert_to_z_up)
                else:
                    prepare("mesh", key, asset, _glb_mesh_geometry, mesh)

            for index, skin in enumerate(scene.skins):
                key = "skeleton" if index == 0 else f"skeleton_{index}"
                asset = self._skeleton_assets.get(key) or self._create_new_skeleton_asset(key, index)
                if native:
                    prepare("skeleton", key, asset, document.build_skeleton, index, name=skin.name, **rig_options)
                else:
                    prepare("skeleton", key, asset, _glb_skin_to_tc_skeleton, skin, scene.nodes)

            for clip in scene.animations:
                key = clip.resource_key if native else clip.name
                asset = self._animation_assets.get(key) or self._create_new_animation_asset(key, clip.name)
                if native:
                    prepare("animation_clip", key, asset, document.build_animation_clip,
                            clip.native_index, name=clip.name, **rig_options)
                else:
                    prepare("animation_clip", key, asset, clip_from_glb, clip)

            with self._load_stage("publish-children"):
                # Check all mesh versions in the same store transaction. Rig
                # exchange and catalog callbacks run only after it succeeds.
                meshes = PreparedMesh.publish_batch(mesh_candidates)
                for asset, handle in zip(mesh_assets, meshes, strict=True):
                    asset.set_runtime_data(handle, loaded=True)
                for child, draft in texture_candidates:
                    if not draft.commit():
                        raise RuntimeError(f"Rejected stale GLB texture '{child.uuid}'")
                    child.set_runtime_data(child.cached_data, loaded=True)
                for asset, current, handle in rigs:
                    if current is not None:
                        current._exchange_payload(handle)
                        handle = current
                    asset.set_runtime_data(handle, loaded=True)
                self._retire_except(active)
        except Exception:
            self._retire_except(previous)
            raise

        with self._child_source_lock:
            self._child_source = self._child_source_stamp = None

        if (previous != active or self._mesh_spec_changed) and self._source_path:
            with self._load_stage("save-spec"):
                self._save_spec_after_load()
            self._mesh_spec_changed = False

    def _create_new_mesh_asset(
        self, mesh_key: str, mesh_name: str | None = None
    ) -> "MeshAsset":
        """Get or create a MeshAsset for a mesh discovered during load via ResourceManager."""
        mesh_name = mesh_name or mesh_key
        full_name = f"{self._name}_{mesh_name}"
        asset = cast(
            "MeshAsset",
            self._get_or_create_child_asset("mesh", full_name, mesh_key, None),
        )
        self._mesh_assets[mesh_key] = asset
        return asset

    def _create_new_skeleton_asset(self, skeleton_key: str, index: int) -> "SkeletonAsset":
        """Get or create a SkeletonAsset for a skeleton discovered during load via ResourceManager."""
        skeleton_name = f"{self._name}_skeleton" if index == 0 else f"{self._name}_skeleton_{index}"
        asset = cast(
            "SkeletonAsset",
            self._get_or_create_child_asset("skeleton", skeleton_name, skeleton_key, None),
        )
        self._skeleton_assets[skeleton_key] = asset
        return asset

    def _create_new_animation_asset(
        self, animation_key: str, anim_name: str | None = None
    ) -> "AnimationClipAsset":
        """Get or create an AnimationClipAsset for an animation discovered during load via ResourceManager."""
        anim_name = anim_name or animation_key
        asset_name = self._animation_asset_name(anim_name)
        asset = cast(
            "AnimationClipAsset",
            self._get_or_create_child_asset(
                "animation_clip", asset_name, animation_key, None
            ),
        )
        self._animation_assets[animation_key] = asset
        return asset

    # --- Child asset access ---

    def get_mesh_assets(self) -> Dict[str, "MeshAsset"]:
        """Get all child mesh assets."""
        return self._mesh_assets

    def get_skeleton_assets(self) -> Dict[str, "SkeletonAsset"]:
        """Get all child skeleton assets."""
        return self._skeleton_assets

    def get_animation_assets(self) -> Dict[str, "AnimationClipAsset"]:
        """Get all child animation clip assets."""
        return self._animation_assets

    # --- Content info methods ---

    def get_mesh_count(self) -> int:
        """Get number of meshes in the GLB."""
        if self._data is None:
            return len(self._mesh_assets)  # Return spec count if not loaded
        return len(self._data.meshes)

    def get_animation_count(self) -> int:
        """Get number of animations in the GLB."""
        if self._data is None:
            return len(self._animation_assets)
        return len(self._data.animations)

    def has_skeleton(self) -> bool:
        """Check if GLB has skeleton data."""
        if self._data is None:
            return len(self._skeleton_assets) > 0
        return len(self._data.skins) > 0

    def get_bone_count(self) -> int:
        """Get total bone count from all skins."""
        if self._data is None:
            return 0
        return sum(s.joint_count for s in self._data.skins)
