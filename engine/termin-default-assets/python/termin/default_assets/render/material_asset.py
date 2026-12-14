"""MaterialAsset - Asset for material configuration.

NOTE: This class has some deviations from the standard DataAsset pattern:

1. from_file() reads content immediately instead of lazy loading.
   Standard pattern defers reading until .data is accessed.

2. UUID is stored inside the .material JSON file, not in a separate .meta file.
   This requires manual UUID extraction in _parse_content().

3. Loading a legacy file without a UUID persists its assigned UUID.

Catalog registration reads the embedded UUID and defers material construction
and dependency resolution until a consumer asks for content.

See also: PrefabAsset (same pattern).
"""

from __future__ import annotations

import json
from pathlib import Path
from threading import RLock
from typing import TYPE_CHECKING, Any, Dict
from uuid import uuid4

from termin.default_assets.render.catalog_asset import CatalogRenderAsset
from termin.default_assets.render.resource_loading import register_loader
from termin.base import log

if TYPE_CHECKING:
    from termin.materials import TcMaterial


class MaterialAsset(CatalogRenderAsset["TcMaterial"]):
    """
    Asset for material configuration.

    IMPORTANT: Create through ResourceManager, not directly.
    This ensures proper registration and avoids duplicates.

    Stores TcMaterial (shader reference, uniforms, textures).
    """

    _uses_binary = False  # JSON text format

    def __init__(
        self,
        material: "TcMaterial | None" = None,
        name: str = "material",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ):
        super().__init__(data=material, name=name, source_path=source_path, uuid=uuid)
        self._publication_lock = RLock()
        self._pending_content: str | None = None

    def declare_runtime_material(self) -> "TcMaterial":
        from termin.materials import TcMaterial

        with self._publication_lock:
            if self._unpublished:
                raise RuntimeError(f"Cannot redeclare an unpublished material asset '{self.uuid}'")
            if self._data is not None and self._data.is_valid:
                return self._data
            material = TcMaterial.declare(self.uuid, self.name)
            if material.is_valid:
                self._data = material
                self._loaded = material.is_loaded
            return material

    def unpublish(self) -> None:
        """Detach this generation from the native UUID map when leaving the catalog."""
        with self._publication_lock:
            self._unpublished = True
            self._pending_content = None
            material = self._data
            if material is not None and material.is_valid and not material._unpublish():
                log.warn(f"[MaterialAsset] Already unpublished material '{self.uuid}'")
            self.unload()

    def stage_source(self, content: str | None) -> None:
        """Retain the importer's document for the first load or a pending reload."""
        with self._publication_lock:
            self._pending_content = content

    def prepare_load(self, context, manager):
        """Read once. The suspended generator owns any dependencies already resolved."""
        target = self._data
        expected = context.expected_version
        with self._publication_lock:
            staged = self._pending_content
            self._pending_content = None
            path = self._source_path
        content = staged if staged is not None else self._read_file()
        data = json.loads(content)
        file_uuid = data.get("uuid")
        if file_uuid and file_uuid != self.uuid:
            raise ValueError(f"Cannot change material UUID from '{self.uuid}' to '{file_uuid}'")
        publish = yield from _prepare_material(
            manager, target, expected, data, self._name, str(path or ""),
        )

        def commit():
            with self._publication_lock:
                if (self._unpublished or self._data is not target or self._source_path != path
                        or self._pending_content is not None):
                    raise RuntimeError(f"Material source changed during load of '{self.uuid}'")
                publish()
                self._has_uuid_in_spec = bool(file_uuid)
                return self._accept_loaded_data(target)

        return commit

    def _load_from_file(self) -> bool:
        if self._unpublished:
            log.warn(f"[MaterialAsset] Ignoring load of unpublished material '{self.uuid}'")
            return False
        if self._pending_content is None:
            return super()._load_from_file()
        content = self._pending_content
        self._pending_content = None
        return self._load_content(content)

    def reload(self) -> bool:
        self.stage_source(None)
        return super().reload()

    # --- Convenience property ---

    @property
    def material(self) -> "TcMaterial | None":
        """Material configuration (lazy-loaded)."""
        return self.data

    @material.setter
    def material(self, value: "TcMaterial | None") -> None:
        """Set material and bump version."""
        self.data = value

    # --- Content parsing ---

    def _parse_content(self, content: str) -> "TcMaterial | None":
        """Parse JSON content into TcMaterial."""
        destination = self._data
        if self._unpublished:
            raise RuntimeError(f"Cannot load an unpublished material asset '{self.uuid}'")
        data = json.loads(content)
        file_uuid = data.get("uuid")
        if file_uuid:
            if destination is not None and destination.uuid != file_uuid:
                raise ValueError(f"Cannot change material UUID from '{destination.uuid}' to '{file_uuid}'")
            self._adopt_uuid(file_uuid)
        else:
            data["uuid"] = self.uuid
            content = json.dumps(data)
        material, _ = _parse_material_content(
            content,
            name=self._name,
            source_path=str(self._source_path) if self._source_path else None,
            destination=destination,
        )

        self._has_uuid_in_spec = bool(file_uuid)
        return material

    # --- Saving (materials save to their own file, not spec) ---

    def save_spec_file(self) -> bool:
        """Materials don't use spec files - save to the material file instead."""
        return self.save_to_file()

    def save_to_file(self, path: str | Path | None = None, *, render_targets: tuple = ()) -> bool:
        """
        Save material to .material file.

        Args:
            path: Path to save. If None, uses source_path.
            render_targets: Targets from the caller's scene for legacy direct attachments.

        Returns:
            True if saved successfully.
        """
        if self._data is None:
            return False

        save_path = Path(path) if path else self._source_path
        if save_path is None:
            return False

        try:
            _save_material_file(self._data, save_path, uuid=self.uuid, render_targets=render_targets)
            self._source_path = Path(save_path)
            self.mark_just_saved()
            return True
        except Exception:
            log.error(f"[MaterialAsset] Failed to save material to file: {save_path}", exc_info=True)
            return False

    def update_from(self, other: "MaterialAsset") -> None:
        """Replace content while preserving the record owned by the catalog."""
        if other._data is None:
            return
        if self._data is None:
            self.declare_runtime_material()
        target = self._data
        if target is None or not target.replace_content(other._data, target.version):
            raise RuntimeError(f"Failed to update material '{self.name}'")
        self._loaded = True
        self._bump_version()

    # --- Factory methods ---

    @classmethod
    def from_file(cls, path: str | Path, name: str | None = None) -> "MaterialAsset":
        """Create MaterialAsset from .material file."""
        path = Path(path)
        material, file_uuid = _load_material_file(str(path))
        return cls(
            material=material,
            name=name or path.stem,
            source_path=path,
            uuid=file_uuid or material.uuid,
        )

    @classmethod
    def from_material(
        cls,
        material: "TcMaterial",
        name: str | None = None,
        source_path: str | Path | None = None,
        uuid: str | None = None,
    ) -> "MaterialAsset":
        """Create MaterialAsset from existing TcMaterial."""
        return cls(
            material=material,
            name=name or material.name or "material",
            source_path=source_path or material.source_path,
            # TcMaterial is itself UUID-addressed by the native registry.  The
            # asset and its runtime handle must never acquire separate IDs.
            uuid=uuid or material.uuid,
        )


