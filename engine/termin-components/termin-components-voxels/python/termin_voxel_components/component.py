"""
VoxelGridComponent — компонент Entity для хранения воксельной сетки.
"""

from __future__ import annotations

from termin.geombase import SrgbColor
from termin.materials import TcMaterial
from termin.mesh import TcMesh
from termin.render import DrawableComponent, RENDER_PHASE_EDITOR
from termin.render.drawable import RenderItem, RenderItemCollectContext
from termin.voxels.grid import VoxelGrid

from termin_voxel_components.visualization import build_preview_mesh, create_preview_material


class VoxelGridComponent(DrawableComponent):
    """
    Компонент, хранящий воксельную сетку.

    Используется для:
    - Хранения промежуточных данных вокселизации
    - Визуализации вокселей в редакторе
    """

    def __init__(
        self,
        origin: tuple[float, float, float] = (0.0, 0.0, 0.0),
        cell_size: float = 0.25,
    ) -> None:
        super().__init__()
        self.active_in_editor = True
        self._grid = VoxelGrid(origin=origin, cell_size=cell_size)
        self._mesh: TcMesh | None = None
        self._material: TcMaterial | None = None
        self._color = SrgbColor(0.2, 0.6, 1.0, 0.7)
        self._visualization_dirty = True

    @property
    def grid(self) -> VoxelGrid:
        """Воксельная сетка."""
        return self._grid

    @grid.setter
    def grid(self, value: VoxelGrid) -> None:
        self._grid = value
        self.mark_dirty()

    def mark_dirty(self) -> None:
        """Пометить визуализацию как требующую обновления."""
        self._visualization_dirty = True
        self._request_render()

    def _request_render(self) -> None:
        owner = self.entity
        if owner is not None and owner.scene is not None:
            owner.scene.request_render()

    def on_scene_active(self) -> None:
        self._visualization_dirty = True

    def on_scene_inactive(self) -> None:
        self._mesh = None
        self._material = None

    def update(self, dt: float) -> None:
        """Обновить визуализацию если нужно."""
        if not self._visualization_dirty:
            return
        self._mesh = build_preview_mesh(self._grid)
        if self._mesh is not None and self._material is None:
            self._material = create_preview_material(self._color)
        self._visualization_dirty = False

    @property
    def preview_mesh(self) -> TcMesh | None:
        """Временная геометрия последнего обновления, доступная до очистки."""
        return self._mesh

    def set_color(self, color: SrgbColor) -> None:
        if not isinstance(color, SrgbColor):
            raise TypeError("VoxelGridComponent.set_color expects SrgbColor")
        self._color = color
        if self._material is not None:
            self._material.color = color
            self._material.bump_version()
            self._request_render()

    @property
    def phase_mask(self) -> int:
        return RENDER_PHASE_EDITOR

    def collect_materials(self, context: RenderItemCollectContext) -> list[TcMaterial]:
        if self._mesh is None or self._material is None or context.phase not in (0, RENDER_PHASE_EDITOR):
            return []
        return [self._material]

    def collect_render_items(self, context: RenderItemCollectContext) -> list[RenderItem]:
        return [
            RenderItem.mesh(mesh=self._mesh, phase=phase)
            for material in self.collect_materials(context)
            for phase in material.phases
        ]
