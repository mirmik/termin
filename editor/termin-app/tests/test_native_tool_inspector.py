from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.tool_inspector import build_native_tool_inspector
from termin.gui_native import Rect


def test_native_tool_inspector_register_show_and_unregister(document):
    inspector = build_native_tool_inspector(document)
    assert document.add_root(inspector.root.handle)
    inspector.root.layout(Rect(0, 0, 340, 200))
    bounds = inspector.empty.bounds
    assert bounds.x == bounds.y == EDITOR_UI_METRICS.embedded_panel_padding
    assert bounds.height == EDITOR_UI_METRICS.compact_row

    panel = document.create_vstack("terrain-panel")
    inspector.register(" terrain ", panel)
    for key in ("terrain", " terrain "):
        inspector.set_target(key, label="Terrain")
        assert inspector.active_key == "terrain" and not inspector.empty.visible
        assert panel.parent.handle == inspector.root.handle
    assert inspector.unregister(" terrain ") is panel
    assert inspector.active_key is None and inspector.empty.visible
    assert document.destroy_widget_recursive(inspector.root.handle)
    assert document.destroy_widget_recursive(panel.handle)