# --- File I/O functions ---

def _build_render_state(shader_phase, phase_mark: str | None = None):
    """Build tc_render_state from shader phase flags."""
    from termin.materials import TcRenderState

    # Start with default based on phase mark
    mark = phase_mark or shader_phase.phase_mark
    if mark == "transparent":
        state = TcRenderState.transparent()
    elif mark == "wireframe":
        state = TcRenderState.wireframe()
    else:
        state = TcRenderState.opaque()

    # Check for per-mark settings first
    if phase_mark:
        mark_settings = shader_phase.mark_settings.get(phase_mark)
        if mark_settings:
            if mark_settings.gl_depth_mask is not None:
                state.depth_write = 1 if mark_settings.gl_depth_mask else 0
            if mark_settings.gl_depth_test is not None:
                state.depth_test = 1 if mark_settings.gl_depth_test else 0
            if mark_settings.gl_blend is not None:
                state.blend = 1 if mark_settings.gl_blend else 0
            if mark_settings.gl_cull is not None:
                state.cull = 1 if mark_settings.gl_cull else 0
            return state

    # Apply phase-level overrides
    if shader_phase.gl_depth_mask is not None:
        state.depth_write = 1 if shader_phase.gl_depth_mask else 0
    if shader_phase.gl_depth_test is not None:
        state.depth_test = 1 if shader_phase.gl_depth_test else 0
    if shader_phase.gl_blend is not None:
        state.blend = 1 if shader_phase.gl_blend else 0
    if shader_phase.gl_cull is not None:
        state.cull = 1 if shader_phase.gl_cull else 0

    return state


