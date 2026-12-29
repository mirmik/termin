"""Toolkit-neutral models for texture, mesh and GLB asset inspectors."""

from __future__ import annotations

from dataclasses import dataclass, field, replace
import logging
import os
from pathlib import Path
from typing import Any, Callable


_logger = logging.getLogger(__name__)
ChangedHandler = Callable[[], None]


def _asset_for_file(manager, kind: str, file_path: str):
    """File registration uses the stem as a non-unique display name."""
    source = os.path.abspath(file_path)
    for asset in manager.find_runtime_assets_by_name(kind, Path(file_path).stem):
        if asset.source_path is not None and os.path.abspath(asset.source_path) == source:
            return asset
    return None


def format_file_size(size: int) -> str:
    if size < 1024:
        return f"{size} B"
    if size < 1024 * 1024:
        return f"{size / 1024.0:.1f} KB"
    return f"{size / (1024.0 * 1024.0):.2f} MB"


@dataclass(frozen=True)
class TextureInspectorSnapshot:
    available: bool
    name: str = ""
    uuid: str = ""
    resolution: str = "—"
    channels: str = "—"
    file_size: str = "—"
    path: str = ""
    encoding: str = "srgb"
    flip_x: bool = False
    flip_y: bool = True
    transpose: bool = False
    preview_pixels: Any = field(default=None, compare=False, repr=False)
    error: str = ""
    message: str = "No texture selected."


def prepare_texture_preview_pixels(pixels: Any, encoding: str) -> Any:
    """Return SDR preview pixels without changing the texture's stored values."""
    if pixels is None or encoding == "srgb":
        return pixels
    if encoding != "linear":
        raise ValueError(f"unsupported texture preview encoding: {encoding}")

    import numpy as np

    source = np.asarray(pixels)
    if source.ndim != 3 or source.shape[2] not in (3, 4):
        raise ValueError("texture preview requires an H×W RGB or RGBA array")

    if source.dtype.kind == "f":
        linear = np.clip(source.astype(np.float32, copy=False), 0.0, 1.0)
        converted = linear.copy()
        rgb = linear[:, :, :3]
        converted[:, :, :3] = np.where(
            rgb <= 0.0031308,
            rgb * 12.92,
            1.055 * np.power(rgb, 1.0 / 2.4) - 0.055,
        )
        return converted

    if source.dtype.kind not in ("u", "i"):
        raise ValueError("texture preview pixels must be integer or floating point")
    maximum = float(np.iinfo(source.dtype).max)
    linear_rgb = np.clip(source[:, :, :3].astype(np.float32) / maximum, 0.0, 1.0)
    srgb_rgb = np.where(
        linear_rgb <= 0.0031308,
        linear_rgb * 12.92,
        1.055 * np.power(linear_rgb, 1.0 / 2.4) - 0.055,
    )
    converted = source.copy()
    converted[:, :, :3] = np.rint(srgb_rgb * maximum).astype(source.dtype)
    return converted


