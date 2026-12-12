"""Одна высота, две траектории. Запуск из поставки Graphics или Full."""

from pathlib import Path
import sys

import numpy as np

from termin.gui_native import OffscreenGuiComposition
from termin.image import write_png_rgba8_file
from termin.nodegraph import (
    DictSchemaProvider, Graph, GraphController, NodeBodyContent,
    NodeBodyLayout, NodeTemplate,
)
from termin.nodegraph.cpp_view import CppNodeGraphView
from termin.plot import SrgbColor
from termin.plot.gui_native import Plot2D, Plot3D


def rgba8(pixels: np.ndarray) -> np.ndarray:
    """Из линейного кадра в байты sRGB. Альфа остаётся линейной."""
    rgba = np.clip(pixels, 0, 1)
    rgb = rgba[..., :3]
    rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.rint(rgba * 255).astype(np.uint8)


def main(directory: Path) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    graph = Graph()
    scheme = DictSchemaProvider({
        "elevation": NodeTemplate("elevation", "Высота", outputs=[("z", "sample")],
                                   width=405, height=380),
        "route": NodeTemplate("route", "Путь кабины", inputs=[("z", "sample")],
                               width=430, height=380),
    })
    control = GraphController(graph, schema=scheme)
    sensor = control.create_node("elevation", x=-430, y=-279)
    route = control.create_node("route", x=40, y=-279)
    edge = control.connect(sensor.id, "z", route.id, "z")
    if not edge.ok:
        raise RuntimeError(edge.reason)

    t = np.linspace(0, 60, 481)
    z = 2.4 * (1 - np.cos(t * np.pi / 30))
    mint = SrgbColor(0.35, 0.94, 0.84, 1)
    amber = SrgbColor(1.0, 0.69, 0.28, 1)
    charts = {}

    def body(document, node):
        if node.id == sensor.id:
            chart = Plot2D(document)
            chart.set_axis_labels("t, с", "z, м")
            chart.plot(t, z, color=mint, thickness=4)
            chart.scatter(t[::40], z[::40], color=amber, size=6)
        elif node.id == route.id:
            chart = Plot3D(document)
            chart.set_axis_labels("x", "y", "z")
        else:
            return None
        charts[node.id] = chart
        return NodeBodyContent(chart.widget, NodeBodyLayout(height=286))

    app = OffscreenGuiComposition(width=1040, height=460, continuous_rendering=False)
    view = None
    try:
        view = CppNodeGraphView(app.document, control, body_content_provider=body,
                                on_request_render=app.request_repaint)
        if not app.document.add_root(view.root_handle):
            raise RuntimeError("Не удалось присоединить схему к документу")
        cabin = charts[route.id]
        phase = t * np.pi / 30
        for name, x in (("wheel", np.zeros_like(t)), ("rail", (t - 30) / 10)):
            cabin.clear()
            y = 2.4 * np.sin(phase)
            cabin.plot(x, y, z, color=mint, thickness=4)
            cabin.scatter(x[::40], y[::40], z[::40], color=amber, size=7)
            cabin.set_isometric_camera()
            cabin.fit_camera()
            if not app.render_frame():
                raise RuntimeError("Не удалось получить кадр")
            pixels = app.read_frame_rgba_float()
            write_png_rgba8_file(directory / (name + ".png"), rgba8(pixels))
    finally:
        if view is not None:
            view.close()
        app.close()


if __name__ == "__main__":
    main(Path(sys.argv[1]) if len(sys.argv) > 1 else Path("charts"))
