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
    MeshRenderer к parent entity.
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
        self._mesh: Optional[TcMesh] = None
        self._mesh_component: Optional[MeshComponent] = None
        self._renderer: Optional[MeshRenderer] = None
        self._material = Material(
            name="VoxelVisualizerMaterial",
            color=SrgbColor(0.2, 0.6, 1.0, 0.7),
            phase_mark="editor",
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
        self._mesh_component = MeshComponent()
        self._mesh_component.set_generated_mesh(self._mesh)
        self._parent.add_component(self._mesh_component)
        self._renderer = MeshRenderer(
            material=self._material,
            cast_shadow=False,
        )
        self._parent.add_component(self._renderer)

    def cleanup(self) -> None:
        """Удалить визуализацию."""
        self._cleanup_renderer()

    def _cleanup_renderer(self) -> None:
        """Удалить текущий renderer если есть."""
        if self._renderer is not None:
            self._parent.remove_component(self._renderer)
            self._renderer = None
        if self._mesh_component is not None:
            self._parent.remove_component(self._mesh_component)
            self._mesh_component = None
        self._mesh = None

    def set_color(self, color: SrgbColor) -> None:
        """Установить цвет визуализации."""
        if not isinstance(color, SrgbColor):
            raise TypeError("VoxelVisualizer.set_color expects SrgbColor")
        self._material = Material(
            name="VoxelVisualizerMaterial",
            color=color,
            phase_mark="editor",
        )
        if self._renderer is not None:
            self._renderer.material = self._material