class TextureInspectorController:
    def __init__(self, resource_manager, *, changed: ChangedHandler | None = None) -> None:
        self._resource_manager = resource_manager
        self._changed = changed
        self._snapshot = TextureInspectorSnapshot(False)

    @property
    def snapshot(self) -> TextureInspectorSnapshot:
        return self._snapshot

    def set_target(
        self,
        texture,
        *,
        name: str = "",
        file_path: str | None = None,
    ) -> TextureInspectorSnapshot:
        from termin.render.texture import Texture

        if file_path:
            name = Path(file_path).stem
            asset = _asset_for_file(self._resource_manager, "texture", file_path)
            if asset is not None:
                texture = Texture.from_asset(asset)
            else:
                try:
                    texture = Texture.from_file(file_path)
                except Exception as exc:
                    _logger.error("Texture inspector failed to load '%s': %s", file_path, exc)
                    texture = None
        if texture is None:
            self._snapshot = TextureInspectorSnapshot(
                False,
                name=name,
                path=file_path or "",
                message=f"Texture is not loaded: {file_path}" if file_path else "No texture selected.",
            )
            return self._snapshot

        from termin.graphics import TcTexture, TextureEncoding

        asset = texture.asset if isinstance(texture, Texture) else None
        if asset is None and name:
            asset = self._resource_manager.get_texture_asset(name)
        source = str(asset.source_path) if asset is not None and asset.source_path is not None else ""
        flip_x = bool(asset.flip_x) if asset is not None else False
        flip_y = bool(asset.flip_y) if asset is not None else True
        transpose = bool(asset.transpose) if asset is not None else False
        encoding = str(asset.encoding) if asset is not None else "srgb"
        width = height = channels = 0
        pixels = None
        if isinstance(texture, Texture):
            source = source or str(texture.source_path or "")
            # A lazy Texture may still point at an empty native declaration.
            texture = asset.texture_data if asset is not None else texture.texture_data
        if isinstance(texture, TcTexture):
            texture = texture.pinned()
            width, height, channels = texture.width, texture.height, texture.channels
            pixels = texture.data
            source = source or str(texture.source_path or "")
            if texture.is_valid:
                flip_x, flip_y, transpose = texture.flip_x, texture.flip_y, texture.transpose
                encoding = (
                    "srgb"
                    if texture.encoding == TextureEncoding.SRGB
                    else "linear"
                )
        if pixels is not None and len(pixels.shape) == 3:
            channels = int(pixels.shape[2])
        if asset is None and source:
            from termin.default_assets.render.texture_spec import TextureSpec

            spec = TextureSpec.for_texture_file(source)
            flip_x, flip_y, transpose = spec.flip_x, spec.flip_y, spec.transpose
            encoding = spec.encoding
        self._snapshot = TextureInspectorSnapshot(
            True,
            name=name,
            uuid=str(asset.uuid) if asset is not None else "",
            resolution=f"{width} × {height}" if width > 0 and height > 0 else "—",
            channels=str(channels) if channels > 0 else "—",
            file_size=format_file_size(os.path.getsize(source)) if source and os.path.exists(source) else "—",
            path=source,
            encoding=encoding,
            flip_x=bool(flip_x),
            flip_y=bool(flip_y),
            transpose=bool(transpose),
            preview_pixels=prepare_texture_preview_pixels(pixels, encoding),
            message="",
        )
        return self._snapshot

    def save_import_settings(
        self,
        *,
        encoding: str,
        flip_x: bool,
        flip_y: bool,
        transpose: bool,
    ) -> TextureInspectorSnapshot:
        if not self._snapshot.path:
            raise ValueError("texture import settings require a source path")
        from termin.default_assets.render.texture_spec import (
            TextureSpec,
            validate_texture_encoding,
        )

        encoding = validate_texture_encoding(encoding)
        previous_spec = TextureSpec.for_texture_file(self._snapshot.path)
        updated_spec = replace(
            previous_spec,
            encoding=encoding,
            flip_x=flip_x,
            flip_y=flip_y,
            transpose=transpose,
        )
        reload_committed = False
        try:
            updated_spec.save_for_texture(self._snapshot.path)
            self._reload_texture()
            reload_committed = True
            from termin.render.texture import Texture

            refreshed = self._resource_manager.get_texture_asset_by_uuid(self._snapshot.uuid)
            if refreshed is None:
                raise RuntimeError(
                    f"reimported texture '{self._snapshot.uuid}' is not registered"
                )
            self.set_target(Texture.from_asset(refreshed), name=self._snapshot.name)
        except Exception as exc:
            _logger.exception(
                "Texture inspector failed to save/reimport '%s'",
                self._snapshot.path,
            )
            try:
                previous_spec.save_for_texture(self._snapshot.path)
                if reload_committed:
                    self._reload_texture()
            except Exception:
                _logger.exception(
                    "Texture inspector failed to restore texture state for '%s'",
                    self._snapshot.path,
                )
            self._snapshot = replace(
                self._snapshot,
                error=f"Failed to reimport texture: {exc}",
            )
        if self._changed is not None:
            self._changed()
        return self._snapshot

    def _reload_texture(self) -> None:
        plugin = self._resource_manager.asset_type_plugins.get_import("texture")
        if plugin is None:
            raise RuntimeError("texture import plugin is not registered")
        result = plugin.preload(self._snapshot.path)
        if result is None:
            raise RuntimeError("texture import plugin rejected the source file")
        if self._snapshot.uuid and result.uuid != self._snapshot.uuid:
            raise RuntimeError(
                f"texture UUID changed during reimport: "
                f"{self._snapshot.uuid} -> {result.uuid or '<missing>'}"
            )
        if not self._resource_manager.reload_file(result):
            raise RuntimeError("texture runtime recreation failed")


