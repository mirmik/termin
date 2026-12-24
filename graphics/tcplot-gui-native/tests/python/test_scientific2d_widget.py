import gc
import weakref

import numpy as np
import pytest

from termin.gui_native import (
    OffscreenGuiComposition,
    Rect,
    tc_ui_document_create,
    tc_ui_document_destroy,
)
from termin.plot import SrgbColor, SurfaceColorMap
from termin.plot.gui_native import HistogramBin, Plot2D


@pytest.fixture
def plot():
    document = tc_ui_document_create()
    try:
        chart = Plot2D(document)
        assert document.add_root(chart.handle)
        # With no titles the Cartesian plot is (48, 12, 400, 200).
        document.layout_roots(Rect(0, 0, 460, 240))
        yield chart
    finally:
        tc_ui_document_destroy(document)


def test_stem_selects_each_measurement_and_removes_all_parts(plot):
    plot.set_view(-1, 7, -3, 5)
    plot.plot([0, 5], [0, 0])
    stem = plot.stem([0, 2, 5], [-2, 1, 4], baseline=1, name="signal", legend=False)
    handle = stem.handle
    assert stem.style.baseline == 1
    hit = stem.nearest(98, 137)
    assert (hit.index, hit.x, hit.y) == (0, 0, -2)
    assert stem.nearest(198, 112).index == 1
    assert stem.nearest(348, 62).index == 2
    assert stem.nearest(148, 137) is None
    stem.set_style(marker_size=0, baseline_width=0, thickness=3)
    assert stem.nearest(198, 112) is None
    stem.set_style(baseline=0)
    stem.set_data([0, 2, 5], [-1, 1, 3])
    assert stem.handle == handle
    assert (stem.style.baseline, stem.style.marker_size, stem.style.thickness) == (0, 0, 3)
    with pytest.raises(ValueError):
        stem.set_data([0, 1], [1])
    with pytest.raises(ValueError):
        stem.set_data([0], [np.nan])
    with pytest.raises(ValueError):
        stem.set_style(thickness=-1)
    assert stem.style.thickness == 3
    stem.visible = False
    assert not stem.visible and stem.nearest(98, 137) is None
    stem.visible = True
    assert stem.nearest(98, 137).y == -1
    stem.remove()
    assert plot.line_count == 1
    replacement = plot.stem([1], [1])
    assert replacement.handle != handle
    with pytest.raises((ValueError, RuntimeError)):
        stem.remove()
    assert replacement.visible


def test_errorbar_preserves_measured_intervals_after_bad_input(plot):
    plot.set_view(0, 4, 0, 10)
    bars = plot.errorbar([2], [5], [[1], [2]], xerr=[0.25, 0.75], legend=False)
    previous = bars.nearest(248, 92)
    assert (previous.x_min, previous.x_max, previous.y_min, previous.y_max) == (1.75, 2.75, 4, 7)
    assert bars.nearest(323, 112).index == 0
    for errors in (-1, np.inf, np.nan, [1, 2, 3], [[1], [2], [3]]):
        with pytest.raises(ValueError):
            bars.set_data([2], [5], errors)
        assert bars.nearest(248, 92) == previous
    with pytest.raises(ValueError):
        bars.set_data([1e308], [5], xerr=1e308)
    with pytest.raises(ValueError):
        bars.set_data([2], [5])
    bars.set_style(cap_size=0, line_width=2, marker_color=SrgbColor.green())
    assert bars.style.cap_size == 0 and bars.style.marker_color.g == 1
    bars.set_data([1, 2], [3, 5], [0.0, 0.5])
    hit = bars.nearest(248, 112)
    assert (hit.index, hit.x_min, hit.x_max, hit.y_min, hit.y_max) == (1, 2, 2, 4.5, 5.5)
    bars.set_data([2], [5], xerr=0.25)
    assert bars.nearest(248, 112).x_max == 2.25
    assert bars.nearest(248, 92) is None
    bars.remove()


