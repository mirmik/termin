"""Shader import boundary and canonical program ownership."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from threading import RLock
from typing import TYPE_CHECKING

from termin.base import log
from termin.graphics import TcShaderProgram
from termin.default_assets.render import resource_loading
from termin.default_assets.render.catalog_asset import CatalogRenderAsset

if TYPE_CHECKING:
    from termin.materials import ShaderMultyPhaseProgramm


def make_phase_uuid(shader_uuid: str, phase_mark: str) -> str:
    """Return the canonical phase UUID derived by the native program registry."""
    return TcShaderProgram.make_phase_uuid(shader_uuid, phase_mark)


def _feature_flags(features: list[str]) -> int:
    result = 0
    for feature in features:
        if feature == "lighting_ubo":
            result |= 1
    return result


def _property_descriptor(prop) -> dict:
    default = prop.default
    if prop.property_type in ("SrgbColor", "LinearColor") and default is not None:
        from termin.geombase import LinearColor, SrgbColor

        if len(default) != 4:
            raise ValueError(
                f"Shader property '{prop.name}' ({prop.property_type}) requires exactly 4 default components"
            )
        color_type = SrgbColor if prop.property_type == "SrgbColor" else LinearColor
        default = color_type(*default)
    return {
        "name": prop.name,
        "property_type": prop.property_type,
        "expected_encoding": prop.expected_encoding,
        "label": prop.label or "",
        "default": default,
        "range_min": prop.range_min,
        "range_max": prop.range_max,
    }


def _phase_descriptor(phase) -> dict:
    from termin.materials._materials_native import _parsed_phase_options

    def option(mark, priority, state):
        return {
            "phase_mark": mark,
            "priority": priority,
            "state": {
                "polygon_mode": state.polygon_mode,
                "cull": bool(state.cull),
                "depth_test": bool(state.depth_test),
                "depth_write": bool(state.depth_write),
                "blend": bool(state.blend),
                "blend_src": state.blend_src,
                "blend_dst": state.blend_dst,
                "depth_func": state.depth_func,
            },
        }

    primary, *alternatives = _parsed_phase_options(phase)
    return {**option(*primary), "alternatives": [option(*item) for item in alternatives]}


def update_material_shader(
    material, program, shader_name: str, shader_uuid: str, *, expected_version: int | None = None,
) -> None:
    """Rebuild a material from a canonical shader program."""
    from termin.default_assets.render.material_asset import (
        _canonical_texture_properties,
        _material_publication,
    )
    from termin_assets import get_resource_manager

    current = material.read()
    if current is None:
        raise RuntimeError("Cannot update a material without loaded content")
    if expected_version is not None and current.version != expected_version:
        raise RuntimeError("Material changed before shader update")
    program = program.pinned()
    canonical_phases = program.phases
    if not canonical_phases:
        raise ValueError("Program has no phases")

    old_uniforms = current.uniforms
    builtin_defaults = {
        "__white_1x1__",
        "__white_srgb_1x1__",
        "__normal_1x1__",
    }
    old_textures = {
        name: texture
        for name, texture in current.textures.items()
        if texture is not None
        and texture.is_valid
        and texture.name not in builtin_defaults
    }
    properties = program.properties

    rm = get_resource_manager()
    if rm is None:
        log.error("[update_material_shader] Resource manager is not configured")
        raise RuntimeError("Resource manager is not configured")

    if not program.is_valid or (shader_uuid and program.uuid != shader_uuid):
        log.error(f"[update_material_shader] Invalid shader program: {shader_uuid}")
        raise RuntimeError(f"Invalid shader program: {shader_uuid}")

    slots = _canonical_texture_properties(properties)
    phase_marks = []
    if current.shader_program_uuid == program.uuid:
        previous = {
            phase.available_marks[0]: phase.phase_mark
            for phase in current.phases if phase.available_marks
        }
        for phase in canonical_phases:
            mark = previous.get(phase["phase_mark"])
            allowed = {item["phase_mark"] for item in phase["alternatives"]}
            phase_marks.append(mark if mark in allowed else "")

    publish = _material_publication(
        material, current.version, current.name, current.source_path,
        shader_name or program.name, program, phase_marks, old_uniforms,
        {key: value for key, value in old_textures.items() if key in slots},
        {key: ref for key, ref in current.texture_sources.items() if key in slots},
    )
    publish()


class ShaderAsset(CatalogRenderAsset["TcShaderProgram"]):
    """Catalog/import record strongly owning one canonical shader program."""

    _uses_binary = False

    def __init__(
        self,
        program: "ShaderMultyPhaseProgramm | None" = None,
        name: str = "shader",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ):
        super().__init__(data=None, name=name, source_path=source_path, uuid=uuid)
        self._publication_lock = RLock()
        self._declare_program()

        if program is not None and not self.publish_import_ir(program):
            raise RuntimeError(f"failed to publish shader program '{self._name}'")

    def _declare_program(self) -> TcShaderProgram:
        with self._publication_lock:
            if self._unpublished:
                raise RuntimeError(f"Cannot redeclare an unpublished shader '{self.uuid}'")
            if self._data is None:
                program = TcShaderProgram.declare(self.uuid, self._name)
                if not program.is_valid:
                    raise RuntimeError(f"failed to declare canonical shader program '{self._name}'")
                self._data = program
                self._loaded = program.is_loaded
            if self._data.uuid != self.uuid:
                raise RuntimeError(f"Cannot change shader UUID from '{self._data.uuid}' to '{self.uuid}'")
            return self._data

    def unpublish(self) -> None:
        """Release UUID membership while existing program readers keep their generation."""
        with self._publication_lock:
            self._unpublished = True
            program = self._data
            if program is not None and program.is_valid and not program._unpublish():
                log.warn(f"[ShaderAsset] Already unpublished shader '{self.uuid}'")
            self.unload()

    @property
    def program(self) -> "TcShaderProgram | None":
        """Canonical program handle; parsed source is never retained by the asset."""
        return self.data

    @property
    def canonical_resource(self) -> "TcShaderProgram | None":
        return self.program

    def parse_import_ir(self, content: str) -> "ShaderMultyPhaseProgramm | None":
        """Parse a temporary source-domain object without retaining it."""
        from termin.materials import parse_shader_text

        try:
            candidate = parse_shader_text(content)
        except Exception:
            log.error(f"[ShaderAsset] Failed to parse shader '{self._name}'", exc_info=True)
            return None
        if not candidate.phases:
            log.error(f"[ShaderAsset] Shader '{self._name}' has no phases")
            return None
        for phase in candidate.phases:
            if "vertex" not in phase.stages or "fragment" not in phase.stages:
                log.error(
                    f"[ShaderAsset] Phase '{phase.phase_mark}' in '{self._name}' "
                    "has no complete vertex/fragment stage pair"
                )
                return None
        return candidate

    def publish_import_ir(
        self, candidate: "ShaderMultyPhaseProgramm", *, expected_version: int | None = None,
    ) -> bool:
        """Publish a complete parsed candidate into the stable native identity."""
        from termin.materials import configure_shader_from_parsed

        try:
            program = self._declare_program()
            if expected_version is None:
                expected_version = program.version
            draft = program._begin_payload(
                name=candidate.program or self._name,
                source_path=str(self._source_path) if self._source_path else candidate.source_path,
                language=candidate.language,
                features=_feature_flags(candidate.features),
                properties=[_property_descriptor(prop) for prop in candidate.material_properties],
                phases=[_phase_descriptor(phase) for phase in candidate.phases],
                expected_version=expected_version,
            )
            with self._publication_lock:
                if self._data is not program:
                    raise RuntimeError(f"Shader '{self.uuid}' changed during import")
                configure_shader_from_parsed(draft, candidate)
                self._loaded = True
        except Exception:
            log.error(f"[ShaderAsset] Failed to publish shader '{self._name}'", exc_info=True)
            return False
        return True

    def prepare_load(self, context, manager) -> Callable[[], bool]:
        """Parse outside the publication step and retain only this request's target."""
        return self._prepare_file(context.expected_version)

    def _load_from_file(self) -> bool:
        """A standalone source import also takes its version before reading the file."""
        try:
            publish = self._prepare_file(self._declare_program().version)
            return publish()
        except Exception:
            log.error(f"[ShaderAsset] Failed to load shader '{self._source_path}'", exc_info=True)
            return False

    def _prepare_file(self, expected: int) -> Callable[[], bool]:
        destination = self._data
        path = self._source_path
        if destination is None or path is None:
            raise ValueError(f"No file-backed declaration for shader '{self.uuid}'")
        candidate = self.parse_import_ir(self._read_file())
        if candidate is None:
            raise ValueError(f"Invalid shader source '{path}'")

        def publish() -> bool:
            with self._publication_lock:
                if self._data is not destination or self._source_path != path:
                    raise RuntimeError(f"Shader '{self.uuid}' changed during import")
                if not self.publish_import_ir(candidate, expected_version=expected):
                    return False
                return self._accept_loaded_data(destination)

        return publish

    def _parse_content(self, content: bytes | str) -> "TcShaderProgram | None":
        if not isinstance(content, str):
            log.error(f"[ShaderAsset] Shader '{self._name}' has non-text content")
            return None
        destination = self._declare_program()
        expected = destination.version
        candidate = self.parse_import_ir(content)
        if self._data is not destination:
            log.error(f"[ShaderAsset] Shader '{self._name}' was replaced during import")
            return None
        if candidate is None or not self.publish_import_ir(candidate, expected_version=expected):
            return None
        return destination

    @classmethod
    def from_file(cls, path: str | Path, name: str | None = None) -> "ShaderAsset":
        from termin_assets import read_spec_file

        path = Path(path)
        spec_data = read_spec_file(str(path))
        asset = cls(
            program=None,
            name=name or path.stem,
            source_path=path,
            uuid=spec_data.get("uuid") if spec_data else None,
        )
        asset.parse_spec(spec_data)
        if not asset._load_from_file():
            raise RuntimeError(f"failed to load shader asset from '{path}'")
        return asset

    @classmethod
    def from_program(
        cls,
        program: "ShaderMultyPhaseProgramm",
        name: str | None = None,
        source_path: str | Path | None = None,
        uuid: str | None = None,
    ) -> "ShaderAsset":
        return cls(
            program=program,
            name=name or program.program or "shader",
            source_path=source_path,
            uuid=uuid,
        )


resource_loading.register_loader("shader_program", ShaderAsset)
