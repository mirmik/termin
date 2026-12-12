"""
VoxelVisualizer — визуализация воксельной сетки в редакторе.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Optional
import numpy as np

from termin.mesh import TcMesh
from termin.mesh.components import MeshComponent
from termin.voxels.voxel_mesh import (
    CUBE_NORMALS, CUBE_SCALE, CUBE_TRIANGLES, CUBE_VERTICES, TRIS_PER_CUBE, VERTS_PER_CUBE,
    create_voxel_mesh,
)
from termin.render_components import MeshRenderer
from termin.graphics import RenderState, TcShader
from termin.materials import TcMaterial as Material
from termin.geombase import SrgbColor
from termin.base import log

if TYPE_CHECKING:
    from termin.scene import Entity
    from termin.voxels.grid import VoxelGrid


class VoxelVisualizer:
    """
    Визуализатор воксельной сетки.

    Создаёт merged mesh из всех непустых вокселей и добавляет
    MeshRenderer к владельцу или к отдельному потомку, если меш уже занят.
    """

    # Цвета для разных типов вокселей
    TYPE_COLORS: dict[int, SrgbColor] = {
        1: SrgbColor(0.2, 0.6, 1.0, 0.7),   # Синий — обычный
        2: SrgbColor(0.2, 1.0, 0.3, 0.7),   # Зелёный — поверхностный
        3: SrgbColor(1.0, 0.3, 0.2, 0.7),   # Красный — внутренний
    }
    DEFAULT_COLOR = SrgbColor(0.5, 0.5, 0.5, 0.7)

    def __init__(self, grid: "VoxelGrid", parent_entity: "Entity") -> None:
        self._grid = grid
        self._parent = parent_entity
        self._preview_child: Entity | None = None
        self._mesh: Optional[TcMesh] = None
        self._mesh_component: Optional[MeshComponent] = None
        self._renderer: Optional[MeshRenderer] = None
        # This built-in only requires POSITION and reads the material's u_color.
        shader = TcShader.from_builtin_catalog("termin-engine-line-default")
        if not shader.is_valid:
            log.error("VoxelVisualizer: cannot load termin-engine-line-default")
            raise RuntimeError("VoxelVisualizer requires the built-in uniform color shader")
        self._material = Material(
            name="VoxelVisualizerMaterial",
            shader=shader,
            color=SrgbColor(0.2, 0.6, 1.0, 0.7),
            phase_mark="editor",
            render_state=RenderState(depth_test=True, depth_write=True, blend=True, cull=True),
        )

    def set_grid(self, grid: "VoxelGrid") -> None:
        self._grid = grid

    def rebuild(self) -> None:
        """Перестроить меш визуализации."""
        self._cleanup_renderer()

        voxel_count = self._grid.voxel_count
        if voxel_count == 0:
            return

        # Ограничение для производительности
        max_voxels = 100_000
        if voxel_count > max_voxels:
            log.warning(f"VoxelVisualizer: too many voxels ({voxel_count}), showing first {max_voxels}")
            voxel_count = max_voxels

        # Выделяем массивы
        vertices = np.zeros((voxel_count * VERTS_PER_CUBE, 3), dtype=np.float32)
        triangles = np.zeros((voxel_count * TRIS_PER_CUBE, 3), dtype=np.int32)
        normals = np.zeros((voxel_count * VERTS_PER_CUBE, 3), dtype=np.float32)

        cell_size = self._grid.cell_size
        idx = 0

        for vx, vy, vz, _vtype in self._grid.iter_non_empty():
            if idx >= max_voxels:
                break

            # Мировая позиция центра вокселя
            center = self._grid.voxel_to_world(vx, vy, vz)

            # Смещаем и масштабируем вершины куба
            v_start = idx * VERTS_PER_CUBE
            v_end = v_start + VERTS_PER_CUBE
            vertices[v_start:v_end] = CUBE_VERTICES * (cell_size * CUBE_SCALE) + center
            normals[v_start:v_end] = CUBE_NORMALS

            # Смещаем индексы треугольников
            t_start = idx * TRIS_PER_CUBE
            t_end = t_start + TRIS_PER_CUBE
            triangles[t_start:t_end] = CUBE_TRIANGLES + v_start

            idx += 1

        # Обрезаем если меньше max_voxels
        if idx < max_voxels:
            vertices = vertices[:idx * VERTS_PER_CUBE]
            triangles = triangles[:idx * TRIS_PER_CUBE]
            normals = normals[:idx * VERTS_PER_CUBE]

        self._mesh = create_voxel_mesh(
            vertices=vertices,
            triangles=triangles,
            vertex_normals=normals,
            name="voxel_grid_vis",
        )
        # MeshRenderer binds the first MeshComponent on its entity.
        owner = self._parent
        if owner.get_component(MeshComponent) is not None or owner.get_component(MeshRenderer) is not None:
            self._preview_child = owner.create_child("Voxel preview")
            owner = self._preview_child
        self._mesh_component = MeshComponent()
        self._mesh_component.set_generated_mesh(self._mesh)
        owner.add_component(self._mesh_component)
        self._renderer = MeshRenderer(
            material=self._material,
            cast_shadow=False,
        )
        owner.add_component(self._renderer)

    def cleanup(self) -> None:
        """Удалить визуализацию."""
        self._cleanup_renderer()

    def _cleanup_renderer(self) -> None:
        """Удалить текущий renderer если есть."""
        owner = self._preview_child if self._preview_child is not None else self._parent
        if owner.valid():
            if self._renderer is not None:
                owner.remove_component(self._renderer)
            if self._mesh_component is not None:
                owner.remove_component(self._mesh_component)
            if self._preview_child is not None and not owner.tc_components and not owner.children():
                scene = owner.scene
                if scene is not None:
                    scene.remove_entity(owner)
                else:
                    owner.set_parent(None)
        self._preview_child = None
        self._renderer = None
        self._mesh_component = None
        self._mesh = None

    def set_color(self, color: SrgbColor) -> None:
        """Установить цвет визуализации."""
        if not isinstance(color, SrgbColor):
            raise TypeError("VoxelVisualizer.set_color expects SrgbColor")
        self._material.color = color
        self._material.bump_version()
        if self._renderer is not None and self._parent.valid() and self._parent.scene is not None:
            self._parent.scene.request_render()
