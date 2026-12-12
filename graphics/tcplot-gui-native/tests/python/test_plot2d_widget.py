import numpy as np

from termin.nodegraph import (
    Graph,
    GraphController,
    NodeBodyContent,
    NodeBodyLayout,
)
from termin.nodegraph.cpp_view import CppNodeGraphView
from termin.plot.gui_native import Plot2D
from termin.gui_native import (
    EventResult,
    OffscreenGuiComposition,
    PointerEvent,
    PointerEventType,
    Rect,
    tc_ui_document_create,
    tc_ui_document_destroy,
)


def test_marker_does_not_follow_a_different_line_reusing_the_same_index():
    document = tc_ui_document_create()
    try:
        plot = Plot2D(document)
        assert document.add_root(plot.handle)
        plot.set_view(0, 1, 0, 1)
        original = plot.plot([0.25, 0.5], [0.25, 0.5])
        plot.create_data_marker(0.5, 0.5, "old", snap_line_index=original)
        document.layout_roots(Rect(0, 0, 460, 240))

        def pointer(phase, x, y):
            event = PointerEvent()
            event.type = phase
            # With no titles the plot area is (48, 12, 400, 200).
            event.x = 48 + 400 * x
            event.y = 12 + 200 * (1 - y)
            assert document.dispatch_pointer_event(event) == EventResult.Handled

        plot.clear()
        assert plot.plot([0.1, 0.2], [0.1, 0.2]) == original
        pointer(PointerEventType.Down, 0.5, 0.5)
        pointer(PointerEventType.Move, 0.75, 0.75)
        pointer(PointerEventType.Up, 0.75, 0.75)
        # A detached marker stays where it was released, even after another clear.
        plot.clear()
        pointer(PointerEventType.Down, 0.75, 0.75)
        pointer(PointerEventType.Move, 0.3, 0.6)
        pointer(PointerEventType.Up, 0.3, 0.6)
        pointer(PointerEventType.Down, 0.3, 0.6)
        pointer(PointerEventType.Up, 0.3, 0.6)
    finally:
        tc_ui_document_destroy(document)


def test_plot2d_widget_renders_and_updates_inside_native_nodegraph_body():
    application = OffscreenGuiComposition(
        width=720,
        height=520,
        continuous_rendering=False,
    )
    document = application.document
    graph = Graph()
    controller = GraphController(graph)
    node = controller.create_node("plot", title="Signal", x=-220.0, y=-160.0)
    plots = {}

    def body_provider(body_document, candidate):
        if candidate.id != node.id:
            return None
        plot = Plot2D(body_document)
        x = np.linspace(0.0, 2.0 * np.pi, 240)
        plot.plot(x, np.sin(x), thickness=2.0)
        plot.set_axis_labels("time", "value")
        plots[candidate.id] = plot
        return NodeBodyContent(plot.widget, NodeBodyLayout(height=240.0))

    view = CppNodeGraphView(
        document,
        controller,
        on_request_render=application.request_repaint,
        body_content_provider=body_provider,
    )
    assert document.add_root(view.root_handle)
    assert application.render_frame()
    assert plots[node.id].line_count == 1

    x = np.linspace(0.0, 2.0 * np.pi, 120)
    plots[node.id].set_line_data(0, x, np.cos(x))
    assert application.render_frame()

    pixels = application.read_frame_rgba_float()
    clear = np.array([0.03, 0.035, 0.045], dtype=np.float32)
    changed = np.max(np.abs(pixels[..., :3] - clear), axis=-1) > 0.04
    assert np.count_nonzero(changed) > 1000

    view.close()
    application.close()