def _property_values(properties: list[dict], uniforms: dict) -> dict:
    """Populate material values from the canonical program schema."""
    from termin.geombase import Mat44, Mat44f, Vec2, Vec3, Vec4

    values = {}

    def apply_value(name: str, prop_type: str, value) -> None:
        if prop_type == "Float":
            values[name] = float(value)
        elif prop_type == "Bool":
            # Older .material files stored Bool uniforms as integers.
            if not isinstance(value, int):
                raise ValueError(f"Material uniform '{name}' (Bool) requires a boolean or integer")
            values[name] = bool(value)
        elif prop_type == "Int":
            values[name] = int(value)
        elif prop_type == "Vec2":
            vector = value if isinstance(value, Vec2) else Vec2(*value[:2])
            values[name] = vector
        elif prop_type == "Vec3":
            vector = value if isinstance(value, Vec3) else Vec3(*value[:3])
            values[name] = vector
        elif prop_type == "Vec4":
            vector = value if isinstance(value, Vec4) else Vec4(*value[:4])
            values[name] = vector
        elif prop_type in ("SrgbColor", "LinearColor"):
            from termin.geombase import LinearColor, SrgbColor
            color_type = SrgbColor if prop_type == "SrgbColor" else LinearColor
            if isinstance(value, color_type):
                color = value
            else:
                if not isinstance(value, (list, tuple)) or len(value) != 4:
                    raise ValueError(f"Material uniform '{name}' ({prop_type}) requires exactly 4 components")
                color = color_type(*value)
            values[name] = color
        elif prop_type == "Mat4":
            if isinstance(value, (Mat44, Mat44f)):
                matrix = value
            else:
                if len(value) != 16:
                    log.error(
                        f"[MaterialAsset] Mat4 property '{name}' requires 16 default components; "
                        f"got {len(value)}"
                    )
                    raise ValueError(f"Mat4 property '{name}' requires 16 components")
                matrix = Mat44f.zero()
                for column in range(4):
                    for row in range(4):
                        matrix[column, row] = float(value[column * 4 + row])
            values[name] = matrix

    property_types = {prop["name"]: prop["property_type"] for prop in properties}
    for prop in properties:
        default = prop.get("default")
        if default is None:
            continue
        apply_value(prop["name"], prop["property_type"], default)

    for name, value in uniforms.items():
        prop_type = property_types.get(name)
        if prop_type is not None:
            apply_value(name, prop_type, value)
        elif isinstance(value, (Vec2, Vec3, Vec4, Mat44, Mat44f, float, int)):
            values[name] = value

    return values


def _canonical_texture_properties(properties: list[dict]) -> dict[str, dict]:
    return {
        str(prop["name"]): prop
        for prop in properties
        if prop["property_type"] in ("Texture", "Texture2D")
    }


def _validate_canonical_texture_defaults(properties: list[dict]) -> None:
    for prop in _canonical_texture_properties(properties).values():
        expected_encoding = prop.get("expected_encoding")
        if expected_encoding not in (None, "srgb", "linear"):
            raise ValueError(
                f"Texture property '{prop['name']}' has invalid expected encoding "
                f"'{expected_encoding}'"
            )
        default = prop.get("default")
        if default not in (None, "white", "normal"):
            raise ValueError(
                f"Texture property '{prop['name']}' has unsupported default '{default}'"
            )
        if default == "normal" and expected_encoding == "srgb":
            raise ValueError(
                f"Texture property '{prop['name']}' cannot use normal default with "
                f"{expected_encoding} encoding"
            )


def _texture_defaults(properties: list[dict]) -> tuple[dict, dict]:
    from termin.render.texture_handle import get_normal_texture_handle, get_white_texture_handle

    _validate_canonical_texture_defaults(properties)
    slots = {}
    textures = {}
    for prop in _canonical_texture_properties(properties).values():
        name = prop["name"]
        slots[name] = prop.get("expected_encoding")
        texture = (
            get_normal_texture_handle()
            if prop.get("default") == "normal"
            else get_white_texture_handle(slots[name] or "linear")
        )
        if texture is None or not texture.is_valid:
            raise RuntimeError(f"Failed to get default texture for '{name}'")
        textures[name] = texture
    return slots, textures