def test_histogram_edges_counts_normalization_and_updates(plot):
    plot.set_view(0, 4, 0, 4)
    raw = plot.histogram([0, 0.5, 1, 2, 3, np.nan], [0, 1, 3], legend=False)
    direct = plot.histogram_counts([0, 1, 3], [2, 3], legend=False)
    expected = (HistogramBin(0, 1, 2, 2), HistogramBin(1, 3, 3, 3))
    assert raw.bins == direct.bins == expected
    hit = raw.nearest(148, 162)
    assert (hit.index, hit.x_min, hit.x_max, hit.count, hit.height) == (1, 1, 3, 3, 3)
    raw.set_normalization("density")
    assert [b.height for b in raw.bins] == pytest.approx([0.4, 0.3])
    raw.set_counts([0, 1, 2, 3], [1, 0, 3], normalization="probability")
    assert [b.height for b in raw.bins] == pytest.approx([0.25, 0, 0.75])
    raw.set_style(color=SrgbColor(1, 0, 0, 0.5), outline_width=0)
    assert raw.style.color.a == 0.5 and raw.style.outline_width == 0
    handle = raw.handle
    for n in (16, 32):
        raw.set_data(np.linspace(0, 1, 33), bins=n, range=(0, 1))
        assert len(raw.bins) == n and raw.handle == handle
        assert sum(b.count for b in raw.bins) == 33
    before = raw.bins
    for counts in ([-1, 2], [1.5, 0.5], [1], [2**64, 0]):
        with pytest.raises(ValueError):
            raw.set_counts([0, 1, 2], counts)
    with pytest.raises(ValueError):
        raw.set_data([1, 2], bins=[0, 2, 1])
    with pytest.raises(ValueError):
        raw.set_data([1, 2], bins=[0, 1, 2], range=(0, 2))
    assert raw.bins == before
    raw.set_counts([0, 1, 2], [0, 2**64 - 1])
    assert raw.bins[-1].count == 2**64 - 1
    with pytest.raises(ValueError):
        raw.set_counts([0, 1, 2], [1, 2**64 - 1])
    assert raw.bins[0].count == 0
    raw.remove()
    assert direct.bins == expected


def test_cross_sections_keep_owned_snapshots_and_selected_profile_settings(plot):
    x = np.array([0.0, 1.0, 2.0, 4.0])
    y = np.array([0.0, 2.0, 6.0])
    z = x[None, :] + y[:, None]
    plot.set_view(0, 4, 0, 10)
    group = plot.cross_sections(x, y, z, indices=[0, 1, 2], legend=False)
    assert group.profile_count == 3
    hit = group.nearest(248, 132)
    assert (hit.part, hit.index, hit.coordinate, hit.x, hit.y) == (1, 2, 2, 2, 4)
    group.set_profile(1, name="центр", color=SrgbColor.red())
    group.set_profile(1, visible=False)
    assert group.nearest(248, 132) is None
    saved = group.profile(1)
    group.set_data(x, y, z, coordinates=[2])
    assert group.profile_count == 1
    current = group.profile(0)
    assert current.name == "центр" and current.color.r == 1 and not current.visible
    with pytest.raises(ValueError):
        group.set_data(x, y, z, indices=[0, 1, 5])
    with pytest.raises(ValueError):
        group.set_data(x, y, z.T)
    assert group.profile_count == 1 and group.profile(0).name == "центр"
    group.set_data(x, y, z, axis="y", coordinates=[1.5])
    (profile,) = group.profiles
    np.testing.assert_array_equal(profile.x, y)
    np.testing.assert_array_equal(profile.y, y + 1.5)
    z[1, 2] = np.nan
    group.set_data(x, y, z, axis="x", indices=[1])
    assert np.isnan(group.profile(0).y[2])
    group.set_style(thickness=3)
    assert group.style.thickness == 3
    group.remove()
    np.testing.assert_array_equal(saved.x, x)
    np.testing.assert_array_equal(saved.y, x + 2)


