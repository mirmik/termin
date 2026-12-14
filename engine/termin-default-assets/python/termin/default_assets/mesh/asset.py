"""MeshAsset - asset for 3D mesh data."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING

from termin.base import log
from termin.mesh import (
    Mesh3, MeshLoadRequest, MeshLoadStatus, TcMesh, tc_mesh_is_loaded,
    tc_mesh_register_loader, tc_mesh_unregister_loader,
)
from termin_assets import DataAsset, get_resource_manager
from termin_assets.resource_handle import register_resource_provider
from termin.default_assets.mesh.mesh_spec import DEFAULT_AXIS_X, DEFAULT_AXIS_Y, DEFAULT_AXIS_Z

if TYPE_CHECKING:
    from termin.default_assets.mesh.mesh_spec import MeshSpec


class MeshAsset(DataAsset[TcMesh]):
    """
    Asset for 3D mesh geometry.

    IMPORTANT: Create through ResourceManager.get_or_create_mesh_asset(),
    not directly. This ensures proper registration and avoids duplicates.

    Stores TcMesh (handle to tc_mesh in C registry). Renderer/device-specific
    upload and cache invalidation are handled outside the asset layer.

    Can be loaded from:
    - STL/OBJ files (standalone)
    - GLB files (embedded, via parent asset)
    """

    _uses_binary = True  # STL/OBJ are read as binary

    def __init__(
        self,
        mesh_data: TcMesh | None = None,
        name: str = "mesh",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ):
        super().__init__(data=mesh_data, name=name, source_path=source_path, uuid=uuid)
        self._retired = False
        self._coordinated = False

        # Spec settings (parsed from spec file)
        self._scale: float = 1.0
        self._axis_x: str = DEFAULT_AXIS_X
        self._axis_y: str = DEFAULT_AXIS_Y
        self._axis_z: str = DEFAULT_AXIS_Z
        self._flip_uv_v: bool = False

    # --- Convenience property ---

    @property
    def is_loaded(self) -> bool:
        # Native publication may happen after the catalog callback returns.
        mesh = self.cached_data
        return mesh is not None and tc_mesh_is_loaded(mesh)

    def _catalog_mesh(self) -> TcMesh | None:
        # Detaching the provider must not turn a managed declaration into
        # a standalone import while its original prepare is still running.
        if self._coordinated:
            return self.cached_data
        manager = get_resource_manager()
        if manager is not None and manager.get_asset_by_uuid(self.uuid) is self:
            self._coordinated = True
            return self.cached_data
        return None

    def _load(self) -> bool:
        if self._retired:
            return False
        if self.is_loaded:
            return True
        mesh = self._catalog_mesh()
        if mesh is None:
            # Standalone import tools can own a local, unbound catalog.
            return super()._load()
        return MeshLoadRequest(mesh).status == MeshLoadStatus.LOADED

    def reload(self) -> bool:
        if self._retired:
            return False
        mesh = self._catalog_mesh()
        if mesh is None:
            return super().reload()
        if MeshLoadRequest(mesh, reload=True).status != MeshLoadStatus.LOADED:
            return False
        self._bump_version()
        return True

    def retire(self) -> None:
        """A removed file must never resolve its UUID to a later declaration."""
        self._retired = True
        mesh = self.cached_data
        if mesh is not None and mesh.is_valid and not mesh._unpublish():
            log.warn(f"[MeshAsset] Already unpublished mesh '{self.uuid}'")
        self.unload()

    @DataAsset.data.getter
    def data(self) -> TcMesh | None:
        return self.cached_data if self.is_loaded or self._load() else None

    @property
    def mesh_data(self) -> TcMesh | None:
        """Mesh geometry data (lazy-loaded via parent's data property)."""
        return self.data

    @mesh_data.setter
    def mesh_data(self, value: TcMesh | None) -> None:
        """Set mesh data and bump version."""
        self.data = value

    # --- Spec parsing ---

    def _parse_spec_fields(self, spec_data: dict) -> None:
        """Parse mesh-specific spec fields."""
        self._scale = spec_data.get("scale", 1.0)
        self._axis_x = spec_data.get("axis_x", DEFAULT_AXIS_X)
        self._axis_y = spec_data.get("axis_y", DEFAULT_AXIS_Y)
        self._axis_z = spec_data.get("axis_z", DEFAULT_AXIS_Z)
        self._flip_uv_v = spec_data.get("flip_uv_v", False)

        # Pre-register TcMesh for process-wide UUID lazy loading.
        # Only for standalone meshes (not embedded in GLB)
        if self._source_path is not None and self._parent_asset is None:
            self.declare_runtime_mesh()

    def reload_with_spec(self, spec_data: dict | None) -> bool:
        """Keep the live geometry and its import settings in sync on failure."""
        previous = self._build_spec_data()
        success = False
        try:
            self.parse_spec(spec_data)
            success = self.reload()
            return success
        finally:
            if not success:
                self.parse_spec(previous)

    def _build_spec_data(self) -> dict:
        """Build spec data with mesh settings."""
        spec = super()._build_spec_data()
        # Only save non-default values
        if self._scale != 1.0:
            spec["scale"] = self._scale
        if self._axis_x != DEFAULT_AXIS_X:
            spec["axis_x"] = self._axis_x
        if self._axis_y != DEFAULT_AXIS_Y:
            spec["axis_y"] = self._axis_y
        if self._axis_z != DEFAULT_AXIS_Z:
            spec["axis_z"] = self._axis_z
        if self._flip_uv_v:
            spec["flip_uv_v"] = True
        return spec

    def _get_mesh_spec(self) -> "MeshSpec":
        """Create MeshSpec from current settings."""
        from termin.default_assets.mesh.mesh_spec import MeshSpec

        return MeshSpec(
            scale=self._scale,
            axis_x=self._axis_x,
            axis_y=self._axis_y,
            axis_z=self._axis_z,
            flip_uv_v=self._flip_uv_v,
        )

    # --- Lazy loading with tc_mesh registry ---

    def declare_runtime_mesh(self) -> TcMesh:
        """Retain the native UUID, including any geometry already published for it."""
        from termin.mesh import tc_mesh_declare

        if self._retired:
            raise RuntimeError(f"Retired mesh declaration '{self.uuid}'")
        tc_mesh = tc_mesh_declare(self._uuid, self._name)
        if tc_mesh.is_valid:
            self._data = tc_mesh
            self._loaded = tc_mesh_is_loaded(tc_mesh)
        return tc_mesh

    # --- Content parsing ---

    def prepare_geometry(self, context):
        """Return private geometry only. The coordinator owns publication."""
        if self._parent_asset is not None:
            return self._parent_asset.prepare_child_mesh(self._parent_key, self, context)
        return self._parse_mesh3(self._read_file())

    def _parse_content(self, content: bytes) -> TcMesh | None:
        mesh = self._parse_mesh3(content)
        return self._populate_or_create_tc_mesh(mesh) if mesh is not None else None

    def _parse_mesh3(self, content: bytes) -> Mesh3 | None:
        """Parse mesh content (STL or OBJ based on file extension)."""
        if self._source_path is None:
            return None

        import os

        ext = os.path.splitext(str(self._source_path))[1].lower()
        spec = self._get_mesh_spec()

        if ext == ".stl":
            mesh3 = self._parse_stl_to_mesh3(content, spec)
        elif ext == ".obj":
            mesh3 = self._parse_obj_to_mesh3(content, spec)
        else:
            log.warn(f"[MeshAsset] Unsupported format: {ext}")
            return None

        return mesh3

    def _populate_or_create_tc_mesh(self, mesh3: Mesh3) -> TcMesh | None:
        """Populate existing declared TcMesh or create new one."""
        from termin.mesh import TcMesh

        tc_mesh = self._data
        if (tc_mesh is None or not tc_mesh.is_valid) and self._uuid:
            tc_mesh = TcMesh.from_uuid(self._uuid)

        if tc_mesh is not None and tc_mesh.is_valid:
            if tc_mesh.set_from_mesh3(mesh3):
                return tc_mesh
            log.error(f"[MeshAsset] Failed to update TcMesh: {self._name}")
            return None

        return TcMesh.from_mesh3(mesh3, self._name, self._uuid)

    def _parse_stl_to_mesh3(self, content: bytes, spec: "MeshSpec") -> Mesh3 | None:
        """Parse STL content to Mesh3."""
        import io

        from termin.default_assets.mesh.stl_loader import _load_binary_stl, _load_ascii_stl

        f = io.BytesIO(content)

        # Detect ASCII vs binary
        first_bytes = content[:80]
        is_ascii = (
            first_bytes.strip().lower().startswith(b"solid")
            and b"\x00" not in first_bytes
        )

        if is_ascii:
            try:
                mesh_data = _load_ascii_stl(f, self._name)
            except Exception as e:
                log.debug(f"[MeshAsset] ASCII STL load failed for {self._name}, trying binary: {e}")
                f.seek(0)
                mesh_data = _load_binary_stl(f, self._name)
        else:
            mesh_data = _load_binary_stl(f, self._name)

        # Apply spec transformations
        mesh_data.vertices = spec.apply_to_vertices(mesh_data.vertices)
        mesh_data.indices = spec.apply_to_triangle_indices(mesh_data.indices)
        if mesh_data.normals is not None:
            mesh_data.normals = spec.apply_to_normals(mesh_data.normals)

        mesh3 = Mesh3(
            name=self._name,
            vertices=mesh_data.vertices,
            triangles=mesh_data.indices.reshape(-1, 3),
            vertex_normals=mesh_data.normals,
        )
        if not mesh3.has_normals():
            mesh3.compute_normals()
        return mesh3

    def _parse_obj_to_mesh3(self, content: bytes, spec: "MeshSpec") -> Mesh3 | None:
        """Parse OBJ content to Mesh3."""
        from termin.default_assets.mesh.obj_loader import parse_obj_text

        text = content.decode("utf-8", errors="ignore")

        scene_data = parse_obj_text(text, name=self._name, spec=spec)
        if not scene_data.meshes:
            return None

        mesh_data = scene_data.meshes[0]
        mesh3 = Mesh3(
            name=self._name,
            vertices=mesh_data.vertices,
            triangles=mesh_data.indices.reshape(-1, 3),
            vertex_normals=mesh_data.normals,
            uvs=mesh_data.uvs,
        )
        if not mesh3.has_normals():
            mesh3.compute_normals()
        return mesh3

    # --- Convenience methods for mesh manipulation ---

    def get_vertex_count(self) -> int:
        """Get number of vertices."""
        data = self.data
        if data is None or not data.is_valid:
            return 0
        return data.vertex_count

    def get_triangle_count(self) -> int:
        """Get number of triangles."""
        data = self.data
        if data is None or not data.is_valid:
            return 0
        return data.triangle_count

    def interleaved_buffer(self):
        """Get interleaved vertex buffer."""
        data = self.data
        if data is None or not data.is_valid:
            return None
        return data.get_vertices_buffer()

    def get_vertex_layout(self):
        """Get vertex layout for shader binding."""
        from enum import Enum

        class VertexAttribType(Enum):
            FLOAT32 = "float32"

        class VertexAttribute:
            def __init__(self, name, size, vtype: VertexAttribType, offset):
                self.name = name
                self.size = size
                self.vtype = vtype
                self.offset = offset

        class VertexLayout:
            def __init__(self, stride, attributes):
                self.stride = stride
                self.attributes = attributes

        # TcMesh uses pos(3) + normal(3) + uv(2) = 8 floats = 32 bytes
        return VertexLayout(
            stride=32,
            attributes=[
                VertexAttribute("position", 3, VertexAttribType.FLOAT32, 0),
                VertexAttribute("normal", 3, VertexAttribType.FLOAT32, 12),
                VertexAttribute("uv", 2, VertexAttribType.FLOAT32, 24),
            ]
        )

    # --- Factory methods ---

    @classmethod
    def from_mesh3(
        cls,
        mesh3: Mesh3,
        name: str = "mesh",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ) -> "MeshAsset":
        """Create MeshAsset from existing Mesh3 (CPU mesh)."""
        tc_mesh = TcMesh.from_mesh3(mesh3, name, uuid or "")
        return cls(mesh_data=tc_mesh, name=name, source_path=source_path, uuid=uuid)

    @classmethod
    def from_vertices_triangles(
        cls,
        vertices,
        triangles,
        name: str = "mesh",
    ) -> "MeshAsset":
        """Create MeshAsset from vertices and triangles arrays."""
        mesh3 = Mesh3(name=name, vertices=vertices, triangles=triangles)
        tc_mesh = TcMesh.from_mesh3(mesh3, name)
        return cls(mesh_data=tc_mesh, name=name)


class BuiltinMeshAsset(MeshAsset):
    """A named engine primitive whose geometry is generated on demand."""

    def __init__(self, name: str, uuid: str, build_geometry: Callable[[], Mesh3]):
        super().__init__(name=name, uuid=uuid)
        self._build_geometry = build_geometry
        self.declare_runtime_mesh()

    def prepare_geometry(self, context):
        return self._build_geometry()

    def _load(self) -> bool:
        if self._catalog_mesh() is not None:
            return super()._load()
        mesh = self.declare_runtime_mesh()
        if not mesh.is_valid:
            return False
        if not self._loaded:
            mesh = TcMesh.from_mesh3(self._build_geometry(), self.name, self.uuid)
            if not mesh.is_valid or not tc_mesh_is_loaded(mesh):
                log.error(f"[BuiltinMeshAsset] Failed to generate {self.name}")
                return False
            self.set_runtime_data(mesh)
        return True


def _install_mesh_provider(factory, submit):
    def prepare(context):
        manager = factory()
        asset = manager.get_asset_by_uuid(context.uuid) if manager is not None else None
        if not isinstance(asset, MeshAsset):
            raise LookupError(f"No mesh in catalog for '{context.uuid}'")
        target = asset.cached_data
        if target is None or not context.matches(target):
            raise RuntimeError(f"Retired mesh declaration for '{context.uuid}'")
        asset._coordinated = True
        draft = asset.prepare_geometry(context)
        if manager.get_asset_by_uuid(context.uuid) is not asset or asset.cached_data is not target:
            raise RuntimeError(f"Mesh catalog changed while preparing '{context.uuid}'")
        return draft

    token = tc_mesh_register_loader(prepare, submit)
    return lambda: tc_mesh_unregister_loader(token)


register_resource_provider(_install_mesh_provider)
