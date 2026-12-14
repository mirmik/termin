"""Toolkit-neutral material inspector state and mutation orchestration."""

from __future__ import annotations

from dataclasses import dataclass
import logging
from typing import Any, Callable

from termin.editor_core.material_texture_sources import MaterialTextureSourceCatalog


_logger = logging.getLogger(__name__)

MaterialChangedHandler = Callable[[], None]


@dataclass(frozen=True)
class MaterialTextureValue:
    tag: str
    identifier: str
    default_kind: str = "white"
    expected_encoding: str = "linear"


@dataclass(frozen=True)
class MaterialPropertySnapshot:
    name: str
    label: str
    kind: str
    value: Any
    minimum: float | None = None
    maximum: float | None = None
    texture: MaterialTextureValue | None = None


@dataclass(frozen=True)
class MaterialInspectorSnapshot:
    has_material: bool
    name: str = ""
    uuid: str = ""
    shader_name: str = ""
    shader_choices: tuple[str, ...] = ()
    phase_count: int = 0
    properties: tuple[MaterialPropertySnapshot, ...] = ()
    message: str = "Material not found."


def material_vector(value: Any, size: int, *, color: bool = False) -> tuple[float, ...]:
    """Normalize shader vector values without depending on a widget toolkit."""
    if value is None:
        values = []
    else:
        try:
            values = [float(component) for component in value][:size]
        except (TypeError, ValueError) as error:
            _logger.error("Material vector value is not iterable: %r: %s", value, error)
            raise ValueError("material vector value is not iterable") from error
    fill = 1.0 if color and size == 4 and len(values) == 3 else 0.0
    values.extend(fill for _ in range(size - len(values)))
    if color:
        values = [max(0.0, min(1.0, component)) for component in values]
    return tuple(values)


def _typed_color(value: Any, kind: str, *, allow_components: bool) -> Any:
    """Validate/construct a color using the declared shader kind only."""
    from termin.geombase import LinearColor, SrgbColor

    expected = SrgbColor if kind == "SrgbColor" else LinearColor
    if isinstance(value, expected):
        return value
    if not allow_components:
        _logger.error("Material property of kind '%s' received %r", kind, value)
        raise ValueError(f"material property of kind '{kind}' expects {kind}")
    try:
        components = tuple(float(component) for component in value)
    except (TypeError, ValueError) as error:
        _logger.error("Default for material property kind '%s' is not numeric: %r: %s", kind, value, error)
        raise ValueError(f"default for '{kind}' must have four numeric components") from error
    if len(components) != 4:
        _logger.error("Default for material property kind '%s' has %d components", kind, len(components))
        raise ValueError(f"default for '{kind}' must have four numeric components")
    return expected(*components)


def material_from_inspect_value(value: Any):
    """Resolve the serialized projection returned by native inspect fields."""
    if value is None or not isinstance(value, dict):
        return value

    uuid = value.get("uuid")
    if not isinstance(uuid, str) or not uuid:
        _logger.error("Serialized material inspect value has no valid UUID: %r", value)
        return None

    from termin.materials import TcMaterial

    material = TcMaterial.from_uuid(uuid)
    if not material.is_valid:
        _logger.error("Serialized material inspect value references unknown UUID '%s'", uuid)
        return None
    return material