def test_contour_replaces_automatic_levels_and_keeps_style(plot):
    x = np.arange(4)
    y = np.arange(3)
    z = x[None, :] + y[:, None]
    plot.set_view(0, 2, 0, 2)
    curve = plot.contour(x, y, z, levels=8, labels=True, precision=2, legend=False)
    handle, automatic = curve.handle, curve.levels
    assert len(automatic) == 8
    assert curve.style.colormap == SurfaceColorMap.Viridis
    curve.set_data(x, y, z, [1, 2, 3])
    np.testing.assert_array_equal(curve.levels, [1, 2, 3])
    assert curve.handle == handle and curve.style.labels
    hit = curve.nearest(248, 112)
    assert (hit.part, hit.coordinate) == (1, 2)
    curve.set_style(color=SrgbColor.blue(), labels=False)
    assert curve.style.colormap == SurfaceColorMap.Solid
    assert curve.style.color.b == 1 and not curve.style.labels
    with pytest.raises(ValueError):
        curve.set_style(precision=0)
    with pytest.raises(ValueError):
        curve.set_data(x, y, z, [1, np.inf])
    np.testing.assert_array_equal(curve.levels, [1, 2, 3])
    plot.clear()
    assert len(automatic) == 8
    with pytest.raises((ValueError, RuntimeError)):
        _ = curve.levels


def test_polar_curve_keeps_axes_and_original_units(plot):
    curve = plot.polar(
        [0, 90, 270], [-60, 0, -10], degrees=True, closed=True, name="dB", legend=False
    )
    plot.set_polar_axes(
        -60, 0, zero_angle_rad=np.pi / 2, clockwise=True, angular_ticks=8, radial_ticks=3
    )
    axes = plot.polar_axes
    assert axes.radial_min == -60 and axes.radial_max == 0 and axes.clockwise
    assert axes.zero_angle_rad == pytest.approx(np.pi / 2)
    assert (axes.angular_ticks, axes.radial_ticks) == (8, 3)
    handle = curve.handle
    hit = curve.nearest(230, 120, 35)
    assert (hit.index, hit.x, hit.y) == (0, 0, -60)
    curve.set_data([45, 90, 180], [-60, -10, -5])
    curve.set_style(closed=False, marker_size=6, thickness=0)
    assert curve.nearest(230, 120, 35).x == 45
    assert curve.handle == handle and not curve.style.closed
    assert plot.polar_axes == axes
    with pytest.raises(ValueError):
        plot.set_polar_axes(0, 0)
    assert plot.polar_axes == axes
    second = plot.polar([0, np.pi], [-20, -5], legend=False)
    curve.remove()
    assert second.visible
    second.remove()
    plot.plot([0, 1], [0, 1])
    assert plot.line_count == 1


def test_series_keeps_widget_owner_and_detects_destroyed_widget():
    document = tc_ui_document_create()
    try:
        chart = Plot2D(document)
        owner = weakref.ref(chart)
        series = chart.stem([0], [1])
        del chart
        gc.collect()
        assert owner() is not None
        assert series.visible
        document.destroy_widget_recursive(owner().handle)
        with pytest.raises(RuntimeError, match="stale"):
            _ = series.visible
    finally:
        tc_ui_document_destroy(document)


def _red_pixels(app):
    app.request_repaint()
    assert app.render_frame()
    pixels = app.read_frame_rgba_float()
    return (pixels[..., 0] > 0.65) & (pixels[..., 1] < 0.18)


