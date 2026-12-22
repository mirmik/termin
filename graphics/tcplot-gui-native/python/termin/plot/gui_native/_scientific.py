"""Scientific series for Plot2D. All lengths in styles are logical pixels."""

from __future__ import annotations

from operator import index as integer_index
from typing import NamedTuple

import numpy as np

from termin.plot import SrgbColor, SurfaceColorMap


class Plot2DItem(NamedTuple):
    scene_id: int
    index: int
    generation: int


class PlotHit2D(NamedTuple):
    """Original sample and extents. For a bin, y is its height.

    For sections and contours, part is the profile or level number and
    coordinate is its fixed coordinate or level value.
    """

    index: int
    part: int
    x: float
    y: float
    x_min: float
    x_max: float
    y_min: float
    y_max: float
    coordinate: float
    distance_px: float
    count: int | None

    @property
    def height(self) -> float | None:
        """Normalized bar height for a histogram hit."""
        return self.y if self.count is not None else None


class HistogramBin(NamedTuple):
    left: float
    right: float
    count: int
    height: float


class PlotProfile2D(NamedTuple):
    """Owned snapshot. x is the free coordinate and y is sampled Z."""

    coordinate: float
    name: str
    color: SrgbColor
    visible: bool
    x: np.ndarray
    y: np.ndarray


class PolarAxes(NamedTuple):
    radial_min: float
    radial_max: float
    zero_angle_rad: float
    clockwise: bool
    labels_in_degrees: bool
    angular_ticks: int
    radial_ticks: int


class PolarStyle(NamedTuple):
    color: SrgbColor
    marker_color: SrgbColor
    thickness: float
    marker_size: float
    closed: bool


class HistogramStyle(NamedTuple):
    color: SrgbColor
    outline_color: SrgbColor
    outline_width: float


class StemStyle(NamedTuple):
    baseline: float
    color: SrgbColor
    marker_color: SrgbColor
    baseline_color: SrgbColor
    thickness: float
    marker_size: float
    baseline_width: float


class ErrorbarStyle(NamedTuple):
    color: SrgbColor
    marker_color: SrgbColor
    line_color: SrgbColor
    thickness: float
    marker_size: float
    cap_size: float
    line_width: float


class CrossSectionsStyle(NamedTuple):
    thickness: float


class ContourStyle(NamedTuple):
    color: SrgbColor
    thickness: float
    colormap: SurfaceColorMap
    labels: bool
    precision: int


def _vector(values, name):
    array = np.ascontiguousarray(values, dtype=np.float64)
    if array.ndim != 1:
        raise ValueError(f"{name} must be a one-dimensional array")
    return array


def _unsigned(values, dtype, name):
    a = np.asarray(values)
    if a.ndim != 1 or a.size == 0:
        raise ValueError(f"{name} must be a nonempty vector of integers")
    if a.dtype.kind in "ui":
        low, high = int(a.min()), int(a.max())
    else:
        # NumPy may infer float64 for an ordinary Python list containing
        # both 0 and a uint64 above INT64_MAX. Preserve the original integers.
        try:
            a = [integer_index(v) for v in values]
        except TypeError as error:
            raise ValueError(f"{name} must contain integers") from error
        low, high = min(a), max(a)
    if low < 0 or high > np.iinfo(dtype).max:
        raise ValueError(f"{name} contains an out-of-range value")
    return np.ascontiguousarray(a, dtype=dtype)


def _empty(dtype=np.float64):
    return np.empty(0, dtype=dtype)


def _grid(x, y, z):
    x, y = _vector(x, "x"), _vector(y, "y")
    z = np.ascontiguousarray(z, dtype=np.float64)
    if z.shape != (y.size, x.size):
        raise ValueError("z must have shape (len(y), len(x))")
    return x, y, z


def _mode(normalization):
    modes = ("count", "probability", "density")
    if normalization not in modes:
        raise ValueError("normalization must be 'count', 'probability' or 'density'")
    return modes.index(normalization)


def _samples(samples, bins, limits, normalization):
    if np.ndim(bins) == 0:
        count, edges = integer_index(bins), _empty()
        if count <= 0:
            raise ValueError("bins must be positive")
    else:
        count, edges = 0, _vector(bins, "bin edges")
        if edges.size < 2 or limits is not None:
            raise ValueError("explicit edges require at least two boundaries and no range")
    lo, hi = (0.0, 0.0) if limits is None else limits
    return (
        _vector(samples, "samples"),
        edges,
        _empty(np.uint64),
        count,
        lo,
        hi,
        limits is not None,
        _mode(normalization),
    )


