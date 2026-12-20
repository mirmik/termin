"""Discover referenced GLB children in a clean build process."""

from __future__ import annotations

from collections.abc import Collection
from dataclasses import dataclass, field
import json
from pathlib import Path
from typing import TYPE_CHECKING
from uuid import uuid4

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic, RuntimeRefs
from termin.project_build.runtime_package.rigs import RigSources
from termin.project_build.runtime_package.textures import (
    GLBTextureSource, SUPPORTED_TEXTURE_SUFFIXES, iter_project_asset_paths,
)

if TYPE_CHECKING:
    from termin.glb.loader import GLBTcTexture
    from termin.glb.native import NativeGLBDocument
    from termin.mesh import TcMesh


@dataclass
class GLBSources:
    root: Path
    # Keep native resources alive through shader usage collection.
    meshes: dict[str, TcMesh] = field(default_factory=dict)
    textures: dict[str, GLBTextureSource] = field(default_factory=dict)
    rigs: RigSources = field(default_factory=RigSources)
    # Material, sprite and include references can arrive after mesh discovery.
    variants: dict[str, list[tuple[Path, str]]] = field(default_factory=dict)

    def resolve_textures(
        self, requested: Collection[str], diagnostics: list[RuntimePackageExportDiagnostic],
    ) -> None:
        pending: dict[Path, dict[str, str]] = {}
        for uid in sorted(requested):
            providers = self.variants.pop(uid, ())
            if not providers:
                continue
            if len(providers) > 1:
                names = ", ".join(f"{p.relative_to(self.root).as_posix()}:{key}" for p, key in providers)
                diagnostics.append(RuntimePackageExportDiagnostic(
                    "error", f"textures/{uid}.texture.json", f"Duplicate GLB texture UUID '{uid}' in {names}",
                ))
                continue
            if uid not in self.textures:
                path, key = providers[0]
                pending.setdefault(path, {})[uid] = key
        for path, selected in pending.items():
            try:
                self.textures.update(_read_variants(self.root, path, selected))
            except Exception as exc:
                diagnostics.append(RuntimePackageExportDiagnostic(
                    "error", path.relative_to(self.root).as_posix(), f"Cannot export GLB textures: {exc}",
                ))


def _select_children(children: dict, requested: dict[str, str]) -> dict[str, str]:
    selected = {}
    for key, uid in children.items():
        if uid in requested:
            if uid in selected:
                raise ValueError(f"duplicate child UUID '{uid}'")
            selected[uid] = key
    return selected


def collect_glb_sources(
    project_root: Path, refs: RuntimeRefs, diagnostics: list[RuntimePackageExportDiagnostic],
) -> GLBSources:
    sources = GLBSources(project_root)
    for path in iter_project_asset_paths(project_root):
        if path.suffix.lower() != ".glb":
            continue
        sidecar = Path(f"{path}.meta")
        if not sidecar.is_file():
            continue
        try:
            spec = json.loads(sidecar.read_text(encoding="utf-8"))
            resources = spec.get("resources", {})
            children = resources.get("meshes", {})
            aliases = resources.get("mesh_aliases", {})
            by_uuid = {value: key for key, value in children.items()}
            selected = {
                uid: by_uuid[aliases.get(uid, uid)] for uid in refs.meshes if aliases.get(uid, uid) in by_uuid
            }
            clips = _select_children(resources.get("animations", {}), refs.animation_clips)
            skeletons = _select_children(resources.get("skeletons", {}), refs.skeletons)
            variants = resources.get("textures", {})
            if not isinstance(variants, dict) or not all(isinstance(uid, str) and uid for uid in variants.values()):
                raise ValueError("resources.textures must map variant keys to texture UUIDs")
        except (OSError, ValueError, TypeError, AttributeError) as exc:
            diagnostics.append(RuntimePackageExportDiagnostic(
                "warning", sidecar.relative_to(project_root).as_posix(), f"Invalid GLB metadata: {exc}",
            ))
            continue
        if spec.get("import_backend", "cgltf") != "cgltf":
            continue
        for key, uid in variants.items():
            sources.variants.setdefault(uid, []).append((path, key))
        if not (selected or clips or skeletons):
            continue
        try:
            from termin.glb.native import NativeGLBDocument

            document = NativeGLBDocument(path)
            if clips or skeletons:
                sources.rigs.collect(document, spec, clips, skeletons)
            if selected:
                _collect_meshes(project_root, document, spec, selected, sources)
        except Exception as exc:
            diagnostics.append(RuntimePackageExportDiagnostic(
                "error", path.relative_to(project_root).as_posix(), f"Cannot export GLB: {exc}",
            ))
    sources.resolve_textures(refs.textures, diagnostics)
    return sources