def test_solid_line_width_and_scientific_visibility_in_widget_pixels():
    app = OffscreenGuiComposition(
        width=660, height=400, continuous_rendering=False, application_graphics_domain=True
    )
    plot = Plot2D(app.document)
    red = SrgbColor.red()

    try:
        assert app.document.add_root(plot.handle)
        plot.set_view(0, 1, 0, 1)
        for width in (1, 4, 9, 1):
            plot.clear()
            line = plot.plot([0.1, 0.6], [0.43, 0.43], color=red, thickness=width)
            assert _red_pixels(app)[:, 300].sum() == width
            plot.append_line_data(line, [0.9], [0.43])
            assert _red_pixels(app)[:, 500].sum() == width
        plot.clear()
        bars = plot.errorbar([0.5], [0.5], 0.25, color=red, thickness=4, legend=False)
        original = _red_pixels(app)
        assert original.sum() > 400
        with pytest.raises(ValueError):
            bars.set_data([0.5], [0.5], -1)
        np.testing.assert_array_equal(_red_pixels(app), original)
        bars.visible = False
        assert not _red_pixels(app).any()
        bars.visible = True
        np.testing.assert_array_equal(_red_pixels(app), original)
        bars.remove()
        assert not _red_pixels(app).any()

        plot.set_view(0, 4, 0, 4)
        # Keep the first fill clear of the antialiased Y axis at x=48.
        # Each data unit spans 150 pixels in the 600-pixel plot area.
        hist = plot.histogram_counts(
            [0.5, 1.5, 3.5, 4], [1, 2, 0], color=red, outline_width=0, legend=False
        )
        fill = _red_pixels(app)
        np.testing.assert_array_equal(np.flatnonzero(fill[327]), np.arange(123, 573))
        np.testing.assert_array_equal(np.flatnonzero(fill[237]), np.arange(273, 573))
        with pytest.raises(ValueError):
            hist.set_counts([0, 3, 2], [1, 2])
        np.testing.assert_array_equal(_red_pixels(app), fill)
        hist.remove()
        stem = plot.stem(
            [1, 2, 3],
            [0.5, 2, 3.5],
            baseline=2,
            color=red,
            thickness=4,
            marker_size=7,
            baseline_width=0,
            legend=False,
        )
        samples = _red_pixels(app)
        assert samples[275, 198] and samples[192, 348] and samples[102, 498]
        assert not samples[:, 280].any() and not samples[:, 400].any()
        # A time axis with second-resolution samples must display the same
        # geometry as its local offsets, including the marker on the baseline.
        epoch = 1_700_000_000
        plot.set_view(epoch, epoch + 4, 0, 4)
        stem.set_data([epoch + 1, epoch + 2, epoch + 3], [0.5, 2, 3.5])
        np.testing.assert_array_equal(_red_pixels(app), samples)
        assert stem.nearest(348, 192, 1).x == epoch + 2
        stem.remove()

        plot.set_view(0, 4, 0, 4)
        x = np.arange(5.0)
        z = x[None, :] + x[:, None]
        group = plot.cross_sections(x, x, z, indices=[0, 1, 2], thickness=3, legend=False)
        group.set_profile(0, color=red)
        group.set_profile(1, visible=False)
        group.set_profile(2, visible=False)
        assert _red_pixels(app).sum() > 900
        group.set_profile(0, visible=False)
        assert not _red_pixels(app).any()
        group.remove()
        contour = plot.contour(
            x, x, z, [2, 4, 6], color=red, labels=True, thickness=3, legend=False
        )
        many = _red_pixels(app)
        contour.set_data(x, x, z, [2.5])
        one = _red_pixels(app)
        assert many.sum() > 2 * one.sum() > 1000
        contour.set_style(labels=False)
        assert _red_pixels(app).sum() > one.sum()
    finally:
        app.document.destroy_widget_recursive(plot.handle)
        app.close()


@pytest.mark.parametrize("width, height", [(660, 400), (360, 500)])
def test_polar_circle_zoom_hits_and_closure_in_widget_pixels(width, height):
    app = OffscreenGuiComposition(
        width=width, height=height, continuous_rendering=False, application_graphics_domain=True
    )
    plot = Plot2D(app.document)
    try:
        assert app.document.add_root(plot.handle)
        plot.set_polar_axes(-60, 0)
        curve = plot.polar(
            np.arange(360),
            np.full(360, -12.0),
            degrees=True,
            closed=True,
            color=SrgbColor.red(),
            thickness=3,
            legend=False,
        )
        cx, cy = width // 2, height // 2
        for low in (-60, -30):
            plot.set_polar_axes(low, 0)
            y, x = np.nonzero(_red_pixels(app))
            assert np.ptp(x) > 140 and abs(np.ptp(x) - np.ptp(y)) <= 2
            hit = curve.nearest(cx, int(y.min()), 5)
            assert (hit.index, hit.x, hit.y) == (90, 90, -12)
        curve.set_style(closed=False)
        curve.set_data([0, 90, 180], [-12, -12, -12])
        assert not _red_pixels(app)[cy - 2 : cy + 2, cx - 10 : cx + 10].any()
        curve.set_style(closed=True)
        assert _red_pixels(app)[cy - 2 : cy + 2, cx - 10 : cx + 10].sum() >= 40
    finally:
        app.document.destroy_widget_recursive(plot.handle)
        app.close()
