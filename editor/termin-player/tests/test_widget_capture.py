"""Selection and display mapping without a graphics context."""

from types import SimpleNamespace

import pytest

from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy
from termin.player.widget_capture import _display_region, widget_region


def test_scale_offset_and_round_final_edges():
    # A two-to-one reduction horizontally and a three-to-two reduction vertically.
    rect = (3.25, 4.25, 5, 6)
    assert _display_region(rect, (100, 90), (13, 9, 50, 60), (100, 80)) == (14, 11, 18, 16)
    assert _display_region((-8, 0, 100, 80), (80, 80), (-2, 8, 40, 40), (36, 44)) == (0, 8, 36, 44)
    assert _display_region((70, 0, 10, 4), (80, 80), (0, 0, 40, 40), (30, 30)) is None
    assert _display_region((4, 8, 0, 1), (12, 12), (0, 0, 8, 8), (8, 8)) is None


def make_paint(doc, x):
    widget = doc.create_panel()
    widget.name = "portrait"
    assert doc.add_root(widget.handle)
    key = widget.handle.index, widget.handle.generation
    return widget, (doc, 80, 80, {key: (x, 4, 16, 8)})


def test_select_document_widget_and_viewport():
    first = tc_ui_document_create()
    second = tc_ui_document_create()
    try:
        a, paint_a = make_paint(first, 4)
        b, paint_b = make_paint(second, 20)
        ui = SimpleNamespace(painted_documents=[paint_a, paint_b])
        render_pass = SimpleNamespace(type_name="UIWidgetPass", enabled=True, passthrough=False, to_python=lambda: ui)
        target = SimpleNamespace(enabled=True, pipeline=SimpleNamespace(passes=[render_pass]))
        left = SimpleNamespace(handle=1, enabled=True, pixel_rect=(0, 0, 80, 80), render_target=target)
        right = SimpleNamespace(handle=2, enabled=False, pixel_rect=(80, 0, 80, 80), render_target=target)
        display = SimpleNamespace(viewports=[left, right], framebuffer_size=lambda: (160, 80))
        with pytest.raises(ValueError, match="Ambiguous"):
            widget_region(display, "portrait")
        assert widget_region(display, "portrait", document=first) == (4, 4, 20, 12)
        assert widget_region(display, b) == (20, 4, 36, 12)
        with pytest.raises(ValueError, match="different document"):
            widget_region(display, b, document=first)
        right.enabled = True
        with pytest.raises(ValueError, match="Ambiguous"):
            widget_region(display, a)
        assert widget_region(display, a, viewport=right) == (84, 4, 100, 12)
        render_pass.passthrough = True
        with pytest.raises(RuntimeError, match="No rendered"):
            widget_region(display, a)
    finally:
        tc_ui_document_destroy(first)
        tc_ui_document_destroy(second)
