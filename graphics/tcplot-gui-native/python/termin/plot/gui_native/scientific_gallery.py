"""Interactive scientific plots shared by the standalone example and the SDK showcase.

The input tables and variants match PlotDemoApp/ScientificPlots.cs. All bins,
profiles, interpolated samples and isolines are computed by the public plot API.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

import numpy as np

from termin.gui_native import EdgeInsets, Size
from termin.plot import SrgbColor, SurfaceColorMap
from termin.plot.gui_native import Plot2D, Plot3D

MINT = SrgbColor(0.39, 0.93, 0.83, 1)
SKY = SrgbColor(0.47, 0.73, 1, 1)
AMBER = SrgbColor(1, 0.74, 0.41, 1)
MUTED = SrgbColor(0.40, 0.51, 0.59, 1)


def _population(n, mean, sigma):
    i = np.arange(n)
    return mean + sigma * np.sqrt(-2 * np.log((i + 0.5) / n)) * np.cos(2 * np.pi * i * 0.6180339887498949)


def _field():
    x = -5 + np.arange(201) * 0.05
    y = -3 + np.arange(121) * 0.05
    u, v = np.meshgrid(x, y)
    z = (
        1.10 * np.exp(-((u + 1.6 - 0.42 * v) / 1.52) ** 2 - ((v + 0.65) / 1.37) ** 2)
        + 0.87 * np.exp(-((u - 1.6 + 0.36 * v) / 1.28) ** 2 - ((v - 0.85) / 1.54) ** 2)
    )
    return x, y, z


FIELD = _field()
HIGHLIGHTS = (40, 60, 80)
SAMPLES = np.concatenate((_population(1500, -1.3, 0.8), _population(900, 1.7, 0.56)))


def _profile_color(coordinate):
    return SKY if coordinate < 0 else AMBER if coordinate > 0 else MINT


def _polar(page, variant):
    degrees = variant == 0
    angle = np.arange(721) * np.pi / 360
    radii = 0.08 + 0.92 * (0.62 + 0.38 * np.cos(angle - 0.5)) * np.abs(np.cos(3 * (angle - 0.5))) ** 1.5
    values = np.arange(721) * 0.5 if degrees else angle
    if page.series is None:
        page.series = page.plot.polar(
            values, radii, degrees=degrees, color=MINT, thickness=3.5, closed=True, legend=False,
        )
    else:
        page.series.set_data(values, radii, degrees=degrees)
    return "721 samples · angle and radius"


def _histogram(page, variant):
    if variant == 2:
        bins = [-5, -3, -2, -1.5, -1, -0.5, 0, 0.5, 1, 1.5, 2, 2.5, 3, 5]
        options = dict(bins=bins, normalization="density")
    else:
        options = dict(bins=(16, 32)[variant], range=(-5, 5))
    if page.series is None:
        page.series = page.plot.histogram(
            SAMPLES, **options, color=SrgbColor(MINT.r, MINT.g, MINT.b, 0.42),
            outline_color=MINT, outline_width=2, legend=False,
        )
    else:
        page.series.set_data(SAMPLES, **options)
    result = page.series.bins
    page.limits = (-5, 5, 0, max(b.height for b in result) * 1.1)
    page.plot.set_axis_labels("Value", "Density" if variant == 2 else "Count")
    return f"Two populations · {sum(b.count for b in result)} observations · {len(result)} bins"


def _stem(page, variant):
    baseline = (0, -0.5)[variant]
    if page.series is None:
        x = np.arange(15)
        y = np.cos(0.82 * x - 0.8) * np.exp(-0.09 * x)
        page.series = page.plot.stem(
            x, y, color=MINT, marker_color=AMBER, baseline=baseline, baseline_color=MUTED,
            thickness=3, marker_size=10, baseline_width=2, legend=False,
        )
        page.plot.set_axis_labels("Sample", "Amplitude")
    else:
        page.series.set_style(baseline=baseline)
    page.limits = (-0.8, 14.8, -0.9, 1.08)
    return "Damped cosine · 15 discrete samples"


def _errorbar(page, variant):
    time = np.arange(1, 12)
    means = 2.4 + 0.25 * time + 0.85 * np.sin(0.82 * time - 1)
    errors = np.array([0.36, 0.44, 0.6, 0.3, 0.45, 0.34, 0.6, 0.39, 0.42, 0.65, 0.37])
    yerr = (0.6 * errors, errors) if variant == 0 else errors
    xerr = None if variant == 0 else 0.25
    if page.series is None:
        page.series = page.plot.errorbar(
            time, means, yerr, xerr=xerr, color=MINT, marker_color=AMBER, line_color=MUTED,
            marker_size=10, thickness=3, line_width=2, cap_size=13, legend=False,
        )
        page.plot.set_axis_labels("Time", "Mean")
    else:
        page.series.set_data(time, means, yerr, xerr=xerr)
    page.limits = (0, 12, 1, 7)
    return ("11 means · lower error 0.6e · upper error e", "11 means · X ±0.25 · Y ±e")[variant]


def _waterfall(page, variant):
    options = dict(indices=HIGHLIGHTS) if variant == 1 else dict(step=10)
    if page.series is None:
        page.series = page.plot.waterfall(*FIELD, **options)
    elif not page.plot.set_waterfall_selection(page.series, **options):
        raise RuntimeError("Waterfall selection failed")
    rows = HIGHLIGHTS if variant == 1 else range(0, 121, 10)
    colors = [_profile_color(FIELD[1][i]) if i in HIGHLIGHTS else MUTED for i in rows]
    if not (page.plot.set_waterfall_style(page.series, filled=variant == 2)
            and page.plot.set_waterfall_colors(page.series, colors)):
        raise RuntimeError("Waterfall styling failed")
    return "Two peaks · highlighted rows at Y = −1, 0 and 1"


def _sections(page, variant):
    options = (
        dict(indices=HIGHLIGHTS), dict(indices=[60]), dict(axis="y", coordinates=[-1.275, 1.275]),
    )[variant]
    if page.series is None:
        page.series = page.plot.cross_sections(*FIELD, **options, thickness=3.5, name="Profiles")
    else:
        page.series.set_data(*FIELD, **options)
    fixed, free = ("X", "Y") if variant == 2 else ("Y", "X")
    for i, profile in enumerate(page.series.profiles):
        page.series.set_profile(
            i, name=f"{fixed} = {profile.coordinate:.4g}", color=_profile_color(profile.coordinate),
        )
    page.plot.set_axis_labels(free, "Z")
    page.limits = (-3, 3, 0, 1.2) if variant == 2 else (-5, 5, 0, 1.2)
    return "Two peaks · X = ±1.275" if variant == 2 else "Same field and colors as the highlighted waterfall rows"


def _contour(page, variant):
    levels = (0.12 * np.arange(1, 9), [0.24, 0.6, 0.84], 12)[variant]
    if page.series is None:
        page.series = page.plot.contour(*FIELD, levels, thickness=3, legend=False)
        page.plot.set_axis_labels("X", "Y")
    else:
        page.series.set_data(*FIELD, levels)
    page.series.set_style(labels=variant == 1)
    page.limits = (-5, 5, -3, 3)
    result = page.series.levels
    return f"Two peaks · {len(result)} levels from {result[0]:.3g} to {result[-1]:.3g}"


def _mesh(page, variant):
    # Keep one surface while switching topology, visibility and fill. A coarse
    # sample makes individual diagonals visible in the triangle wireframe.
    x, y, z = FIELD
    if page.series is None:
        page.series = page.plot.mesh(*FIELD, row_step=5, column_step=5)
    if variant == 2 or page.variant == 2:
        data = (x[::10], y[::10], z[::10, ::10]) if variant == 2 else FIELD
        if not page.plot.set_surface_grid_data(page.series, *data):
            raise RuntimeError("Mesh grid replacement failed")
    if not page.plot.set_surface_mesh(
        page.series, hidden=variant == 0, row_step=5, column_step=5,
        color=MINT, colormap=SurfaceColorMap.Viridis,
    ):
        raise RuntimeError("Mesh style replacement failed")
    if variant == 2:
        if not page.plot.set_surface_wireframe(page.series):
            raise RuntimeError("Triangle wireframe unavailable")
        return "13 × 21 samples · triangle edges include cell diagonals"
    if variant == 3:
        if not (page.plot.set_surface_mesh(page.series, False)
                and page.plot.set_surface_grid(page.series, True, 5, 5, SrgbColor(0.04, 0.04, 0.04, 1), 1.25)):
            raise RuntimeError("Filled surface grid unavailable")
        return "Filled surface with a grid overlay"
    return "Rows and columns only · every fifth grid line"


@dataclass(frozen=True)
class Scenario:
    key: str
    title: str
    variants: tuple[str, ...]
    update: Callable[[ScientificPage, int], str]


SCENARIOS = (
    Scenario("polar", "Polar", ("Counterclockwise · degrees", "Clockwise from north · radians"), _polar),
    Scenario("histogram", "Histogram", ("16 bins", "32 bins", "Density · uneven bins"), _histogram),
    Scenario("stem", "Stem", ("Zero baseline", "Baseline at −0.5"), _stem),
    Scenario("errorbar", "Error bars", ("Asymmetric Y", "Symmetric X and Y"), _errorbar),
    Scenario("waterfall", "Waterfall", ("13 profiles", "3 highlighted profiles", "Filled to zero"), _waterfall),
    Scenario("sections", "Overlaid cross-sections", ("3 rows", "Center row", "2 interpolated columns"), _sections),
    Scenario("contour", "Contour", ("8 levels", "3 labeled levels", "Automatic levels"), _contour),
    Scenario("mesh", "Mesh", ("Mesh · hidden edges", "Mesh · all edges", "Triangle wireframe", "Filled surface + grid"), _mesh),
)


class ScientificPage:
    """The controls on each page update one retained series in place."""

    def __init__(self, document, scenario: Scenario, request_repaint):
        self.scenario = scenario
        self.request_repaint = request_repaint
        self.variant = -1
        self.series = None
        self.limits = None
        self.root = document.create_vstack(f"scientific-{scenario.key}")
        self.root.set_layout_padding(EdgeInsets(14, 12, 14, 12))
        self.root.set_layout_spacing(10)
        toolbar = document.create_hstack(f"scientific-{scenario.key}-controls")
        toolbar.set_layout_spacing(12)
        self.selector = document.create_combo_box()
        for variant in scenario.variants:
            self.selector.add_item(variant)
        self.selector.selected_index = 0
        self.caption = document.create_label("")
        self.reset = document.create_button("Reset view")
        toolbar.add_fixed_child(self.selector.widget, 280)
        toolbar.add_flex_child(self.caption.widget, 1)
        toolbar.add_fixed_child(self.reset.widget, 105)
        self.root.add_fixed_child(toolbar.widget, 32)
        if scenario.key in ("waterfall", "mesh"):
            self.plot = Plot3D(document)
            self.plot.set_axis_labels("X", "Y", "Z")
            self.plot.set_axis_scale(1, 1, 3.5)
        else:
            self.plot = Plot2D(document)
        self.root.add_flex_child(self.plot.widget, 1)
        self._changed(0, scenario.variants[0])
        self._variant_connection = self.selector.connect_changed(self._changed)
        self._reset_connection = self.reset.connect_clicked(self.reset_view)

    def _changed(self, variant, _text):
        self.caption.text = self.scenario.update(self, variant)
        self.variant = variant
        self.reset_view()

    def reset_view(self):
        if isinstance(self.plot, Plot3D):
            self.plot.set_isometric_camera()
            state = self.plot.camera
            state.azimuth, state.elevation = 0.38, 0.48
            self.plot.camera = state
            self.plot.fit_camera()
        elif self.scenario.key == "polar":
            degrees = self.variant == 0
            self.plot.set_polar_axes(
                0, 1, zero_angle_rad=0 if degrees else np.pi / 2,
                clockwise=not degrees, labels_in_degrees=degrees,
            )
        else:
            self.plot.set_view(*self.limits)
        self.request_repaint()

    def close(self):
        self.selector.disconnect_changed(self._variant_connection)
        self.reset.disconnect_clicked(self._reset_connection)


class ScientificGallery:
    """An unattached tab view. Attach its handle as a root, or embed its widget."""

    def __init__(self, document, request_repaint=lambda: None):
        self.tabs = document.create_tab_view("tcplot-scientific")
        self.widget = self.tabs.widget
        self.handle = self.tabs.handle
        self.widget.preferred_size = Size(1120, 680)
        self.pages = {}
        for scenario in SCENARIOS:
            page = ScientificPage(document, scenario, request_repaint)
            self.tabs.add_page(scenario.title, page.root.widget)
            self.pages[scenario.key] = page
        self.tabs.selected_index = 0
        self._selection = self.tabs.connect_selection_changed(lambda _index: request_repaint())

    def show(self, key: str, variant: int = 0) -> ScientificPage:
        page = self.pages[key]
        if not 0 <= variant < len(page.scenario.variants):
            raise ValueError(f"Unknown variant {variant} for {key}")
        self.tabs.selected_index = SCENARIOS.index(page.scenario)
        page.selector.selected_index = variant
        if page.variant != variant:
            raise RuntimeError(f"Failed to select {key} variant {variant}")
        return page

    def close(self):
        self.tabs.disconnect_selection_changed(self._selection)
        for page in self.pages.values():
            page.close()