@dataclass(frozen=True)
class MeshInspectorSnapshot:
    available: bool
    name: str = ""
    uuid: str = ""
    vertices: str = "—"
    triangles: str = "—"
    file_size: str = "—"
    path: str = ""
    scale: float = 1.0
    axis_x: str = "x"
    axis_y: str = "y"
    axis_z: str = "z"
    flip_uv_v: bool = False
    message: str = "No mesh selected."


class MeshInspectorController:
    AXIS_CHOICES = ("x", "y", "z", "-x", "-y", "-z")

    def __init__(self, resource_manager, *, changed: ChangedHandler | None = None) -> None:
        self._resource_manager = resource_manager
        self._changed = changed
        self._snapshot = MeshInspectorSnapshot(False)

    @property
    def snapshot(self) -> MeshInspectorSnapshot:
        return self._snapshot

    def set_target(self, mesh_asset, *, name: str = "", file_path: str | None = None) -> MeshInspectorSnapshot:
        if file_path:
            name = Path(file_path).stem
            mesh_asset = _asset_for_file(self._resource_manager, "mesh", file_path)
        if mesh_asset is None:
            self._snapshot = MeshInspectorSnapshot(
                False,
                name=name,
                path=file_path or "",
                message=f"Mesh is not loaded: {file_path}" if file_path else "No mesh selected.",
            )
            return self._snapshot
        from termin.default_assets.mesh.mesh_spec import MeshSpec

        source = str(mesh_asset.source_path) if mesh_asset.source_path is not None else ""
        spec = MeshSpec.for_mesh_file(source) if source else MeshSpec()
        self._snapshot = MeshInspectorSnapshot(
            True,
            name=name or str(mesh_asset.name or ""),
            uuid=str(mesh_asset.uuid or ""),
            vertices=f"{mesh_asset.get_vertex_count():,}",
            triangles=f"{mesh_asset.get_triangle_count():,}",
            file_size=format_file_size(os.path.getsize(source)) if source and os.path.exists(source) else "—",
            path=source,
            scale=float(spec.scale),
            axis_x=spec.axis_x,
            axis_y=spec.axis_y,
            axis_z=spec.axis_z,
            flip_uv_v=bool(spec.flip_uv_v),
            message="",
        )
        return self._snapshot

    def save_import_settings(
        self,
        *,
        scale: float,
        axis_x: str,
        axis_y: str,
        axis_z: str,
        flip_uv_v: bool,
    ) -> MeshInspectorSnapshot:
        if not self._snapshot.path:
            raise ValueError("mesh import settings require a source path")
        if any(axis not in self.AXIS_CHOICES for axis in (axis_x, axis_y, axis_z)):
            raise ValueError("invalid mesh import axis")
        from termin.default_assets.mesh.mesh_spec import MeshSpec

        MeshSpec(
            scale=float(scale),
            axis_x=axis_x,
            axis_y=axis_y,
            axis_z=axis_z,
            flip_uv_v=bool(flip_uv_v),
        ).save_for_mesh(self._snapshot.path)
        self._snapshot = replace(
            self._snapshot,
            scale=float(scale),
            axis_x=axis_x,
            axis_y=axis_y,
            axis_z=axis_z,
            flip_uv_v=bool(flip_uv_v),
        )
        if self._changed is not None:
            self._changed()
        return self._snapshot