def _counts(edges, counts, normalization):
    return (
        _empty(),
        _vector(edges, "bin edges"),
        _unsigned(counts, np.uint64, "counts"),
        0,
        0.0,
        0.0,
        False,
        _mode(normalization),
    )


def _errors(values, n, name):
    if values is None:
        return _empty(), _empty()
    a = np.ascontiguousarray(values, dtype=np.float64)
    if a.ndim == 1 and a.size in (1, n):
        return a, _empty()
    if a.ndim == 1 and n == 1 and a.size == 2:
        return a[:1], a[1:]
    if a.ndim == 2 and a.shape[0] == 2 and a.shape[1] in (1, n):
        return a[0], a[1]
    raise ValueError(f"{name} must be a scalar, a length-{n} vector or a (2, {n}) array")


def _error_data(x, y, xerr, yerr):
    x, y = _vector(x, "x"), _vector(y, "y")
    return x, y, *_errors(xerr, x.size, "xerr"), *_errors(yerr, y.size, "yerr")


def _sections(x, y, z, axis, step, indices, coordinates):
    if axis not in ("x", "y"):
        raise ValueError("axis must be 'x' or 'y'")
    step = integer_index(step)
    if step <= 0 or step > np.iinfo(np.uint32).max:
        raise ValueError("step must be a positive uint32")
    if indices is not None and coordinates is not None:
        raise ValueError("select profiles by indices or by coordinates")
    if step != 1 and (indices is not None or coordinates is not None):
        raise ValueError("a step cannot be combined with an explicit selection")
    ids = _empty(np.uint32) if indices is None else _unsigned(indices, np.uint32, "indices")
    coords = _empty() if coordinates is None else _vector(coordinates, "coordinates")
    if coordinates is not None and not coords.size:
        raise ValueError("coordinates must be nonempty")
    return *_grid(x, y, z), int(axis == "y"), step, ids, coords


def _contours(x, y, z, levels):
    if np.ndim(levels) == 0:
        count = integer_index(levels)
        if count <= 0:
            raise ValueError("level count must be positive")
        return *_grid(x, y, z), _empty(), count
    values = _vector(levels, "levels")
    if not values.size:
        raise ValueError("provide one or more levels")
    return *_grid(x, y, z), values, 0


class Series2D:
    """One retained series. A handle becomes stale after remove() or plot.clear()."""

    def __init__(self, plot, handle):
        self._plot = plot
        self._native = plot._native
        self._handle = Plot2DItem(*handle)

    @property
    def handle(self) -> Plot2DItem:
        return self._handle

    @property
    def style(self):
        """Snapshot of the current native style."""
        return self._style_type(*self._native.scientific_style(self._handle))

    def set_style(self, **changes) -> None:
        """Replace only the supplied style fields. Zero hides a stroke or marker."""
        self._native.set_scientific_style(self._handle, self.style._replace(**changes))

    @property
    def visible(self) -> bool:
        return self._native.scientific_visible(self._handle)

    @visible.setter
    def visible(self, value: bool) -> None:
        self._native.set_scientific_visible(self._handle, value)

    def nearest(self, x: float, y: float, max_distance_px: float = 6) -> PlotHit2D | None:
        """Query a widget pixel after layout and return the original data sample."""
        hit = self._native.scientific_nearest(self._handle, x, y, max_distance_px)
        return None if hit is None else PlotHit2D(*hit)

    def remove(self) -> None:
        self._native.remove_scientific(self._handle)


class PolarSeries2D(Series2D):
    _style_type = PolarStyle

    def __init__(self, plot, handle, degrees):
        super().__init__(plot, handle)
        self._degrees = degrees

    def set_data(self, angle, radius, *, degrees=None) -> None:
        """Omitting degrees preserves the previous input unit."""
        unit = self._degrees if degrees is None else degrees
        self._native.set_polar_data(
            self._handle, _vector(angle, "angle"), _vector(radius, "radius"), unit
        )
        self._degrees = unit


