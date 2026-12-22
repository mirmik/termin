import numpy as np
import pytest

from termin.gui_native import OffscreenGuiComposition, tc_ui_document_create, tc_ui_document_destroy
from termin.plot import SurfaceColorMap
from termin.plot.gui_native.scientific_gallery import FIELD, HIGHLIGHTS, SCENARIOS, ScientificGallery


def test_scientific_gallery_matches_plot_demo_measurements():
    """Same checks as the C# binding test, using values read from the plotted series."""
    document = tc_ui_document_create()
    gallery = ScientificGallery(document)
    try:
        assert len(gallery.pages) == 8
        assert sum(len(s.variants) for s in SCENARIOS) == 22
        for variant, counts in enumerate((
            [0, 1, 17, 84, 252, 432, 415, 222, 88, 177, 372, 273, 61, 5, 1, 0],
            [0, 0, 0, 1, 7, 10, 24, 60, 93, 159, 201, 231, 222, 193, 134, 88,
             50, 38, 63, 114, 173, 199, 167, 106, 44, 17, 5, 0, 1, 0, 0, 0],
        )):
            bins = gallery.show("histogram", variant).series.bins
            assert [b.count for b in bins] == counts
            np.testing.assert_allclose([bins[0].left, *(b.right for b in bins)], np.linspace(-5, 5, len(counts) + 1))
        density = gallery.show("histogram", 2).series.bins
        assert sum(b.height * (b.right - b.left) for b in density) == pytest.approx(1)
        profiles = gallery.show("sections").series.profiles
        assert [p.coordinate for p in profiles] == [-1, 0, 1]
        for profile, row in zip(profiles, HIGHLIGHTS, strict=True):
            np.testing.assert_allclose(profile.y, FIELD[2][row])
        assert [p.coordinate for p in gallery.show("sections", 2).series.profiles] == [-1.275, 1.275]
        np.testing.assert_allclose(gallery.show("contour").series.levels, np.arange(1, 9) * 0.12)
        np.testing.assert_allclose(gallery.show("contour", 1).series.levels, [0.24, 0.6, 0.84])
        levels = gallery.show("contour", 2).series.levels
        assert len(levels) == 12
        np.testing.assert_allclose(levels[[0, -1]], [0.08460263010857821, 1.0152307216764733])
    finally:
        gallery.close()
        tc_ui_document_destroy(document)


def _frame(application):
    application.request_repaint()
    assert application.render_frame()
    pixels = application.read_frame_rgba_float()
    # Omit the controls, plot labels and frame border. Changes to a caption or
    # selected tab must never be enough to pass a geometry comparison.
    h, w = pixels.shape[:2]
    return pixels[104:h - 55, 85:w - 55, :3].copy()


def _changed(before, after):
    return np.count_nonzero(np.max(np.abs(before - after), axis=-1) > 0.04)


def test_scientific_gallery_updates_each_plot_and_reopens_after_resize():
    application = OffscreenGuiComposition(width=920, height=610, continuous_rendering=False)
    gallery = ScientificGallery(application.document, application.request_repaint)
    try:
        assert application.document.add_root(gallery.handle)
        for scenario in SCENARIOS:
            page = gallery.show(scenario.key)
            series = page.series
            previous = _frame(application)
            assert np.ptp(previous) > 0.1, scenario.key
            for variant in range(1, len(scenario.variants)):
                assert gallery.show(scenario.key, variant).series is series
                current = _frame(application)
                assert _changed(previous, current) > 60, (scenario.key, variant)
                previous = current

        page = gallery.show("mesh")
        for azimuth in (0.38, 0.38 + np.pi):
            state = page.plot.camera
            state.azimuth = azimuth
            page.plot.camera = state
            assert page.plot.set_surface_mesh(page.series, row_step=5, column_step=5, hidden=True)
            hidden = _frame(application)
            assert page.plot.set_surface_mesh(page.series, hidden=False)
            through = _frame(application)
            assert _changed(hidden, through) > 250
            assert page.plot.set_surface_mesh(page.series, colormap=SurfaceColorMap.Viridis)
            assert _changed(through, _frame(application)) == 0
            assert page.plot.set_surface_mesh(page.series, hidden=True)
            assert _changed(hidden, _frame(application)) == 0

        application.resize(720, 480)
        page = gallery.show("waterfall", 2)
        filled = _frame(application)
        assert filled.shape == (480 - 159, 720 - 140, 3)
        page.plot.clear()
        assert _changed(filled, _frame(application)) > 500
        gallery.close()
        assert application.document.destroy_widget_recursive(gallery.handle)
        gallery = ScientificGallery(application.document, application.request_repaint)
        assert application.document.add_root(gallery.handle)
        gallery.show("waterfall", 2)
        assert _changed(filled, _frame(application)) < 100
    finally:
        gallery.close()
        application.close()