def _canonical_render_state(state_data: dict):
    from termin.materials import TcRenderState

    state = TcRenderState()
    state.polygon_mode = state_data["polygon_mode"]
    state.cull = int(state_data["cull"])
    state.depth_test = int(state_data["depth_test"])
    state.depth_write = int(state_data["depth_write"])
    state.blend = int(state_data["blend"])
    state.blend_src = state_data["blend_src"]
    state.blend_dst = state_data["blend_dst"]
    state.depth_func = state_data["depth_func"]
    return state


def _parse_material_content(
    content: str,
    name: str | None = None,
    source_path: str | None = None,
    *,
    destination: "TcMaterial | None" = None,
) -> tuple["TcMaterial", str | None]:
    """Capture one target generation before resolving any dependencies."""
    from termin_assets import get_resource_manager
    from termin.materials import TcMaterial

    data = json.loads(content)
    file_uuid = data.get("uuid")

    if destination is not None:
        mat = destination
        if file_uuid and mat.uuid != file_uuid:
            raise ValueError(f"Material '{file_uuid}' does not match the catalog owner '{mat.uuid}'")
    elif file_uuid:
        mat = TcMaterial.declare(file_uuid)
    else:
        mat = TcMaterial.declare(str(uuid4()), name or "material")
    if not mat.is_valid:
        raise RuntimeError(f"Failed to declare material '{file_uuid}'")
    from termin.default_assets.render.resource_loading import LoadStatus, is_catalog_asset, request
    from termin.default_assets.render.shader_asset import ShaderAsset

    expected = mat.version
    steps = _prepare_material(
        get_resource_manager(), mat, expected, data, name, source_path, allow_unknown=not expected,
    )
    # Explicit content imports have no pending ticket of their own. An
    # unavailable dependency must not turn into a placeholder publication.
    record = None
    while True:
        try:
            dependency = steps.send(record)
        except StopIteration as done:
            publish = done.value
            break
        if is_catalog_asset(dependency):
            status = request(dependency).status
            if status == LoadStatus.FAILED and isinstance(dependency, ShaderAsset) and not expected:
                # The standalone editor import supports repairing a broken shader in place.
                publish = _unknown_material(mat, expected, name, source_path, data.get("shader", "BlinnPhong"))
                break
            record = dependency.cached_data if status == LoadStatus.LOADED else None
        else:
            record = dependency.data
        if record is None:
            raise RuntimeError(f"Dependency '{dependency.uuid}' is not ready")
    publish()
    return mat, file_uuid


def _unknown_material(mat, expected, name, source_path, shader_name):
    from termin.materials._materials_native import _publish_material

    return lambda: _publish_material(
        mat, expected, name or "unknown", source_path or "", shader_name, "", 0, [], {}, {}, {},
    )


def _prepare_material(rm, mat, expected, data, name, source_path, *, allow_unknown=False):
    from termin.default_assets.render.shader_asset import ShaderAsset
    from termin.default_assets.render.texture_asset import TextureAsset
    from termin.geombase import LinearColor, SrgbColor, Vec3, Vec4

    shader_uuid = data.get("shader_uuid")
    shader_name = data.get("shader", "BlinnPhong")
    shader = rm.get_asset_by_uuid(shader_uuid) if shader_uuid and rm is not None else None
    if not isinstance(shader, ShaderAsset):
        shader = rm.get_shader_asset(shader_name) if rm is not None else None
    if shader is None:
        if not allow_unknown:
            raise RuntimeError(f"Cannot resolve shader '{shader_name}' ({shader_uuid})")
        log.error(f"[MaterialAsset] Cannot resolve shader '{shader_name}' ({shader_uuid})")
        return _unknown_material(mat, expected, name, source_path, shader_name)

    program = yield shader
    # Convert uniforms according to the shader schema. A four-component JSON
    # array is ambiguous on its own: retain the declared color semantic rather
    # than eagerly turning every such value into Vec4.
    program = program.pinned()
    property_types = {prop["name"]: prop["property_type"] for prop in program.properties}
    uniforms_data = data.get("uniforms", {})
    uniforms: Dict[str, Any] = {}
    for uname, value in uniforms_data.items():
        if isinstance(value, list):
            property_type = property_types.get(uname)
            if property_type in ("SrgbColor", "LinearColor"):
                if len(value) != 4 or not all(
                    isinstance(component, (int, float)) and not isinstance(component, bool) for component in value
                ):
                    log.error(
                        f"[MaterialAsset] Uniform '{uname}' ({property_type}) requires exactly four numeric components"
                    )
                    raise ValueError(f"uniform '{uname}' ({property_type}) requires exactly four numeric components")
                color_type = SrgbColor if property_type == "SrgbColor" else LinearColor
                uniforms[uname] = color_type(*value)
            elif property_type == "Vec4" and len(value) == 4:
                uniforms[uname] = Vec4(*value)
            elif len(value) == 3:
                uniforms[uname] = Vec3(value[0], value[1], value[2])
            elif len(value) == 4:
                uniforms[uname] = Vec4(value[0], value[1], value[2], value[3])
            else:
                uniforms[uname] = [float(v) for v in value]
        else:
            uniforms[uname] = value

    textures = {}
    for uniform_name, uuid in data.get("textures", {}).items():
        asset = rm.get_asset_by_uuid(uuid)
        if not isinstance(asset, TextureAsset):
            raise RuntimeError(f"Cannot resolve texture '{uuid}' for '{uniform_name}'")
        textures[uniform_name] = yield asset

    sources = {key: _validate_texture_ref(ref) for key, ref in data.get("texture_refs", {}).items()}
    return _material_publication(
        mat, expected, name, source_path, shader_name, program, data.get("phase_marks", []),
        uniforms, textures, sources,
    )