class HistogramSeries2D(Series2D):
    _style_type = HistogramStyle

    def set_data(self, samples, bins=10, range=None, normalization="count") -> None:
        self._native.set_histogram_data(
            self._handle, *_samples(samples, bins, range, normalization)
        )

    def set_counts(self, edges, counts, *, normalization="count") -> None:
        self._native.set_histogram_data(self._handle, *_counts(edges, counts, normalization))

    @property
    def bins(self) -> tuple[HistogramBin, ...]:
        return tuple(HistogramBin(*b) for b in self._native.histogram_bins(self._handle))

    def set_normalization(self, normalization: str) -> None:
        """Keep the original counts and every edge, including nonuniform bins."""
        bins = self.bins
        self.set_counts(
            [bins[0].left, *(b.right for b in bins)],
            np.fromiter((b.count for b in bins), dtype=np.uint64),
            normalization=normalization,
        )


class StemSeries2D(Series2D):
    _style_type = StemStyle

    def set_data(self, x, y) -> None:
        self._native.set_stem_data(self._handle, _vector(x, "x"), _vector(y, "y"))


class ErrorbarSeries2D(Series2D):
    _style_type = ErrorbarStyle

    def set_data(self, x, y, yerr=None, *, xerr=None) -> None:
        self._native.set_errorbar_data(self._handle, *_error_data(x, y, xerr, yerr))


class CrossSections2D(Series2D):
    _style_type = CrossSectionsStyle

    def set_data(self, x, y, z, *, axis="x", step=1, indices=None, coordinates=None) -> None:
        data = _sections(x, y, z, axis, step, indices, coordinates)
        self._native.set_cross_sections_data(self._handle, *data)

    @property
    def profile_count(self) -> int:
        return self._native.profile_count(self._handle)

    def profile(self, index: int) -> PlotProfile2D:
        return PlotProfile2D(*self._native.profile(self._handle, index))

    @property
    def profiles(self) -> tuple[PlotProfile2D, ...]:
        return tuple(self.profile(i) for i in range(self.profile_count))

    def set_profile(self, index: int, *, name=None, color=None, visible=None) -> None:
        self._native.set_profile(self._handle, index, name, color, visible)


class ContourSeries2D(Series2D):
    _style_type = ContourStyle

    def set_style(self, **changes) -> None:
        """A uniform color selects Solid unless a palette is also specified."""
        if "color" in changes:
            changes.setdefault("colormap", SurfaceColorMap.Solid)
        super().set_style(**changes)

    def set_data(self, x, y, z, levels=10) -> None:
        self._native.set_contour_data(self._handle, *_contours(x, y, z, levels))

    @property
    def levels(self) -> np.ndarray:
        """Snapshot of the actual level values, including automatic levels."""
        return self._native.contour_levels(self._handle)


