"""Discover referenced GLB children in a clean build process."""

from __future__ import annotations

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
    from termin.glb.native import NativeGLBDocument
    from termin.mesh import TcMesh


@dataclass
class GLBSources:
    # Keep native resources alive through shader usage collection.
    meshes: dict[str, TcMesh] = field(default_factory=dict)
    textures: dict[str, GLBTextureSource] = field(default_factory=dict)
    rigs: RigSources = field(default_factory=RigSources)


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
    sources = GLBSources()
    if not (refs.meshes or refs.animation_clips or refs.skeletons):
        return sources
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
        except (OSError, ValueError, TypeError, AttributeError) as exc:
            diagnostics.append(RuntimePackageExportDiagnostic(
                "warning", sidecar.relative_to(project_root).as_posix(), f"Invalid GLB metadata: {exc}",
            ))
            continue
        if not (selected or clips or skeletons) or spec.get("import_backend", "cgltf") != "cgltf":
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
    return sources


def _collect_meshes(
    root: Path, document: NativeGLBDocument, spec: dict, selected: dict[str, str], sources: GLBSources,
) -> None:
    from termin.glb.loader import GLBSceneData
    from termin.glb_adapters.instantiator import package_texture_sources
    from termin.mesh import TcMesh, tc_mesh_is_loaded

    for texture in document.textures:
        image = document.images[texture.image_index]
        if image.source_path is None:
            continue
        source = image.source_path.resolve()
        if not source.is_relative_to(root) or source.suffix.lower() not in SUPPORTED_TEXTURE_SUFFIXES:
            raise ValueError(f"image[{image.index}] '{image.uri}' must be a supported image inside the project")

    scene = GLBSceneData()
    scene.materials, scene.textures = document.build_material_texture_data()
    variants = spec.get("resources", {}).get("textures", {})
    dependencies = {}
    for uid, texture, settings in package_texture_sources(scene, variants):
        path = texture.source_path
        if path is not None:
            name, suffix = path.stem, path.suffix.lower()
        else:
            name = texture.name
            suffix = {"image/png": ".png", "image/jpeg": ".jpg", "image/webp": ".webp"}.get(texture.mime_type)
            if suffix is None:
                raise ValueError(f"Unsupported embedded texture '{name}' of type '{texture.mime_type}'")
        dependencies[uid] = GLBTextureSource(name, suffix, texture.data, settings)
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
