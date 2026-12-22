"""Native UI widget adapters for :mod:`termin.plot`."""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np

from termin.plot import OrbitCameraState3D, PlotItem3DHandle, SrgbColor, SurfaceColorMap, default_colors
from termin.plot.gui_native._plot_gui_native import Plot2DAccess, Plot3DAccess
from termin.plot.gui_native._scientific import (
    ContourSeries2D,
    ContourStyle,
    CrossSections2D,
    CrossSectionsStyle,
    ErrorbarSeries2D,
    ErrorbarStyle,
    HistogramBin,
    HistogramSeries2D,
    HistogramStyle,
    Plot2DItem,
    PlotHit2D,
    PlotProfile2D,
    PolarAxes,
    PolarSeries2D,
    PolarStyle,
    ScientificPlot2D,
    Series2D,
    StemSeries2D,
    StemStyle,
)


class Plot2D(ScientificPlot2D):
    """Retained Cartesian or polar plot for ``termin-gui-native`` documents."""

    def __init__(self, document):
        self.widget = document.create_registered_widget("termin.gui.Plot2D")
        handle = self.widget.handle
        self._native = Plot2DAccess(document, handle.index, handle.generation)
        self._palette = list(default_colors())
        self._next_color = 0

    @property
    def handle(self):
        return self.widget.handle

    @property
    def line_count(self) -> int:
        return self._native.line_count

    @property
    def scatter_count(self) -> int:
        return self._native.scatter_count

    def _color(self, color: SrgbColor | None) -> SrgbColor:
        if color is not None:
            return color
        result = self._palette[self._next_color % len(self._palette)]
        self._next_color += 1
        return result

    @staticmethod
    def _xy(x, y):
        xa = np.ascontiguousarray(x, dtype=np.float64).reshape(-1)
        ya = np.ascontiguousarray(y, dtype=np.float64).reshape(-1)
        if xa.size != ya.size:
            raise ValueError("x and y arrays must have equal size")
        return xa, ya

    def plot(self, x, y, *, color: SrgbColor | None = None, thickness: float = 1.5) -> int:
        xa, ya = self._xy(x, y)
        resolved = self._color(color)
        index = self._native.add_line(
            resolved.r, resolved.g, resolved.b, resolved.a, thickness
        )
        if not self._native.set_line_data(index, xa, ya):
            raise RuntimeError("tcplot Plot2D rejected line data")
        return index

    def set_line_data(self, index: int, x, y) -> None:
        xa, ya = self._xy(x, y)
        if not self._native.set_line_data(index, xa, ya):
            raise RuntimeError("tcplot Plot2D rejected line data")

    def append_line_data(self, index: int, x, y) -> None:
        xa, ya = self._xy(x, y)
        if not self._native.append_line_data(index, xa, ya):
            raise RuntimeError("tcplot Plot2D rejected appended line data")

    def scatter(
        self,
        x,
        y,
        *,
        color: SrgbColor | None = None,
        size: float = 5.0,
    ) -> int:
        xa, ya = self._xy(x, y)
        resolved = self._color(color)
        index = self._native.add_scatter(
            resolved.r, resolved.g, resolved.b, resolved.a, size
        )
        if not self._native.set_scatter_data(index, xa, ya):
            raise RuntimeError("tcplot Plot2D rejected scatter data")
        return index

    def create_data_marker(
        self,
        x: float,
        y: float,
        text: str,
        *,
        snap_line_index: int = 0,
    ) -> tuple[int, int, int]:
        handle = tuple(
            int(value)
            for value in self._native.create_data_marker(
                x, y, text, snap_line_index
            )
        )
        if handle[0] == 0:
            raise RuntimeError("tcplot Plot2D rejected data marker")
        return handle

    def clear(self) -> None:
        self._native.clear_lines()
        self._native.clear_scatters()
        self._native.clear_scientific()
        self._next_color = 0

    def set_title(self, title: str) -> None:
        self._native.set_title(title)

    def set_axis_labels(self, x: str, y: str) -> None:
        self._native.set_axis_labels(x, y)

    def set_auto_fit(self, enabled: bool) -> None:
        self._native.set_auto_fit(enabled)

    def set_view(self, x_min: float, x_max: float, y_min: float, y_max: float) -> None:
        self._native.set_view(x_min, x_max, y_min, y_max)


@dataclass(frozen=True)
class Plot3DItem:
    scene_id: int
    index: int
    generation: int

    @classmethod
    def _from_native(cls, value: PlotItem3DHandle) -> Plot3DItem:
        return cls(value.scene_id, value.index, value.generation)

    def _handle(self) -> PlotItem3DHandle:
        return PlotItem3DHandle(self.scene_id, self.index, self.generation)