class ScientificPlot2D:
    """Scientific series constructors and shared polar axes for Plot2D."""

    def polar(
        self,
        angle,
        radius,
        *,
        degrees=False,
        closed=False,
        color=None,
        thickness=1.5,
        marker_size=0,
        marker_color=None,
        name="",
        legend=True,
    ) -> PolarSeries2D:
        """Plot radians by default. closed joins the last sample to the first.

        A polar plot may contain several curves. Remove the last polar series
        or clear the plot before adding Cartesian data.
        """
        angle, radius = _vector(angle, "angle"), _vector(radius, "radius")
        color = self._color(color)
        style = PolarStyle(
            color, color if marker_color is None else marker_color, thickness, marker_size, closed
        )
        handle = self._native.add_polar(name, legend, style, angle, radius, degrees)
        return PolarSeries2D(self, handle, degrees)

    @property
    def polar_axes(self) -> PolarAxes:
        return PolarAxes(*self._native.polar_axes)

    def set_polar_axes(
        self,
        radial_min,
        radial_max,
        *,
        zero_angle_rad=0,
        clockwise=False,
        labels_in_degrees=True,
        angular_ticks=12,
        radial_ticks=4,
    ) -> None:
        """Set the shared radial interval, angular origin in radians and tick labels."""
        self._native.set_polar_axes(
            radial_min,
            radial_max,
            zero_angle_rad,
            clockwise,
            labels_in_degrees,
            angular_ticks,
            radial_ticks,
        )

    def _histogram(self, data, color, outline_color, outline_width, name, legend):
        color = self._color(color)
        style = HistogramStyle(
            color, color if outline_color is None else outline_color, outline_width
        )
        return HistogramSeries2D(self, self._native.add_histogram(name, legend, style, *data))

    def histogram(
        self,
        samples,
        bins=10,
        range=None,
        normalization="count",
        *,
        color=None,
        outline_color=None,
        outline_width=1,
        name="",
        legend=True,
    ) -> HistogramSeries2D:
        """Use a count of equal bins or explicit increasing edges.

        Normalization is 'count', 'probability' or 'density'. Bins include
        the left edge. Only the last bin includes its right edge.
        """
        data = _samples(samples, bins, range, normalization)
        return self._histogram(data, color, outline_color, outline_width, name, legend)

    def histogram_counts(
        self,
        edges,
        counts,
        *,
        normalization="count",
        color=None,
        outline_color=None,
        outline_width=1,
        name="",
        legend=True,
    ) -> HistogramSeries2D:
        """Plot precomputed integer counts with one more edge than counts."""
        data = _counts(edges, counts, normalization)
        return self._histogram(data, color, outline_color, outline_width, name, legend)

    def stem(
        self,
        x,
        y,
        *,
        baseline=0,
        color=None,
        thickness=1.5,
        marker_size=5,
        marker_color=None,
        baseline_color=None,
        baseline_width=1,
        name="",
        legend=True,
    ) -> StemSeries2D:
        """Draw each sample from baseline to y. Zero sizes hide individual parts."""
        x, y = _vector(x, "x"), _vector(y, "y")
        color = self._color(color)
        style = StemStyle(
            baseline,
            color,
            color if marker_color is None else marker_color,
            color if baseline_color is None else baseline_color,
            thickness,
            marker_size,
            baseline_width,
        )
        return StemSeries2D(self, self._native.add_stem(name, legend, style, x, y))

    def errorbar(
        self,
        x,
        y,
        yerr=None,
        *,
        xerr=None,
        color=None,
        thickness=1.5,
        marker_size=5,
        marker_color=None,
        cap_size=8,
        line_width=0,
        line_color=None,
        name="",
        legend=True,
    ) -> ErrorbarSeries2D:
        """Errors are nonnegative distances from the measurements.

        Supply a scalar, an array of N symmetric errors or a (2, N) array
        with lower distances first and upper distances second. cap_size is
        the full length in logical pixels. line_width joins the measurements.
        """
        data = _error_data(x, y, xerr, yerr)
        color = self._color(color)
        style = ErrorbarStyle(
            color,
            color if marker_color is None else marker_color,
            color if line_color is None else line_color,
            thickness,
            marker_size,
            cap_size,
            line_width,
        )
        return ErrorbarSeries2D(self, self._native.add_errorbar(name, legend, style, *data))

    def cross_sections(
        self,
        x,
        y,
        z,
        *,
        axis="x",
        step=1,
        indices=None,
        coordinates=None,
        thickness=1.5,
        name="",
        legend=True,
    ) -> CrossSections2D:
        """Plot profiles of z[y, x] along the selected axis.

        Select rows (axis='x') or columns (axis='y') by index, interpolated
        coordinate or stride. NaNs separate finite runs within each section.
        """
        data = _sections(x, y, z, axis, step, indices, coordinates)
        style = CrossSectionsStyle(thickness)
        return CrossSections2D(self, self._native.add_cross_sections(name, legend, style, *data))

    def contour(
        self,
        x,
        y,
        z,
        levels=10,
        *,
        color=None,
        colormap=None,
        thickness=1.5,
        labels=False,
        precision=3,
        name="",
        legend=True,
    ) -> ContourSeries2D:
        """Draw isolines at explicit heights or request a count of automatic levels.

        x and y give the node coordinates of z[y, x]. On a uniform heatmap,
        use the cell centers. Label precision is a count of significant digits.
        """
        data = _contours(x, y, z, levels)
        if colormap is None:
            colormap = SurfaceColorMap.Viridis if color is None else SurfaceColorMap.Solid
        if colormap == SurfaceColorMap.Solid:
            color = self._color(color)
        style = ContourStyle(
            SrgbColor.white() if color is None else color, thickness, colormap, labels, precision
        )
        return ContourSeries2D(self, self._native.add_contour(name, legend, style, *data))
