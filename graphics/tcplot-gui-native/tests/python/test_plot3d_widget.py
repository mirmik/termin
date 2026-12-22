import numpy as np
import pytest

from termin.nodegraph import (
    DictSchemaProvider,
    Graph,
    GraphController,
    NodeBodyContent,
    NodeBodyLayout,
    NodeTemplate,
)
from termin.nodegraph.cpp_view import CppNodeGraphView
from termin.plot.gui_native import Plot3D
from termin.gui_native import OffscreenGuiComposition


def test_scientific_plot3d_grid_updates_change_the_frame_in_place():
    from termin.plot import SrgbColor

    application = OffscreenGuiComposition(width=480, height=360, continuous_rendering=False)
    plot = Plot3D(application.document)
    x = np.linspace(-2, 2, 31)
    y = np.linspace(-1, 1, 13)
    z = np.cos(x[None, :] * 2.0) * np.sin(y[:, None] * 2.0)
    red = SrgbColor(1, 0, 0, 1)

    def frame():
        assert application.render_frame()
        assert plot.texture_id
        return application.read_frame_rgba_float().copy()

    def differs(left, right):
        return np.count_nonzero(np.max(np.abs(left - right), axis=-1) > 0.1) > 100

    try:
        assert application.document.add_root(plot.handle)
        mesh = plot.mesh(x, y, z, color=red)
        plot.show_colorbar(mesh, "z")
        plot.set_isometric_camera()
        visible = frame()
        assert plot.set_surface_mesh(mesh, hidden=False, row_step=7, column_step=10)
        assert differs(visible, frame())
        assert plot.set_surface_wireframe(mesh)
        assert plot.set_surface_grid_data(mesh, x, y, -z)
        xx, yy = np.meshgrid(x, y)
        assert plot.set_surface_grid_data(mesh, xx + yy * 0.15, yy, z)
        assert plot.destroy_item(mesh)
        assert not plot.set_surface_mesh(mesh)
        item = plot.waterfall(x, y, z, indices=[0, 6, 12])
        assert item.scene_id == mesh.scene_id
        assert plot.set_waterfall_colors(item, [red, red, red])
        opened = frame()
        assert plot.set_waterfall_style(item, filled=True, baseline=-1, fill_color=red)
        assert differs(opened, frame())
        assert plot.set_waterfall_selection(item, axis="y", coordinates=[-0.1, 1.5])
        assert plot.set_waterfall_data(item, x, y, z * 0.5)
        assert plot.set_waterfall_data(item, x, y, z, step=1)
        assert plot.set_waterfall_colors(item, [red] * len(y))
        assert plot.destroy_item(item)
        assert not plot.set_waterfall_style(item, filled=False)
    finally:
        application.document.destroy_widget_recursive(plot.handle)
        application.close()


def test_plot3d_widget_exposes_shared_orthographic_camera_state():
    from termin.geombase import CameraProjection
    from termin.plot import OrbitCameraState3D

    application = OffscreenGuiComposition(width=320, height=240, continuous_rendering=False)
    plot = Plot3D(application.document)
    try:
        plot.set_isometric_camera()
        state = plot.camera
        assert isinstance(state, OrbitCameraState3D)
        assert state.projection_type == CameraProjection.Orthographic
        assert state.azimuth == pytest.approx(np.pi / 4)
        assert state.elevation == pytest.approx(np.arcsin(1 / np.sqrt(3)))
        state.ortho_size = 0.125
        plot.camera = state
        assert plot.camera.ortho_size == 0.125
        state.ortho_size = 0
        with pytest.raises(RuntimeError):
            plot.camera = state
        assert plot.camera.ortho_size == 0.125
        plot.fit_camera()
        assert plot.camera.projection_type == CameraProjection.Orthographic
        plot.reset_camera()
        assert plot.camera.projection_type == CameraProjection.Perspective
    finally:
        application.document.destroy_widget_recursive(plot.handle)
        application.close()


def test_plot3d_widget_renders_inside_native_nodegraph_body():
    application = OffscreenGuiComposition(
        width=720,
        height=520,
        continuous_rendering=False,
    )
    document = application.document
    graph = Graph()
    schema = DictSchemaProvider(
        {
            "plot": NodeTemplate(
                kind="plot",
                title="3D trajectory",
                width=500.0,
                height=420.0,
            )
        }
    )
    controller = GraphController(graph, schema=schema)
    node = controller.create_node(
        "plot",
        title="3D trajectory",
        x=-250.0,
        y=-180.0,
    )
    plots = {}

    def body_provider(body_document, candidate):
        if candidate.id != node.id:
            return None
        plot = Plot3D(body_document)
        t = np.linspace(0.0, 8.0 * np.pi, 240)
        plot.plot(np.cos(t), np.sin(t), t * 0.05, thickness=2.0)
        plot.set_axis_labels("x", "y", "z")
        plot.fit_camera()
        plots[candidate.id] = plot
        return NodeBodyContent(plot.widget, NodeBodyLayout(height=300.0))

    view = CppNodeGraphView(
        document,
        controller,
        on_request_render=application.request_repaint,
        body_content_provider=body_provider,
    )
    assert document.add_root(view.root_handle)
    assert application.render_frame()
    assert plots[node.id].texture_id != 0
    pixels = application.read_frame_rgba_float()
    clear = np.array([0.03, 0.035, 0.045], dtype=np.float32)
    changed = np.max(np.abs(pixels[..., :3] - clear), axis=-1) > 0.04
    assert np.count_nonzero(changed) > 1000

    widget_handle = plots[node.id].handle
    assert view.body_widget(node.id).handle == widget_handle
    assert view.rebuild()
    assert plots[node.id].handle == widget_handle
    assert view.body_widget(node.id).handle == widget_handle
    assert application.render_frame()

    view.close()
    assert not document.is_alive(widget_handle)
    application.close()


def test_plot3d_surface_accepts_read_only_numpy_data():
    application = OffscreenGuiComposition(
        width=480,
        height=360,
        continuous_rendering=False,
    )
    plot = Plot3D(application.document)
    coordinates = np.linspace(-2.0, 2.0, 24)
    x, y = np.meshgrid(coordinates, coordinates)
    z = np.sin(x) * np.cos(y)
    z.setflags(write=False)
    try:
        item = plot.surface(x, y, z)
        assert item.scene_id == plot.scene_id
        assert plot.set_surface_mesh(item)
        assert plot.mesh(x, y, z).scene_id == plot.scene_id
        assert plot.item_count >= 1
    finally:
        application.document.destroy_widget_recursive(plot.handle)
        application.close()