def _material_publication(mat, expected, name, source_path, shader_name, program, phase_marks,
                          uniforms, textures, sources):
    """Prepare plain values and retained handles for one native transaction."""
    from termin.materials._materials_native import _publish_material

    canonical_phases = program.phases
    if not canonical_phases:
        raise ValueError(f"Shader '{shader_name}' has no phases")
    available_marks = [item["phase_mark"] for item in canonical_phases]
    phases = []
    for i, phase in enumerate(canonical_phases):
        mark = phase_marks[i] if i < len(phase_marks) and phase_marks[i] else phase["phase_mark"]
        phases.append((phase["shader"], mark, phase["priority"], _canonical_render_state(phase["state"]), available_marks))
    properties = program.properties
    values = _property_values(properties, uniforms)
    slots, bindings = _texture_defaults(properties)
    bindings.update(textures)

    def publish():
        _publish_material(
            mat, expected, name or "material", source_path or "", shader_name, program.uuid, program.version,
            phases, values, bindings, sources, texture_slots=slots,
        )

    return publish


def _load_material_file(path: str) -> tuple["TcMaterial", str | None]:
    """
    Load material from .material file.

    Args:
        path: Path to .material file

    Returns:
        Tuple of (TcMaterial, uuid or None)
    """
    path = Path(path)

    with open(path, "r", encoding="utf-8") as f:
        content = f.read()

    return _parse_material_content(content, name=path.stem, source_path=str(path))


