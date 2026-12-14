"""UI-neutral material texture source discovery and render-target resolution."""

from __future__ import annotations

from dataclasses import dataclass
import logging
from typing import Any, Callable


_logger = logging.getLogger(__name__)
SceneGetter = Callable[[], Any]


@dataclass(frozen=True)
class MaterialTextureSource:
    label: str
    tag: str
    identifier: str


class MaterialTextureSourceCatalog:
    def __init__(
        self,
        resource_manager,
        *,
        scene_getter: SceneGetter | None = None,
        topology=None,
    ) -> None:
        self._resource_manager = resource_manager
        self._scene_getter = scene_getter
        self._topology = topology

    def _targets(self) -> dict[str, Any]:
        """One scene per lookup. A configured target may not be attached yet."""
        scene = self._scene_getter() if self._scene_getter is not None else None
        if scene is None or not scene.is_alive():
            return {}
        from termin.render import scene_render_mount

        targets = {
            config.name: None
            for config in scene_render_mount(scene).render_target_configs
            if config.kind == "texture_2d" and config.name
        }
        if self._topology is None:
            return targets
        ambiguous = set()
        for handle in self._topology.render_targets(scene):
            if not handle.alive or handle.kind != "texture_2d" or not handle.name:
                continue
            if targets.get(handle.name) is not None:
                ambiguous.add(handle.name)
            targets[handle.name] = handle
        for name in ambiguous:
            _logger.error("Ambiguous material render target in the current scene: %s", name)
            del targets[name]
        return targets

    def has_render_target(self, name: str) -> bool:
        return name in self._targets()

    def live_render_targets(self) -> tuple[Any, ...]:
        return tuple(handle for handle in self._targets().values() if handle is not None)

    def choices(
        self,
        default_kind: str = "white",
        expected_encoding: str | None = None,
    ) -> tuple[MaterialTextureSource, ...]:
        # Encoding is a diagnostic material-slot contract, not a source filter:
        # mismatched textures remain selectable and the material API warns when
        # binding them.
        entries = [MaterialTextureSource(f"Default ({default_kind})", "default", "")]
        entries.extend(self._render_target_sources())
        texture_assets = tuple(self._resource_manager.iter_runtime_assets("texture"))
        name_counts: dict[str, int] = {}
        for asset in texture_assets:
            name_counts[asset.name] = name_counts.get(asset.name, 0) + 1
        entries.extend(
            MaterialTextureSource(
                (
                    asset.name
                    if name_counts[asset.name] == 1
                    else f"{asset.name} [{asset.uuid[:8]}]"
                ),
                "file",
                asset.uuid,
            )
            for asset in texture_assets
            if asset.name not in (
                "__white_1x1__",
                "__white_srgb_1x1__",
                "__normal_1x1__",
            )
        )
        result = []
        seen = set()
        for entry in entries:
            identity = (entry.tag, entry.identifier)
            if identity in seen:
                continue
            seen.add(identity)
            result.append(entry)
        return tuple(result)

    def resolve_render_target(self, name: str, channel: str):
        if channel not in ("color", "depth"):
            raise ValueError(f"unknown render target channel '{channel}'")
        handle = self._targets().get(name)
        if handle is None:
            return None
        # A preview must not allocate attachments, wake a scene or capture
        # another scene's same-named output when the current one is detached.
        return handle.depth_texture if channel == "depth" else handle.color_texture

    def preview_pixels(
        self,
        tag: str,
        name: str,
        default_kind: str,
        expected_encoding: str = "linear",
    ):
        """Return CPU pixels for a texture-source thumbnail, when available."""

        try:
            from termin.editor_core.resource_inspector_models import (
                prepare_texture_preview_pixels,
            )

            if tag == "default":
                from termin.render.texture import get_normal_texture, get_white_texture

                texture = (
                    get_normal_texture()
                    if default_kind == "normal"
                    else get_white_texture(expected_encoding)
                )
                encoding = "linear" if default_kind == "normal" else expected_encoding
                return prepare_texture_preview_pixels(texture._image_data, encoding)
            if tag == "file":
                asset = self._resource_manager.get_texture_asset_by_uuid(name)
                if asset is None:
                    _logger.error(
                        "Material texture preview has no asset for UUID: %s",
                        name,
                    )
                    return None
                texture = asset.texture_data
            elif tag in ("rt_color", "rt_depth"):
                texture = self.resolve_render_target(
                    name,
                    "depth" if tag == "rt_depth" else "color",
                )
            else:
                return None
            if texture is None:
                return None
            from termin.graphics import TextureEncoding

            texture = texture.pinned()
            encoding = "srgb" if texture.encoding == TextureEncoding.SRGB else "linear"
            return prepare_texture_preview_pixels(texture.data, encoding)
        except Exception:
            _logger.exception("Failed to resolve material texture preview: %s/%s", tag, name)
        return None

    def _render_target_sources(self) -> list[MaterialTextureSource]:
        entries = []
        for name in sorted(self._targets()):
            entries.append(MaterialTextureSource(f"{name} (Color)", "rt_color", name))
            entries.append(MaterialTextureSource(f"{name} (Depth)", "rt_depth", name))
        return entries


__all__ = [
    "MaterialTextureSource",
    "MaterialTextureSourceCatalog",
]
