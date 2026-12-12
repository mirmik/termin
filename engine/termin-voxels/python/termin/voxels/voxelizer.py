"""
Вокселизатор — преобразование мешей в воксели.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Optional, Callable
import numpy as np

from termin.voxels.grid import VoxelGrid
from termin.voxels.intersection import triangle_aabb_intersect, triangle_aabb

if TYPE_CHECKING:
    from termin.mesh.mesh import Mesh3
    from termin.scene import TcScene


# Типы вокселей
VOXEL_EMPTY = 0
VOXEL_SOLID = 1      # Заполненный воксель (после вокселизации и fill)
VOXEL_SURFACE = 2    # Поверхностный воксель (после mark_surface)


def _compute_triangle_normal(v0: np.ndarray, v1: np.ndarray, v2: np.ndarray) -> np.ndarray:
    """Вычислить нормаль треугольника."""
    edge1 = v1 - v0
    edge2 = v2 - v0
    normal = np.cross(edge1, edge2)
    length = np.linalg.norm(normal)
    if length > 1e-8:
        normal /= length
    return normal.astype(np.float32)


class MeshVoxelizer:
    """
    Вокселизатор одного меша.

    Использует алгоритм triangle-box intersection для определения
    какие воксели пересекает поверхность меша.
    """

    def __init__(self, grid: VoxelGrid) -> None:
        self._grid = grid
        self._cell_size = grid.cell_size
        self._half_size = np.array([self._cell_size / 2] * 3, dtype=np.float32)

    def voxelize_mesh(
        self,
        mesh: "Mesh3",
        transform_matrix: Optional[np.ndarray] = None,
        voxel_type: int = VOXEL_SOLID,
    ) -> int:
        """
        Вокселизировать меш.

        Args:
            mesh: Меш для вокселизации.
            transform_matrix: Матрица трансформации 4x4 (world space).
            voxel_type: Тип вокселя для записи.

        Returns:
            Число пересечений треугольников с ячейками.
        """
        vertices = mesh.vertices
        triangles = mesh.triangles

        if vertices is None or triangles is None:
            return 0

        # Применяем трансформацию если есть
        if transform_matrix is not None:
            vertices = self._transform_vertices(vertices, transform_matrix)

        return self.voxelize_triangles(vertices, triangles, voxel_type)

    def _validate_mesh(self, vertices: np.ndarray, triangles: np.ndarray) -> None:
        # This Python implementation indexes vertices itself, including negative
        # indices unless the complete mesh is checked before the first write.
        if vertices.ndim != 2 or vertices.shape[1] != 3:
            raise ValueError("vertices must have shape (N, 3)")
        if triangles.ndim != 2 or triangles.shape[1] != 3:
            raise ValueError("triangles must have shape (M, 3)")
        if not np.issubdtype(triangles.dtype, np.integer):
            raise ValueError("triangles must contain integer indices")
        if triangles.size and (triangles.min() < 0 or triangles.max() >= len(vertices)):
            raise ValueError("triangle vertex index outside the vertex array")
        if vertices.size:
            epsilon = self._cell_size * 0.01
            self._grid.world_to_voxel(vertices.min(axis=0) - epsilon)
            self._grid.world_to_voxel(vertices.max(axis=0) + epsilon)

    def voxelize_triangles(
        self, vertices: np.ndarray, triangles: np.ndarray, voxel_type: int = VOXEL_SOLID,
    ) -> int:
        """Записать треугольники в координатах сетки. Вернуть число пересечений."""
        self._validate_mesh(vertices, triangles)
        count = 0
        for tri in triangles:
            v0 = vertices[tri[0]]
            v1 = vertices[tri[1]]
            v2 = vertices[tri[2]]

            count += self._voxelize_triangle(v0, v1, v2, voxel_type)

        return count

    def _transform_vertices(
        self,
        vertices: np.ndarray,
        matrix: np.ndarray,
    ) -> np.ndarray:
        """Применить матрицу трансформации к вершинам."""
        # Добавляем w=1 для homogeneous coordinates
        n = len(vertices)
        homogeneous = np.ones((n, 4), dtype=np.float32)
        homogeneous[:, :3] = vertices

        # Умножаем на транспонированную матрицу (vertices как строки)
        transformed = homogeneous @ np.asarray(matrix).T

        # Возвращаем xyz
        return transformed[:, :3]

    def _voxelize_triangle(
        self,
        v0: np.ndarray,
        v1: np.ndarray,
        v2: np.ndarray,
        voxel_type: int,
    ) -> int:
        """Вокселизировать один треугольник."""
        # AABB треугольника в мировых координатах
        tri_min, tri_max = triangle_aabb(v0, v1, v2)

        # Небольшое расширение для треугольников на границах вокселей
        epsilon = self._cell_size * 0.01
        tri_min = tri_min - epsilon
        tri_max = tri_max + epsilon

        # Преобразуем в индексы вокселей
        voxel_min = self._grid.world_to_voxel(tri_min)
        voxel_max = self._grid.world_to_voxel(tri_max)

        count = 0

        # Перебираем все воксели в AABB
        for vx in range(voxel_min[0], voxel_max[0] + 1):
            for vy in range(voxel_min[1], voxel_max[1] + 1):
                for vz in range(voxel_min[2], voxel_max[2] + 1):
                    # Центр вокселя в мировых координатах
                    center = self._grid.voxel_to_world(vx, vy, vz)

                    # Тест пересечения
                    if triangle_aabb_intersect(v0, v1, v2, center, self._half_size):
                        self._grid.set(vx, vy, vz, voxel_type)
                        count += 1

        return count

    def compute_surface_normals(
        self,
        mesh: "Mesh3",
        surface_voxels: set[tuple[int, int, int]],
        transform_matrix: Optional[np.ndarray] = None,
    ) -> int:
        """
        Вычислить нормали для поверхностных вокселей.

        Второй проход по треугольникам меша. Для каждого треугольника,
        пересекающего surface воксель, накапливаем его нормаль.
        В grid.surface_normals остаётся список нормалей пересекающих ячейку граней.

        Args:
            mesh: Меш для вычисления нормалей.
            surface_voxels: Множество координат поверхностных вокселей.
            transform_matrix: Матрица трансформации 4x4 (world space).

        Returns:
            Количество вокселей с вычисленными нормалями.
        """
        vertices = mesh.vertices
        triangles = mesh.triangles

        if vertices is None or triangles is None:
            return 0

        # Применяем трансформацию если есть
        if transform_matrix is not None:
            vertices = self._transform_vertices(vertices, transform_matrix)

        self._validate_mesh(vertices, triangles)
        if not surface_voxels:
            return 0

        # Накапливаем нормали для каждого surface вокселя
        voxels_with_normals: set[tuple[int, int, int]] = set()

        for tri in triangles:
            v0 = vertices[tri[0]]
            v1 = vertices[tri[1]]
            v2 = vertices[tri[2]]

            # Нормаль треугольника
            tri_normal = _compute_triangle_normal(v0, v1, v2)

            # AABB треугольника
            tri_min, tri_max = triangle_aabb(v0, v1, v2)
            epsilon = self._cell_size * 0.01
            tri_min = tri_min - epsilon
            tri_max = tri_max + epsilon

            voxel_min = self._grid.world_to_voxel(tri_min)
            voxel_max = self._grid.world_to_voxel(tri_max)

            # Проверяем воксели в AABB треугольника
            for vx in range(voxel_min[0], voxel_max[0] + 1):
                for vy in range(voxel_min[1], voxel_max[1] + 1):
                    for vz in range(voxel_min[2], voxel_max[2] + 1):
                        voxel_key = (vx, vy, vz)

                        # Только surface воксели
                        if voxel_key not in surface_voxels:
                            continue

                        # Проверяем пересечение
                        center = self._grid.voxel_to_world(vx, vy, vz)
                        if triangle_aabb_intersect(v0, v1, v2, center, self._half_size):
                            # Добавляем нормаль треугольника к списку (без усреднения)
                            self._grid.add_surface_normal(vx, vy, vz, tri_normal)
                            voxels_with_normals.add(voxel_key)

        return len(voxels_with_normals)


class SceneVoxelizer:
    """
    Вокселизатор сцены.

    Обрабатывает MeshComponent видимых и включённых сущностей.
    """

    def __init__(
        self,
        grid: VoxelGrid,
        progress_callback: Optional[Callable[[int, int], None]] = None,
    ) -> None:
        """
        Args:
            grid: Воксельная сетка для записи.
            progress_callback: Колбэк прогресса (current, total).
        """
        self._grid = grid
        self._mesh_voxelizer = MeshVoxelizer(grid)
        self._progress_callback = progress_callback

    def voxelize_scene(self, scene: "TcScene") -> int:
        """Добавить геометрию сцены в сетку. Вернуть число пересечений."""
        return self._voxelize(_scene_geometry(scene))

    def _voxelize(self, geometry: list[tuple[np.ndarray, np.ndarray]]) -> int:
        total = len(geometry)
        hits = 0
        for i, (vertices, triangles) in enumerate(geometry):
            if self._progress_callback is not None:
                self._progress_callback(i, total)
            hits += self._mesh_voxelizer.voxelize_triangles(vertices, triangles)
        if self._progress_callback is not None:
            self._progress_callback(total, total)
        return hits


def _scene_geometry(scene: "TcScene") -> list[tuple[np.ndarray, np.ndarray]]:
    from termin.mesh.components.triangle_source import entity_triangles

    result = []
    for entity in scene.entities:
        if entity.visible and entity.enabled:
            geometry = entity_triangles(entity)
            if geometry is not None:
                result.append(geometry)
    return result


def voxelize_scene(
    scene: "TcScene",
    cell_size: float = 0.25,
    padding: float = 1.0,
    progress_callback: Optional[Callable[[int, int], None]] = None,
) -> VoxelGrid:
    """
    Удобная функция для вокселизации сцены.

    Автоматически вычисляет bounds и создаёт сетку.

    Args:
        scene: Сцена для вокселизации.
        cell_size: Размер вокселя.
        padding: Отступ вокруг сцены.
        progress_callback: Колбэк прогресса.

    Returns:
        Заполненная воксельная сетка.
    """
    geometry = _scene_geometry(scene)
    if not geometry:
        return VoxelGrid(origin=(0, 0, 0), cell_size=cell_size)

    minimum = np.min([points.min(axis=0) for points, _ in geometry], axis=0)
    origin = np.floor((minimum - padding) / cell_size) * cell_size
    grid = VoxelGrid(origin=tuple(origin), cell_size=cell_size)
    SceneVoxelizer(grid, progress_callback)._voxelize(geometry)
    return grid