def _save_material_file(material, path: str | Path, uuid: str, *, render_targets: tuple = ()) -> None:
    """
    Save material to .material file.

    Args:
        material: TcMaterial to save
        path: Path to save to
        uuid: UUID to include in file
    """
    from termin.materials import TcMaterial
    from termin.geombase import Vec3, Vec4
    from termin.geombase import LinearColor, SrgbColor
    from termin_assets import get_resource_manager

    is_registered = isinstance(material, TcMaterial)
    if is_registered:
        material = material.read()
        if material is None:
            raise RuntimeError(f"Cannot save material '{uuid}' without a loaded version")
    shader_name = material.shader_name
    rm = get_resource_manager()

    # Get shader UUID from ResourceManager
    shader_uuid = material.shader_program_uuid
    if shader_name and not shader_uuid:
        if rm is None:
            log.warning(f"[MaterialAsset] Resource manager is not configured; saving '{shader_name}' without shader UUID")
        else:
            shader_asset = rm.get_shader_asset(shader_name)
            if shader_asset is not None:
                shader_uuid = shader_asset.uuid

    result: Dict[str, Any] = {
        "uuid": uuid,
        "shader": shader_name,
    }
    if shader_uuid:
        result["shader_uuid"] = shader_uuid

    # For TcMaterial, save phase marks, uniforms, and textures
    if is_registered:
        phase_marks = []
        has_overrides = False
        for i in range(material.phase_count):
            phase = material.get_phase(i)
            if phase:
                available = phase.get_available_marks()
                default_mark = available[0] if available else ""
                if phase.phase_mark != default_mark:
                    phase_marks.append(phase.phase_mark)
                    has_overrides = True
                else:
                    phase_marks.append("")
        if has_overrides:
            result["phase_marks"] = phase_marks

        # Save material-level uniforms aggregated across phases.
        uniforms_data: Dict[str, Any] = {}
        for name, value in material.uniforms.items():
            if isinstance(value, (SrgbColor, LinearColor)):
                uniforms_data[name] = [value.r, value.g, value.b, value.a]
            elif isinstance(value, Vec3):
                uniforms_data[name] = [value.x, value.y, value.z]
            elif isinstance(value, Vec4):
                components = [value.x, value.y, value.z, value.w]
                uniforms_data[name] = components
            elif isinstance(value, (int, float, bool)):
                uniforms_data[name] = value
            elif isinstance(value, tuple):
                uniforms_data[name] = list(value)
        if uniforms_data:
            result["uniforms"] = uniforms_data

        # Save material-level textures. Two destinations:
        #   - `textures`: uniform → asset UUID (regular TextureAsset).
        #   - `texture_refs`: uniform → {kind, target, channel} for non-asset
        #     symbolic render-target color/depth sources.
        textures_data: Dict[str, str] = {}
        texture_refs_data: Dict[str, Dict[str, str]] = {}
        symbolic_sources = dict(material.texture_sources)
        for name, ref in symbolic_sources.items():
            texture_refs_data[name] = {
                "kind": str(ref["kind"]),
                "target": str(ref["target"]),
                "channel": str(ref["channel"]),
            }
        for name, tex in material.textures.items():
            if name in symbolic_sources:
                continue
            if tex is None or not tex.is_valid:
                continue
            if tex.is_builtin:
                continue
            # A new generation can already be published under this UUID
            # while the material still owns the original record.
            asset = rm.get_texture_asset_by_uuid(str(tex.uuid or "")) if rm is not None else None
            if asset is not None and asset.cached_data is not None and asset.cached_data._same_record(tex):
                textures_data[name] = asset.uuid
                continue
            # Render-target attachments belong to their target, not the catalog.
            ref = _classify_render_target_texture(tex, render_targets)
            if ref is not None:
                texture_refs_data[name] = ref
            else:
                raise ValueError(
                    f"Cannot save texture '{name}' in material '{uuid}': "
                    f"no asset or unambiguous scene render target for '{tex.name}' ({tex.uuid})"
                )
        if textures_data:
            result["textures"] = textures_data
        if texture_refs_data:
            result["texture_refs"] = texture_refs_data

    with open(path, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2, ensure_ascii=False)


# --- Render-target texture references --------------------------------------
#
# Materials can sample render-target color/depth as textures. RT-owned
# tc_textures don't have a TextureAsset behind them, so they're persisted
# in a separate `texture_refs` section keyed by render-target name.

def _classify_render_target_texture(tc_tex, render_targets: tuple) -> Dict[str, str] | None:
    """Recover a symbolic reference for a legacy attachment in one explicit scope."""
    if tc_tex is None or not tc_tex.is_valid:
        return None
    result = None
    names = set()
    duplicates = set()
    for h in render_targets:
        if not h.alive or h.kind != "texture_2d" or not h.name:
            continue
        name = h.name
        if name in names:
            duplicates.add(name)
        names.add(name)
        for channel, texture in (("color", h.color_texture), ("depth", h.depth_texture)):
            if texture is not None and texture._same_record(tc_tex):
                if result is not None:
                    return None
                result = {"kind": "render_target", "target": name, "channel": channel}
    return result if result is not None and result["target"] not in duplicates else None


def _validate_texture_ref(ref: Dict[str, Any]) -> Dict[str, str]:
    if not isinstance(ref, dict):
        raise ValueError("material texture_ref must be an object")
    kind = ref.get("kind")
    target = ref.get("target")
    channel = ref.get("channel", "color")
    if kind != "render_target":
        raise ValueError(f"unsupported material texture_ref kind '{kind}'")
    if not isinstance(target, str) or not target:
        raise ValueError("render_target texture_ref requires a non-empty target")
    if channel not in ("color", "depth"):
        raise ValueError(
            f"render_target texture_ref '{target}' has unsupported channel '{channel}'"
        )
    return {"kind": kind, "target": target, "channel": channel}


register_loader("material", MaterialAsset)
