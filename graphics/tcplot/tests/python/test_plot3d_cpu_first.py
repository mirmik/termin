import numpy as np
import pytest

from termin.plot import PlotAxis3D, RetainedChart3D, SrgbColor


def test_mesh_and_waterfall_before_gpu_attachment():
    from termin.plot import SurfaceColorMap

    chart = RetainedChart3D()
    x = np.arange(5, dtype=np.float64)
    y = np.array([-1.0, 0.0, 1.5])
    z = x[None, :] ** 2 + y[:, None]
    z.setflags(write=False)
    tint = SrgbColor(0.25, 0.6, 0.8, 1.0)
    with pytest.raises(ValueError):
        chart.add_mesh(x, y, z.T)
    mesh = chart.add_mesh(x, y, z, color=tint, row_step=2)
    chart.set_colorbar(mesh, "height")
    assert chart.set_surface_wireframe(mesh)
    assert chart.set_surface_mesh(mesh, hidden=False, colormap=SurfaceColorMap.Plasma)
    assert chart.set_surface_mesh(mesh, False)
    assert chart.set_surface_grid_data(mesh, x, y, z.ravel())
    assert not chart.set_surface_mesh(mesh, column_step=0)
    xx, yy = np.meshgrid(x, y)
    xx += yy * 0.25
    bent = chart.add_mesh(xx, yy, z)
    assert chart.set_surface_grid_data(bent, xx, yy, -z)
    with pytest.raises(ValueError):
        chart.set_surface_grid_data(bent, xx, yy.T, z)
    oversized = z.copy()
    oversized[0, 0] = 1e80
    assert not chart.set_surface_grid_data(bent, xx, yy, oversized)
    with pytest.raises(RuntimeError):
        chart.add_surface(xx.ravel(), yy.ravel(), oversized.ravel(), *z.shape)
    assert chart.destroy_item(bent)
    with pytest.raises(ValueError):
        chart.add_waterfall(x, y, z, axis="z")
    waterfall = chart.add_waterfall(x, y, z, axis="y", coordinates=[0.0, 2.5], filled=True)
    assert waterfall.scene_id == mesh.scene_id
    before = chart.camera.distance
    assert not chart.set_waterfall_selection(waterfall, indices=[0, 9])
    assert not chart.set_waterfall_colors(waterfall, [tint])
    assert chart.set_waterfall_colors(waterfall, [tint, tint])
    assert chart.set_waterfall_colors(waterfall, [])
    assert chart.set_waterfall_style(waterfall, baseline=-10, fill_color=tint)
    assert chart.set_waterfall_selection(waterfall, axis="y", indices=[4, 1])
    assert not chart.set_waterfall_data(waterfall, x[:2], y, z[:, :2].copy())
    assert chart.set_waterfall_data(waterfall, x[:2], y, z[:, :2].copy(), axis="x", step=2)
    assert chart.set_waterfall_data(waterfall, x, y, z)
    assert chart.set_waterfall_colors(waterfall, [tint] * 2)
    assert chart.set_waterfall_data(waterfall, x, y, z, step=1)
    assert chart.set_waterfall_colors(waterfall, [tint] * 3)
    assert chart.camera.distance == before
    assert not chart.set_surface_mesh(waterfall)
    assert not chart.set_waterfall_style(mesh, filled=True)
    assert chart.destroy_item(mesh) and chart.destroy_item(waterfall)
    assert not chart.set_waterfall_selection(waterfall)


def test_orthographic_camera_roundtrip_and_isometric_preset_without_gpu():
    from termin.geombase import CameraProjection

    plot = RetainedChart3D()
    plot.set_isometric_camera()
    state = plot.camera
    assert state.projection_type == CameraProjection.Orthographic
    assert state.azimuth == pytest.approx(np.pi / 4)
    assert state.elevation == pytest.approx(np.arcsin(1 / np.sqrt(3)))
    state.ortho_size = 7.25
    plot.camera = state
    assert plot.camera.ortho_size == 7.25
    distance = plot.camera.distance
    assert plot.wheel(0, 0, 1)
    assert plot.camera.distance == distance
    assert plot.camera.ortho_size < 7.25
    state.ortho_size = 0
    with pytest.raises(RuntimeError):
        plot.camera = state
    plot.fit_camera()
    assert plot.camera.projection_type == CameraProjection.Orthographic
    plot.reset_camera()
    assert plot.camera.projection_type == CameraProjection.Perspective


def test_background_color_before_gpu_attachment():
    plot = RetainedChart3D()

    def components():
        color = plot.background_color
        return color.r, color.g, color.b, color.a

    assert components() == pytest.approx((0.08, 0.09, 0.11, 1))
    plot.background_color = SrgbColor(0.12, 0.24, 0.38, 0.75)
    assert components() == pytest.approx((0.12, 0.24, 0.38, 0.75))
    for invalid in (float("nan"), float("inf"), -0.01, 1.01):
        with pytest.raises(RuntimeError):
            plot.background_color = SrgbColor(invalid, 0.24, 0.38, 0.75)
        assert components() == pytest.approx((0.12, 0.24, 0.38, 0.75))


def test_retained_chart3d_accepts_series_before_gpu_attachment():
    plot = RetainedChart3D()

    line = plot.add_line(
        np.array([0.0, 1.0, 2.0]),
        np.array([0.0, 1.0, 0.0]),
        np.array([0.0, 0.5, 1.0]),
    )
    scatter = plot.add_scatter(
        np.array([0.0, 1.0]),
        np.array([1.0, 0.0]),
        np.array([0.25, 0.75]),
    )
    surface = plot.add_surface(
        np.array([0.0, 1.0, 0.0, 1.0]),
        np.array([0.0, 0.0, 1.0, 1.0]),
        np.array([0.0, 0.5, 1.0, 0.25]),
        2,
        2,
    )

    assert line.scene_id == scatter.scene_id == surface.scene_id
    assert plot.set_surface_grid(
        surface,
        True,
        8,
        8,
        SrgbColor(0.05, 0.05, 0.05, 1.0),
    )
    plot.set_colorbar(surface, "height")
    plot.clear_colorbar()
    assert plot.destroy_item(line)
    assert plot.destroy_item(scatter)
    assert plot.destroy_item(surface)


def test_axis_display_bindings_validate_and_keep_independent_offsets():
    plot = RetainedChart3D()
    for axis in (PlotAxis3D.X, PlotAxis3D.Y, PlotAxis3D.Z):
        assert plot.get_axis_display_offset(axis) == 0
    plot.set_axis_display_offset(PlotAxis3D.X, 100)
    plot.set_axis_display_offset(PlotAxis3D.Z, -40)
    assert plot.get_axis_display_offset(PlotAxis3D.X) == 100
    assert plot.get_axis_display_offset(PlotAxis3D.Y) == 0
    assert plot.get_axis_display_offset(PlotAxis3D.Z) == -40
    plot.set_axis_tick_label(PlotAxis3D.Z, 0, "≤ −40 dBsm")
    plot.set_axis_tick_label(PlotAxis3D.Z, 0, None)
    plot.clear_axis_tick_labels(PlotAxis3D.Z)
    for value in (float("nan"), float("inf"), -float("inf")):
        with pytest.raises(RuntimeError):
            plot.set_axis_display_offset(PlotAxis3D.Z, value)
        with pytest.raises(RuntimeError):
            plot.set_axis_tick_label(PlotAxis3D.Z, value, "invalid")
    with pytest.raises(RuntimeError):
        plot.set_axis_display_offset(PlotAxis3D.Radius, -40)
    assert plot.get_axis_display_offset(PlotAxis3D.Z) == -40