def _read_variants(root: Path, path: Path, selected: dict[str, str]) -> dict[str, GLBTextureSource]:
    from termin.glb.native import NativeGLBDocument
    from termin.glb_adapters.instantiator import package_texture_sampler

    document = NativeGLBDocument(path)
    keys = {}
    for uid, key in selected.items():
        index, encoding = key.split(":")
        index = int(index)
        if not 0 <= index < len(document.textures) or encoding not in ("srgb", "linear"):
            raise ValueError(f"Invalid texture variant '{key}' for UUID '{uid}'")
        keys[uid] = index, encoding
    indices = {index for index, _ in keys.values()}
    _validate_image_paths(root, document, indices)
    textures = {texture.index: texture for texture in document.build_texture_data(indices)}
    return {
        uid: _texture_source(textures[index], {**package_texture_sampler(textures[index]), "encoding": encoding})
        for uid, (index, encoding) in keys.items()
    }


def _texture_source(texture: GLBTcTexture, settings: dict) -> GLBTextureSource:
    path = texture.source_path
    if path is not None:
        name, suffix = path.stem, path.suffix.lower()
    else:
        name = texture.name
        suffix = {"image/png": ".png", "image/jpeg": ".jpg", "image/webp": ".webp"}.get(texture.mime_type)
        if suffix is None:
            raise ValueError(f"Unsupported embedded texture '{name}' of type '{texture.mime_type}'")
    return GLBTextureSource(name, suffix, texture.data, settings)


def _validate_image_paths(root: Path, document: NativeGLBDocument, indices: set[int] | None = None) -> None:
    for texture in document.textures:
        if indices is not None and texture.index not in indices:
            continue
        image = document.images[texture.image_index]
        if image.source_path is None:
            continue
        source = image.source_path.resolve()
        if not source.is_relative_to(root) or source.suffix.lower() not in SUPPORTED_TEXTURE_SUFFIXES:
            raise ValueError(f"image[{image.index}] '{image.uri}' must be a supported image inside the project")


def _collect_meshes(
    root: Path, document: NativeGLBDocument, spec: dict, selected: dict[str, str], sources: GLBSources,
) -> None:
    from termin.glb.loader import GLBSceneData
    from termin.glb_adapters.instantiator import package_texture_sources
    from termin.mesh import TcMesh, tc_mesh_is_loaded

    _validate_image_paths(root, document)
    scene = GLBSceneData()
    scene.materials, scene.textures = document.build_material_texture_data()
    variants = spec.get("resources", {}).get("textures", {})
    dependencies = {
        uid: _texture_source(texture, settings) for uid, texture, settings in package_texture_sources(scene, variants)
    }
    by_key = {key: index for index, key in enumerate(document.mesh_keys)}
    for uid, key in selected.items():
        if uid in sources.meshes:
            raise ValueError(f"duplicate mesh UUID '{uid}' for '{key}'")
        if key not in by_key:
            raise ValueError(f"missing mesh '{key}' for UUID '{uid}'")
        # A build from the editor must not overwrite live geometry. A fresh
        # process needs the canonical UUID for scene shader discovery.
        current = TcMesh.from_uuid(uid)
        target = str(uuid4()) if current.is_valid and tc_mesh_is_loaded(current) else uid
        sources.meshes[uid] = document.build_mesh(
            by_key[key], target, name=key, convert_to_z_up=spec.get("convert_to_z_up", True),
        )
    sources.textures.update(dependencies)