@dataclass(frozen=True)
class GlbInspectorSnapshot:
    available: bool
    name: str = ""
    file_size: str = "—"
    path: str = ""
    meshes: str = "—"
    textures: str = "—"
    animations: str = "—"
    convert_to_z_up: bool = True
    normalize_scale: bool = False
    blender_z_up_fix: bool = False
    message: str = "No GLB selected."


class GlbInspectorController:
    def __init__(self, *, changed: ChangedHandler | None = None) -> None:
        self._changed = changed
        self._snapshot = GlbInspectorSnapshot(False)

    @property
    def snapshot(self) -> GlbInspectorSnapshot:
        return self._snapshot

    def set_target(self, glb_asset, *, name: str = "", file_path: str | None = None) -> GlbInspectorSnapshot:
        source = file_path or (
            str(glb_asset.source_path)
            if glb_asset is not None and glb_asset.source_path is not None
            else ""
        )
        if not source:
            self._snapshot = GlbInspectorSnapshot(False)
            return self._snapshot
        meshes = textures = animations = "—"
        try:
            from termin.glb.loader import load_glb_file

            data = load_glb_file(source)
            meshes, textures, animations = str(len(data.meshes)), str(len(data.textures)), str(len(data.animations))
        except Exception as exc:
            _logger.error("GLB inspector failed to load '%s': %s", source, exc)
        from termin.editor_core.project_file_watcher import FilePreLoader

        spec = FilePreLoader.read_spec_file(source) or {}
        self._snapshot = GlbInspectorSnapshot(
            True,
            name=name or Path(source).stem,
            file_size=format_file_size(os.path.getsize(source)) if os.path.exists(source) else "—",
            path=source,
            meshes=meshes,
            textures=textures,
            animations=animations,
            convert_to_z_up=bool(spec.get("convert_to_z_up", True)),
            normalize_scale=bool(spec.get("normalize_scale", False)),
            blender_z_up_fix=bool(spec.get("blender_z_up_fix", False)),
            message="",
        )
        return self._snapshot

    def save_import_settings(
        self,
        *,
        convert_to_z_up: bool,
        normalize_scale: bool,
        blender_z_up_fix: bool,
    ) -> GlbInspectorSnapshot:
        if not self._snapshot.path:
            raise ValueError("GLB import settings require a source path")
        from termin.editor_core.project_file_watcher import FilePreLoader

        spec = FilePreLoader.read_spec_file(self._snapshot.path) or {}
        spec.update(
            convert_to_z_up=bool(convert_to_z_up),
            normalize_scale=bool(normalize_scale),
            blender_z_up_fix=bool(blender_z_up_fix),
        )
        if not FilePreLoader.write_spec_file(self._snapshot.path, spec):
            raise OSError(f"failed to save GLB import settings for {self._snapshot.path}")
        self._snapshot = replace(
            self._snapshot,
            convert_to_z_up=bool(convert_to_z_up),
            normalize_scale=bool(normalize_scale),
            blender_z_up_fix=bool(blender_z_up_fix),
        )
        if self._changed is not None:
            self._changed()
        return self._snapshot


__all__ = [
    "GlbInspectorController",
    "GlbInspectorSnapshot",
    "MeshInspectorController",
    "MeshInspectorSnapshot",
    "TextureInspectorController",
    "TextureInspectorSnapshot",
    "format_file_size",
    "prepare_texture_preview_pixels",
]