class MaterialInspectorController:
    """Own material discovery, edits, persistence and immutable UI snapshots."""

    def __init__(
        self,
        resource_manager,
        *,
        changed: MaterialChangedHandler | None = None,
        texture_sources: MaterialTextureSourceCatalog | None = None,
    ) -> None:
        self._resource_manager = resource_manager
        self._changed = changed
        self._texture_sources = texture_sources or MaterialTextureSourceCatalog(resource_manager)
        self._material = None
        self._snapshot = MaterialInspectorSnapshot(False)

    @property
    def material(self):
        return self._material

    @property
    def snapshot(self) -> MaterialInspectorSnapshot:
        return self._snapshot

    def set_changed_handler(self, handler: MaterialChangedHandler | None) -> None:
        self._changed = handler

    def set_texture_sources(self, sources: MaterialTextureSourceCatalog) -> None:
        self._texture_sources = sources

    def set_target(self, material) -> MaterialInspectorSnapshot:
        self._material = material_from_inspect_value(material)
        return self.refresh()

    def refresh(self) -> MaterialInspectorSnapshot:
        material = self._material.read() if self._material is not None else None
        if material is None:
            self._snapshot = MaterialInspectorSnapshot(False)
            return self._snapshot

        shader_choices = tuple(self._resource_manager.list_shader_names())
        program = self._resource_manager.get_shader(material.shader_name)
        if program is not None:
            program = program.pinned()
        properties: tuple[MaterialPropertySnapshot, ...] = ()
        message = ""
        if program is None or not program.phases:
            message = "Shader metadata unavailable."
        else:
            uniforms = material.uniforms
            textures = material.textures
            sources = material.texture_sources
            properties = tuple(
                self._property_snapshot(prop, uniforms, textures, sources)
                for prop in program.properties
            )
        self._snapshot = MaterialInspectorSnapshot(
            True,
            name=str(material.name or ""),
            uuid=str(material.uuid or ""),
            shader_name=str(material.shader_name or ""),
            shader_choices=shader_choices,
            phase_count=material.phase_count,
            properties=properties,
            message=message,
        )
        return self._snapshot

    def set_name(self, name: str) -> MaterialInspectorSnapshot:
        material = self._require_material()
        normalized = name.strip()
        if not normalized:
            _logger.error("Cannot assign an empty material name")
            raise ValueError("material name cannot be empty")
        if material.name != normalized:
            material.name = normalized
            self._commit_change()
        return self.refresh()

    def set_shader(self, shader_name: str) -> MaterialInspectorSnapshot:
        material = self._require_material()
        if not shader_name or shader_name == material.shader_name:
            return self.refresh()
        program = self._resource_manager.get_shader(shader_name)
        if program is None:
            _logger.error("Cannot apply unknown material shader '%s'", shader_name)
            raise ValueError(f"unknown material shader '{shader_name}'")
        from termin.default_assets.render.shader_asset import update_material_shader

        shader_asset = self._resource_manager.get_shader_asset(shader_name)
        shader_uuid = "" if shader_asset is None else shader_asset.uuid
        update_material_shader(material, program, shader_name, shader_uuid)
        self._commit_change()
        return self.refresh()

    def set_property(self, name: str, value: Any) -> MaterialInspectorSnapshot:
        prop = self._property(name)
        kind = prop["property_type"]
        if kind == "Bool":
            converted = bool(value)
        elif kind == "Int":
            converted = int(value)
        elif kind == "Float":
            converted = float(value)
        elif kind == "Vec2":
            from termin.geombase import Vec2

            converted = Vec2(*material_vector(value, 2))
        elif kind in ("Vec3", "Vec4"):
            from termin.geombase import Vec3, Vec4

            size = 3 if kind == "Vec3" else 4
            if kind == "Vec4" and not isinstance(value, Vec4):
                _logger.error("Material property '%s' expects Vec4, got %r", name, value)
                raise ValueError(f"material property '{name}' expects Vec4")
            components = material_vector(value, size)
            converted = Vec3(*components) if size == 3 else Vec4(*components)
        elif kind in ("SrgbColor", "LinearColor"):
            converted = _typed_color(value, kind, allow_components=False)
        else:
            _logger.error("Material property '%s' has unsupported scalar kind '%s'", name, kind)
            raise ValueError(f"unsupported material property kind '{kind}'")
        material = self._require_material()
        material.set_params({name: converted})
        self._commit_change()
        return self.refresh()

    def set_texture(
        self,
        name: str,
        tag: str,
        source_identifier: str = "",
        *,
        default_kind: str = "white",
    ) -> MaterialInspectorSnapshot:
        material = self._require_material()
        prop = self._property(name)
        expected_encoding = prop.get("expected_encoding")
        if expected_encoding not in (None, "srgb", "linear"):
            _logger.error(
                "Material texture property '%s' has invalid encoding contract '%s'",
                name,
                expected_encoding,
            )
            raise ValueError(f"texture property '{name}' has invalid encoding contract")
        if default_kind == "normal" and expected_encoding == "srgb":
            _logger.error("Material texture property '%s' cannot use an sRGB normal default", name)
            raise ValueError(f"texture property '{name}' cannot use normal default")
        texture = self._resolve_texture(
            tag,
            source_identifier,
            default_kind,
            expected_encoding or "linear",
        )
        if texture is None or not texture.is_valid:
            _logger.error(
                "Cannot resolve valid material texture '%s' (%s:%s)",
                name,
                tag,
                source_identifier,
            )
            raise ValueError(f"invalid texture for material property '{name}'")
        if tag in ("rt_color", "rt_depth"):
            applied = material.set_texture(
                name,
                texture,
                render_target=source_identifier,
                channel="depth" if tag == "rt_depth" else "color",
            )
        else:
            applied = material.set_texture(name, texture)
        if applied <= 0:
            _logger.error("Material texture property '%s' was not applied to any phase", name)
            raise ValueError(f"texture property '{name}' was not applied")
        self._commit_change()
        return self.refresh()

    def _property_snapshot(self, prop, uniforms, textures, sources) -> MaterialPropertySnapshot:
        name = str(prop["name"])
        kind = str(prop["property_type"])
        label = str(prop["label"] or name)
        if kind in ("Texture", "Texture2D"):
            default = prop.get("default")
            default_kind = default if default in ("white", "normal") else "white"
            expected_encoding = str(prop.get("expected_encoding") or "")
            texture = self._texture_value(name, default_kind, expected_encoding, textures, sources)
            return MaterialPropertySnapshot(name, label, kind, None, texture=texture)
        has_uniform = name in uniforms
        value = uniforms[name] if has_uniform else prop.get("default")
        if kind in ("Vec2", "Vec3", "Vec4"):
            if kind == "Vec4":
                from termin.geombase import Vec4

                if has_uniform and not isinstance(value, Vec4):
                    _logger.error("Material property '%s' expects stored Vec4, got %r", name, value)
                    raise ValueError(f"material property '{name}' expects stored Vec4")
            size = {"Vec2": 2, "Vec3": 3, "Vec4": 4}[kind]
            value = material_vector(value, size)
            if kind == "Vec4":
                value = Vec4(*value)
        elif kind in ("SrgbColor", "LinearColor"):
            value = _typed_color(value, kind, allow_components=not has_uniform)
        return MaterialPropertySnapshot(
            name,
            label,
            kind,
            value,
            minimum=None if prop["range_min"] is None else float(prop["range_min"]),
            maximum=None if prop["range_max"] is None else float(prop["range_max"]),
        )

    def _texture_value(
        self,
        name: str,
        default_kind: str,
        expected_encoding: str,
        textures,
        sources,
    ) -> MaterialTextureValue:
        reference = sources.get(name)
        if reference is not None:
            return MaterialTextureValue(
                f"rt_{reference['channel']}",
                reference["target"],
                default_kind,
                expected_encoding,
            )
        texture = textures.get(name)
        if texture is None or not texture.is_valid:
            return MaterialTextureValue(
                "default", "", default_kind, expected_encoding
            )
        texture_uuid = str(texture.uuid or "")
        asset = (
            self._resource_manager.get_texture_asset_by_uuid(texture_uuid)
            if texture_uuid
            else None
        )
        if (
            asset is not None and not texture.is_builtin
            and asset.cached_data is not None and texture._same_record(asset.cached_data)
        ):
            return MaterialTextureValue(
                "file", asset.uuid, default_kind, expected_encoding
            )
        from termin.default_assets.render.material_asset import _classify_render_target_texture

        reference = _classify_render_target_texture(texture, self._texture_sources.live_render_targets())
        if reference is not None:
            return MaterialTextureValue(
                f"rt_{reference['channel']}",
                reference["target"],
                default_kind,
                expected_encoding,
            )
        return MaterialTextureValue(
            "default", "", default_kind, expected_encoding
        )

    def _resolve_texture(
        self,
        tag: str,
        name: str,
        default_kind: str,
        expected_encoding: str,
    ):
        if tag in ("rt_color", "rt_depth"):
            if not name or not self._texture_sources.has_render_target(name):
                _logger.error("Unknown material render target in the current scene: %s", name)
                raise ValueError(f"unknown render target '{name}'")
            # Match material import. Store a symbolic source with the slot's
            # default texture. Each render context resolves its own attachment.
            tag = "default"
        if tag == "default" or not name:
            from termin.render.texture_handle import (
                get_normal_texture_handle,
                get_white_texture_handle,
            )

            return (
                get_normal_texture_handle()
                if default_kind == "normal"
                else get_white_texture_handle(expected_encoding)
            )
        if tag == "file":
            return self._resource_manager.get_handle_by_uuid("texture", name)
        _logger.error("Unknown or unavailable material texture source '%s'", tag)
        raise ValueError(f"unknown material texture source '{tag}'")

    def _property(self, name: str):
        material = self._require_material()
        program = self._resource_manager.get_shader(material.shader_name)
        if program is not None:
            for prop in program.properties:
                if prop["name"] == name:
                    return prop
        _logger.error("Cannot edit unknown material property '%s'", name)
        raise KeyError(name)

    def _require_material(self):
        if self._material is None:
            _logger.error("Material inspector has no target")
            raise RuntimeError("material inspector has no target")
        return self._material

    def _commit_change(self) -> None:
        self._save_material_asset()
        if self._changed is not None:
            self._changed()

    def _save_material_asset(self) -> None:
        material = self._require_material()
        material_uuid = str(material.uuid or "")
        asset = (
            self._resource_manager.get_material_asset_by_uuid(material_uuid)
            if material_uuid
            else None
        )
        if asset is None:
            _logger.warning(
                "Material changes are runtime-only: material '%s' (%s) has no registered asset",
                material.name,
                material_uuid or "no UUID",
            )
            return
        if not asset.save_to_file(render_targets=self._texture_sources.live_render_targets()):
            _logger.error("Failed to save material asset '%s'", asset.name)
            raise RuntimeError(f"failed to save material asset '{asset.name}'")


__all__ = [
    "MaterialInspectorController",
    "MaterialInspectorSnapshot",
    "MaterialPropertySnapshot",
    "MaterialTextureValue",
    "material_from_inspect_value",
    "material_vector",
]
