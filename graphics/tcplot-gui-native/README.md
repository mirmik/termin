# termin-plot-gui-native

`termin-plot-gui-native` is the optional desktop bridge that exposes ready-made
2D and 3D charts as `termin-gui-native` widgets. It keeps the dependency direction
clean: neither the UI core knows about plotting nor `termin-plot` knows about
widgets.

The runnable installed-SDK example is the
[`graphics` profile showcase](../../examples/graphics-showcase/README.md). It
includes a [scientific gallery](../tcplot/examples/demo_scientific.py) with
22 variants alongside the existing line, scatter and surface examples.
Both widgets also work inside node graph nodes.

Python consumers import `Plot2D` and `Plot3D` from `termin.plot.gui_native`.
`termin.plot` provides retained chart primitives, data types and camera math.

The widget runtime type is `termin.gui.Plot2D`. It owns a `TcVisualScene`, a
plot projection, grid, data series and annotations, then appends that retained
scene directly to the UI draw list. No intermediate render texture or
`SceneView` is involved.

## UiScript

```yaml
- type: termin.gui.Plot2D
  name: telemetry_plot
  title: SERVO COORDINATE
  x_label: time, s
  y_label: angle, deg
  auto_fit: true
  basis: 250
```

UiScript describes placement and presentation. Runtime code resolves the named
widget, adds line series and supplies their data through the C++ `Plot2D` API.
The widget provides automatic fitting, an explicit view, grid, ticks, labels,
lines and scatter points. Dragging a data marker can snap it to the nearest
sample of the original line in data coordinates. After that line is removed,
the marker moves freely, even if a new line reuses the same index.

[График и его данные](../../docs/interface/plots.md) · [Пространственные графики](../../docs/interface/plots3d.md) · [Пример с двумя кабинами](../../docs/interface/cabins.md)

## C++

```cmake
find_package(tcplot_gui_native CONFIG REQUIRED)
target_link_libraries(my_module PRIVATE
    tcplot_gui_native::tcplot_gui_native)
```

```cpp
auto actual = plot.add_line();
plot.set_line_data(actual, time, coordinate);
```

The [scientific plots guide](../../docs/interface/plots.md#scientific-plots)
shows the data shapes and Python methods for Polar, Histogram, Stem, Errorbar,
overlaid cross-sections and Contour. Each series has a handle with a generation
counter. Changing the data or style preserves its identity.

```cpp
const double x[] = {0, 2, 5}, y[] = {-2, 1, 4};
auto style = tc_plot_stem_default_style2d();
style.baseline = 1;
auto samples = plot.add_stem({x, y, 3}, style, "Response");
style.marker_px = 0;
plot.set_scientific_style(samples, style);
plot.remove_scientific(samples);
```

The caller owns telemetry retention policy. `append_line_data()` does not
discard old samples automatically; applications that expose a fixed history
window should trim their buffers or periodically replace the series data.

Python applications use the matching typed adapter. Its widget can be placed
directly in a document or transferred into a `termin-nodegraph` node body:

```python
import numpy as np
from termin.plot.gui_native import Plot2D

plot = Plot2D(document)
x = np.linspace(0.0, 2.0 * np.pi, 240)
plot.plot(x, np.sin(x), thickness=2.0)
plot.set_axis_labels("time", "value")
```

## Interactive Plot3D widget

`termin.gui.Plot3D` owns a detached `RetainedChart3D`. Before the native UI
render pass, the document painter gives it the active graphics context and
font atlas; it renders a correctly density- and portal-scaled texture and the
widget composites that texture through the standard `Viewport3D`. Dragging
orbits the camera and the mouse wheel zooms it. The bridge does not introduce
a graphics or plotting dependency into either core module.

Python applications normally use the typed adapter:

```python
import numpy as np
from termin.plot.gui_native import Plot3D

plot = Plot3D(document)
t = np.linspace(0.0, 8.0 * np.pi, 240)
plot.plot(np.cos(t), np.sin(t), t * 0.05, thickness=2.0)
plot.set_axis_labels("x", "y", "z")
plot.fit_camera()
```

`plot.widget` is an ordinary parentless native widget reference. It can be
added to a widget tree, used as a `SceneView` portal, or transferred into a
node body:

```python
from termin.nodegraph import NodeBodyContent, NodeBodyLayout

def body_content(document, node):
    if node.kind != "trajectory":
        return None
    plot = Plot3D(document)
    plot.plot(node.data["x"], node.data["y"], node.data["z"])
    return NodeBodyContent(plot.widget, NodeBodyLayout(height=300.0))
```

Pass that provider as `body_content_provider=` to `CppNodeGraphView` from
`termin.nodegraph.cpp_view`. The graph view then owns the widget and
destroys it when the node is removed, the graph is replaced, or the view is
closed. Chart mutations mark paint state dirty; event-driven hosts should also
request a frame through their normal repaint callback.