class Plot3D:
    """Interactive ``termin-gui-native`` widget backed by ``RetainedChart3D``."""

    def __init__(self, document):
        self.widget = document.create_registered_widget("termin.gui.Plot3D")
        handle = self.widget.handle
        self._native = Plot3DAccess(document, handle.index, handle.generation)
        self._palette = list(default_colors())
        self._next_color = 0

    @property
    def handle(self):
        return self.widget.handle

    @property
    def scene_id(self) -> int:
        return self._native.scene_id

    @property
    def item_count(self) -> int:
        return self._native.item_count

    @property
    def texture_id(self) -> int:
        return self._native.texture_id

    def _color(self, color: SrgbColor | None) -> SrgbColor:
        if color is not None:
            return color
        result = self._palette[self._next_color % len(self._palette)]
        self._next_color += 1
        return result

    @staticmethod
    def _xyz(x, y, z):
        xa = np.ascontiguousarray(x, dtype=np.float64).reshape(-1)
        ya = np.ascontiguousarray(y, dtype=np.float64).reshape(-1)
        za = np.ascontiguousarray(z, dtype=np.float64).reshape(-1)
        if xa.size != ya.size or xa.size != za.size:
            raise ValueError("x, y and z arrays must have equal size")
        return xa, ya, za

    @staticmethod
    def _item(value) -> Plot3DItem:
        return Plot3DItem(int(value[0]), int(value[1]), int(value[2]))

    def plot(self, x, y, z, *, color: SrgbColor | None = None, thickness: float = 1.5):
        xa, ya, za = self._xyz(x, y, z)
        resolved = self._color(color)
        return self._item(
            self._native.add_line(
                xa, ya, za, resolved.r, resolved.g, resolved.b, resolved.a, thickness
            )
        )

    def scatter(self, x, y, z, *, color: SrgbColor | None = None, size: float = 4.0):
        xa, ya, za = self._xyz(x, y, z)
        resolved = self._color(color)
        return self._item(
            self._native.add_scatter(
                xa, ya, za, resolved.r, resolved.g, resolved.b, resolved.a, size
            )
        )

    def surface(
        self,
        x,
        y,
        z,
        *,
        color: SrgbColor | None = None,
        colormap: SurfaceColorMap = SurfaceColorMap.Jet,
        wireframe: bool = False,
    ):
        xa = np.ascontiguousarray(x, dtype=np.float64)
        ya = np.ascontiguousarray(y, dtype=np.float64)
        za = np.ascontiguousarray(z, dtype=np.float64)
        if xa.ndim != 2 or ya.shape != xa.shape or za.shape != xa.shape:
            raise ValueError("x, y and z must be equally shaped 2D arrays")
        resolved = self._color(color)
        rows, columns = xa.shape
        return self._item(
            self._native.add_surface(
                xa.reshape(-1),
                ya.reshape(-1),
                za.reshape(-1),
                rows,
                columns,
                resolved.r,
                resolved.g,
                resolved.b,
                resolved.a,
                int(colormap.value),
                wireframe,
            )
        )

    @staticmethod
    def _grid_arrays(x, y, z):
        return tuple(np.ascontiguousarray(a, dtype=np.float64) for a in (x, y, z))

    def mesh(
        self, x, y, z, *, color: SrgbColor | None = None,
        colormap: SurfaceColorMap | None = None, row_step: int = 1,
        column_step: int = 1, hidden: bool = True,
    ) -> Plot3DItem:
        """Draw rows and columns on a rectangular grid with optional hidden-line removal."""
        handle = self._native.add_mesh(
            *self._grid_arrays(x, y, z), color=color, colormap=colormap,
            row_step=row_step, column_step=column_step, hidden=hidden,
        )
        return Plot3DItem._from_native(handle)

    def set_surface_mesh(
        self, item: Plot3DItem, enabled: bool = True, *,
        row_step: int | None = None, column_step: int | None = None, hidden: bool | None = None,
        color: SrgbColor | None = None, colormap: SurfaceColorMap | None = None,
    ) -> bool:
        return self._native.set_surface_mesh(
            item._handle(), enabled, row_step=row_step, column_step=column_step,
            hidden=hidden, color=color, colormap=colormap,
        )

    def set_surface_wireframe(self, item: Plot3DItem, enabled: bool = True) -> bool:
        return self._native.set_surface_wireframe(item._handle(), enabled)

    def set_surface_grid(
        self, item: Plot3DItem, visible: bool, row_step: int, column_step: int,
        color: SrgbColor, width_px: float = 1.5,
    ) -> bool:
        return self._native.set_surface_grid(
            item._handle(), visible, row_step, column_step, color, width_px,
        )

    def set_surface_grid_data(self, item: Plot3DItem, x, y, z) -> bool:
        return self._native.set_surface_grid_data(item._handle(), *self._grid_arrays(x, y, z))

    def waterfall(
        self, x, y, z, *, axis: str = "x", step: int = 1, indices=None, coordinates=None,
        color: SrgbColor | None = None, fill_color: SrgbColor | None = None,
        baseline: float = 0.0, filled: bool = False, cycle_colors: bool | None = None,
    ) -> Plot3DItem:
        """Draw selected profiles in 3D. Axis x follows rows, axis y follows columns."""
        handle = self._native.add_waterfall(
            *self._grid_arrays(x, y, z), axis=axis, step=step, indices=indices,
            coordinates=coordinates, color=color, fill_color=fill_color,
            baseline=baseline, filled=filled, cycle_colors=cycle_colors,
        )
        return Plot3DItem._from_native(handle)

    def set_waterfall_data(
        self, item: Plot3DItem, x, y, z, *, axis: str | None = None, step: int | None = None,
        indices=None, coordinates=None,
    ) -> bool:
        """Replace the grid, preserving the selection unless a new one is given."""
        return self._native.set_waterfall_data(
            item._handle(), *self._grid_arrays(x, y, z), axis=axis, step=step,
            indices=indices, coordinates=coordinates,
        )

    def set_waterfall_selection(
        self, item: Plot3DItem, *, axis: str = "x", step: int = 1, indices=None, coordinates=None,
    ) -> bool:
        return self._native.set_waterfall_selection(
            item._handle(), axis=axis, step=step, indices=indices, coordinates=coordinates,
        )

    def set_waterfall_style(
        self, item: Plot3DItem, *, color: SrgbColor | None = None, fill_color: SrgbColor | None = None,
        baseline: float | None = None, filled: bool | None = None, cycle_colors: bool | None = None,
    ) -> bool:
        return self._native.set_waterfall_style(
            item._handle(), color=color, fill_color=fill_color, baseline=baseline,
            filled=filled, cycle_colors=cycle_colors,
        )

    def set_waterfall_colors(self, item: Plot3DItem, colors) -> bool:
        """Give one SrgbColor per profile in selection order, or an empty list to reset."""
        return self._native.set_waterfall_colors(item._handle(), colors)

    def destroy_item(self, item: Plot3DItem) -> bool:
        return self._native.destroy_item(item.scene_id, item.index, item.generation)

    def clear(self) -> None:
        self._native.clear()
        self._next_color = 0

    def set_axis_labels(self, x: str, y: str, z: str) -> None:
        self._native.set_axis_labels(x, y, z)

    def set_axis_scale(self, x: float, y: float, z: float) -> None:
        self._native.set_axis_scale(x, y, z)

    def set_surface_shading(self, enabled: bool, strength: float = 0.35) -> None:
        self._native.set_surface_shading(enabled, strength)

    def set_light_direction(self, x: float, y: float, z: float) -> None:
        self._native.set_light_direction(x, y, z)

    def show_colorbar(self, surface: Plot3DItem, label: str = "") -> None:
        self._native.set_colorbar(
            surface.scene_id,
            surface.index,
            surface.generation,
            label,
        )

    def clear_colorbar(self) -> None:
        self._native.clear_colorbar()

    def fit_camera(self) -> None:
        self._native.fit_camera()

    def reset_camera(self) -> None:
        self._native.reset_camera()

    def set_isometric_camera(self) -> None:
        self._native.set_isometric_camera()

    @property
    def camera(self) -> OrbitCameraState3D:
        """Return a snapshot; assign the changed snapshot to apply camera edits."""
        return self._native.camera

    @camera.setter
    def camera(self, state: OrbitCameraState3D) -> None:
        self._native.camera = state


__all__ = [
    "Plot2D", "Plot3D", "Plot3DItem", "Plot2DItem", "PlotHit2D", "PlotProfile2D",
    "PolarAxes", "HistogramBin", "Series2D", "PolarSeries2D", "HistogramSeries2D",
    "StemSeries2D", "ErrorbarSeries2D", "CrossSections2D", "ContourSeries2D",
    "PolarStyle", "HistogramStyle", "StemStyle", "ErrorbarStyle", "CrossSectionsStyle", "ContourStyle",
]
