import gc
import os
import weakref
from pathlib import Path

import pytest

from gui_input import key_down, pointer
from termin.gui_native import (
    SrgbColor,
    Constraints,
    CrossAxisAlignment,
    CursorIntent,
    tc_ui_document_destroy,
    DrawCommandType,
    DrawList,
    DrawListRenderer,
    EdgeInsets,
    EventResult,
    FontRole,
    FrameTimeModel,
    FrameTimelineModel,
    FrameTimelineSample,
    ImageFit,
    KeyCode,
    KeyEvent,
    KeyEventType,
    LayoutPolicy,
    ModifierFlag,
    Orientation,
    OverlayDismissReason,
    OverlayFlag,
    OverlayGeometry,
    OverlayPlacement,
    PaintContext,
    PhysicalInsets,
    Point,
    PresentationMetrics,
    PointerCancelReason,
    PointerEventType,
    Rect,
    RichTextModel,
    RichTextSegment,
    RichTextStyle,
    RootLayoutPolicy,
    ScrollBarPolicy,
    Size,
    StyleField,
    StyleOverride,
    StyleRole,
    StyleState,
    UniformTransform,
    TextureSampling,
    TextOverflow,
    TextWrapMode,
    Widget,
    WidgetFlag,
    WidgetLanguage,
    WidgetOwnerReloadPolicy,
    WidgetOwnership,
    build_python_showcase,
    has_widget_type,
    register_widget_type,
    registered_widget_types,
    tooltip_rect,
    unregister_widget_owner,
    unregister_widget_type,
    widget_type_info,
)


def test_presentation_metrics_project_to_python_document(document):
    identity = PresentationMetrics.identity(Size(800.0, 600.0))
    assert identity.valid
    assert identity.logical_viewport.width == pytest.approx(800.0)
    assert identity.logical_safe_rect.height == pytest.approx(600.0)
    assert identity.effective_font_scale == pytest.approx(1.0)

    metrics = PresentationMetrics(
        density_scale=2.0,
        font_scale=1.3,
        physical_extent=Size(1080.0, 1920.0),
        physical_safe_insets=PhysicalInsets(20.0, 40.0, 60.0, 80.0),
    )
    assert metrics.valid
    assert metrics.logical_viewport.width == pytest.approx(540.0)
    assert metrics.logical_safe_rect.x == pytest.approx(10.0)
    assert metrics.logical_safe_rect.width == pytest.approx(500.0)
    assert metrics.effective_font_scale == pytest.approx(2.6)
    logical_point = metrics.physical_to_logical_point(Point(90.0, 45.0))
    assert logical_point.x == pytest.approx(45.0)
    assert logical_point.y == pytest.approx(22.5)

    assert not document.has_presentation_metrics
    assert document.presentation_revision == 0
    assert document.root_layout_policy == RootLayoutPolicy.FullViewport
    document.presentation_metrics = metrics
    assert document.has_presentation_metrics
    assert document.presentation_metrics.density_scale == pytest.approx(2.0)
    assert document.presentation_layout_rect.width == pytest.approx(540.0)
    document.root_layout_policy = RootLayoutPolicy.SafeArea
    assert document.presentation_layout_rect.x == pytest.approx(10.0)
    assert document.presentation_layout_rect.height == pytest.approx(900.0)


def _bundled_font_path() -> Path:
    sdk_root = os.environ.get("TERMIN_SDK")
    if not sdk_root:
        pytest.fail("TERMIN_SDK must point to the SDK used by the native GUI tests")

    font_path = Path(sdk_root) / "share" / "termin" / "fonts" / "DroidSans.ttf"
    if not font_path.is_file():
        pytest.fail(f"Bundled native GUI test font is missing: {font_path}")
    return font_path


class DemoWidget(Widget):
    def __init__(self):
        self.paint_count = 0

    def paint(self, context):
        self.paint_count += 1
        context.push_clip(Rect(0.0, 0.0, 64.0, 32.0))
        context.fill_rect(Rect(1.0, 2.0, 30.0, 10.0), SrgbColor(0.1, 0.2, 0.3, 1.0))
        context.stroke_rect(Rect(2.0, 3.0, 40.0, 12.0), SrgbColor(0.2, 0.4, 0.6, 1.0), 1.5)
        context.draw_line(
            Point(4.0, 5.0),
            Point(6.0, 7.0),
            SrgbColor(0.8, 0.7, 0.6, 1.0),
            2.0,
        )
        context.draw_text("hello", Point(8.0, 9.0), 13.0, SrgbColor(0.9, 0.1, 0.2, 1.0))
        context.pop_clip()


def test_python_showcase_paints_content_and_exposes_focusable_editors(document):
    showcase = build_python_showcase(document)
    renderer = DrawListRenderer()
    assert renderer.set_default_font_path(str(_bundled_font_path()), 14)
    renderer.bind_text_measurer(document)

    document.layout_roots(Rect(0.0, 0.0, 800.0, 600.0))
    draw_list = DrawList()
    document.paint_roots(PaintContext(draw_list))

    assert showcase.root.stable_id == "python-showcase.root"
    labels = {command.text for command in draw_list.commands if command.type == DrawCommandType.Text}
    assert {"Save", "Scene 01 — UTF-8", "Camera", "Ready | Python native UI"} <= labels
    clips = 0
    saw_clip = False
    for command in draw_list.commands:
        if command.type == DrawCommandType.PushClip:
            saw_clip = True
            clips += 1
        elif command.type == DrawCommandType.PopClip:
            clips -= 1
            assert clips >= 0
    assert saw_clip and clips == 0
    assert showcase.widgets["list"].selected_indices == [1]
    assert showcase.widgets["tree"].visible_count == 3
    assert showcase.widgets["table"].model.row_count == 3
    assert showcase.widgets["frame_graph"].model.samples == pytest.approx([16.0, 16.8, 15.7, 18.2, 16.3])

    focus_order = []
    for _ in range(document.live_widget_count):
        if not document.focus_next():
            break
        focus_order.append(document.focused_widget)
    for name in ("text_input", "text_area"):
        assert showcase.widgets[name].handle in focus_order


def _rect(bounds):
    return bounds.x, bounds.y, bounds.width, bounds.height


def test_python_box_layout_policies_padding_spacing_and_limits(document):
    root = document.create_vstack("policy-root")
    fixed = document.create_label("Fixed")
    preferred = document.create_label("Preferred")
    flexible = document.create_label("Flexible")
    preferred.widget.preferred_size = Size(40.0, 40.0)

    root.set_layout_padding(EdgeInsets(10.0, 10.0, 10.0, 10.0))
    root.set_layout_spacing(5.0)
    root.set_layout_background(SrgbColor(0.1, 0.2, 0.3, 1.0))
    root.set_layout_border(SrgbColor(0.8, 0.8, 0.8, 1.0), 2.0)
    root.add_fixed_child(fixed, 30.0)
    root.add_preferred_child(preferred)
    root.add_flex_child(flexible, 2.0)
    assert root.set_child_extent_limits(flexible, 20.0, 120.0)
    assert document.add_root(root.handle)
    document.layout_roots(Rect(0.0, 0.0, 300.0, 200.0))

    assert _rect(fixed.widget.bounds) == pytest.approx((10, 10, 280, 30))
    assert _rect(preferred.widget.bounds) == pytest.approx((10, 45, 280, 40))
    assert _rect(flexible.widget.bounds) == pytest.approx((10, 90, 280, 100))

    draw_list = DrawList()
    document.paint_roots(PaintContext(draw_list))
    assert sum(command.type == DrawCommandType.FillRect for command in draw_list.commands) >= 1
    assert sum(command.type == DrawCommandType.StrokeRect for command in draw_list.commands) >= 1

    with pytest.raises(TypeError):
        fixed.append_child(
            document.create_label("invalid"), LayoutPolicy.Fixed, 10.0
        )


def test_python_box_layout_exact_placement_and_alignment(document):
    root = document.create_hstack("exact-root")
    first = document.create_spacer(Size(20.0, 10.0))
    second = document.create_spacer(Size(20.0, 20.0))
    root.set_padding(EdgeInsets(5.0, 4.0, 5.0, 6.0))
    root.set_spacing(2.0)
    root.set_cross_axis_alignment(CrossAxisAlignment.Center)
    root.add_child(first)
    root.add_child(second)
    assert root.set_child_placement(
        first, LayoutPolicy.Fixed, 30.0, 0.0, 0.0, 0.0, 0.0,
        CrossAxisAlignment.Start,
    )
    assert root.set_child_placement(
        second, LayoutPolicy.Flex, 0.0, 1.0, 0.0, 0.0, 0.0,
        CrossAxisAlignment.End,
    )
    assert document.add_root(root.handle)
    document.layout_roots(Rect(0.0, 0.0, 100.0, 60.0))

    assert root.widget.debug_name == "exact-root"
    assert first.widget.parent.handle == second.widget.parent.handle == root.handle
    assert root.orientation == Orientation.Horizontal
    assert root.cross_axis_alignment == CrossAxisAlignment.Center
    assert _rect(first.widget.bounds) == pytest.approx((5, 4, 30, 10))
    assert _rect(second.widget.bounds) == pytest.approx((37, 34, 58, 20))
    root.set_orientation(Orientation.Vertical)
    assert root.orientation == Orientation.Vertical


def test_python_typed_layout_and_basic_control_factories_disconnect_and_destroy(document):
    root = document.create_box_layout(horizontal=False, debug_name="typed-root")
    grid = document.create_grid_layout("typed-grid")
    flow = document.create_wrap_layout(Orientation.Horizontal, "typed-flow")
    panel = document.create_panel("typed-panel")
    label = document.create_label("before", "typed-label")
    flow_label = document.create_label("wrapped text", "flow-label")
    slider = document.create_slider(0.25)
    separator = document.create_separator(horizontal=True)
    spacer = document.create_spacer(Size(8.0, 6.0))
    swatch = document.create_swatch(SrgbColor(0.2, 0.4, 0.6, 1.0))

    label.text = "after"
    label.set_font_size(15.0)
    flow_label.set_wrap_mode(TextWrapMode.Word)
    flow_label.set_overflow(TextOverflow.Ellipsis)
    flow_label.set_max_lines(2)
    assert flow_label.wrap_mode == TextWrapMode.Word
    assert flow_label.overflow == TextOverflow.Ellipsis
    assert flow_label.max_lines == 2
    panel.set_fill(SrgbColor(0.1, 0.1, 0.1, 1.0))
    separator.set_thickness(2.0)
    grid.add_column(LayoutPolicy.Stretch)
    grid.add_row(LayoutPolicy.Fixed, 24.0)
    grid.add_child(label, 0, 0)
    flow.set_spacing(3.0)
    flow.set_line_spacing(4.0)
    flow.set_line_alignment(CrossAxisAlignment.Center)
    flow.add_child(flow_label)
    root.add_fixed_child(panel, 12.0)
    root.add_stretch_child(grid)
    root.add_fixed_child(flow, 24.0)
    root.add_fixed_child(slider, 20.0)
    root.add_fixed_child(separator, 2.0)
    root.add_fixed_child(spacer, 6.0)
    root.add_fixed_child(swatch, 10.0)
    assert document.add_root(root.handle)

    changed = []
    connection = slider.connect_changed(changed.append)
    slider.value = 0.75
    assert changed == pytest.approx([0.75])
    assert slider.disconnect_changed(connection)
    assert not slider.disconnect_changed(connection)
    slider.value = 0.5
    assert changed == pytest.approx([0.75])

    document.layout_roots(Rect(0.0, 0.0, 160.0, 120.0))
    assert label.text == "after"
    assert label.widget.parent.handle == grid.handle

    assert document.destroy_widget_recursive(root.handle)
    for typed in (
        root, grid, flow, panel, label, flow_label, slider, separator, spacer,
        swatch,
    ):
        assert not typed.widget.alive


def test_python_registered_widget_type_identity_lifetime_and_reload(document):
    type_name = "test.python.RegisteredWidget"
    created = []
    destroyed = []

    class RegisteredWidget(Widget):
        def __init__(self):
            created.append(self)

        def on_destroy(self):
            destroyed.append(self)

    assert unregister_widget_type(type_name)
    try:
        register_widget_type(type_name, RegisteredWidget, owner="test.python")
        assert has_widget_type(type_name)
        assert type_name in registered_widget_types()
        assert widget_type_info(type_name) == {
            "registered": True,
            "language": "python",
            "uiscript": False,
        }

        parent = document.create_registered_widget(type_name)
        child = document.create_registered_widget(type_name)
        stale_handle = parent.handle
        assert parent.append_child(child)
        assert len(created) == 2
        assert created[0].native.handle == parent.handle
        assert parent.type_name == type_name
        assert parent.native_language == WidgetLanguage.Python
        assert parent.ownership == WidgetOwnership.Owned
        registered_snapshot = document.inspect_snapshot()
        registered_data = next(item for item in registered_snapshot["widgets"] if item["handle"] == parent.handle)
        assert registered_data["type_name"] == type_name
        assert registered_data["native_language"] == WidgetLanguage.Python
        assert registered_data["ownership"] == WidgetOwnership.Owned

        with pytest.raises(RuntimeError, match="failed to register"):
            register_widget_type(type_name, RegisteredWidget, owner="replacement")

        assert unregister_widget_type(type_name)
        assert not parent.alive
        assert not child.alive
        assert not created[0].alive
        assert not created[1].alive
        assert destroyed == [created[1], created[0]]
        assert not has_widget_type(type_name)

        register_widget_type(type_name, RegisteredWidget, owner="test.python.reload")
        fresh = document.create_registered_widget(type_name)
        assert fresh.alive
        assert fresh.handle != stale_handle
        assert not parent.alive
    finally:
        assert unregister_widget_type(type_name)


def test_builtin_label_publishes_native_uiscript_factory_contract():
    assert widget_type_info("termin.gui.Label") == {
        "registered": True,
        "language": "cxx",
        "uiscript": True,
    }


def test_python_registered_widget_constructor_failure_rolls_back(document):
    type_name = "test.python.FailingRegisteredWidget"

    def fail_factory():
        raise RuntimeError("registered constructor failed")

    assert unregister_widget_type(type_name)
    try:
        register_widget_type(type_name, fail_factory, owner="test.python")
        with pytest.raises(RuntimeError, match="registered constructor failed"):
            document.create_registered_widget(type_name)
        assert document.live_widget_count == 0
    finally:
        assert unregister_widget_type(type_name)


def test_python_widget_owner_reload_invalidates_nested_trees_and_stale_refs(new_document):
    parent_type = "test.python.ReloadParent"
    sibling_type = "test.python.ReloadSibling"
    foreign_type = "test.python.ReloadForeignChild"
    destroyed = []

    class ReloadWidget(Widget):
        def __init__(self, label):
            self.label = label

        def on_destroy(self):
            destroyed.append(self.label)

    def factory(label):
        return lambda: ReloadWidget(label)

    for type_name in (parent_type, sibling_type, foreign_type):
        assert unregister_widget_type(type_name)
    parent_factory = factory("parent")
    sibling_factory = factory("sibling")
    foreign_factory = factory("foreign")
    parent_factory_ref = weakref.ref(parent_factory)
    sibling_factory_ref = weakref.ref(sibling_factory)
    try:
        register_widget_type(parent_type, parent_factory, owner="test.python.reload.owner")
        register_widget_type(sibling_type, sibling_factory, owner="test.python.reload.owner")
        register_widget_type(foreign_type, foreign_factory, owner="test.python.reload.foreign")
        del parent_factory
        del sibling_factory

        first_document = new_document()
        second_document = new_document()
        parent = first_document.create_registered_widget(parent_type)
        foreign_child = first_document.create_registered_widget(foreign_type)
        sibling = second_document.create_registered_widget(sibling_type)
        stale_parent_handle = parent.handle
        stale_foreign_handle = foreign_child.handle
        assert parent.append_child(foreign_child)

        assert unregister_widget_owner("test.python.reload.owner", WidgetOwnerReloadPolicy.Invalidate) == 2
        assert not parent.alive
        assert not foreign_child.alive
        assert not sibling.alive
        assert sorted(destroyed) == ["foreign", "parent", "sibling"]
        assert destroyed.index("foreign") < destroyed.index("parent")
        assert not has_widget_type(parent_type)
        assert not has_widget_type(sibling_type)
        assert has_widget_type(foreign_type)
        gc.collect()
        assert parent_factory_ref() is None
        assert sibling_factory_ref() is None

        fresh_foreign = first_document.create_registered_widget(foreign_type)
        assert fresh_foreign.handle != stale_foreign_handle
        replacement_factory = factory("replacement-parent")
        register_widget_type(parent_type, replacement_factory, owner="test.python.reload.owner")
        fresh_parent = first_document.create_registered_widget(parent_type)
        assert fresh_parent.handle != stale_parent_handle
        assert not parent.alive
    finally:
        unregister_widget_owner("test.python.reload.owner")
        unregister_widget_owner("test.python.reload.foreign")


def test_python_document_inspect_snapshot_is_neutral_and_independent(document):
    root = Widget()
    child = Widget()
    overlay = Widget()
    root_handle = document.adopt_root(root, "snapshot-root")
    child_handle = document.adopt(child, "snapshot-child")
    overlay_handle = document.adopt(overlay, "snapshot-overlay")
    assert root.native.append_child(child.native)
    root.bounds = Rect(0.0, 0.0, 100.0, 60.0)
    child.bounds = Rect(5.0, 6.0, 40.0, 20.0)
    root.native.subtree_transform = UniformTransform(Point(10.0, 20.0), 2.0)
    child.native.subtree_transform = UniformTransform(Point(3.0, 4.0), 0.5)
    child.focusable = True
    root.cursor_intent = CursorIntent.Hand
    assert document.set_focus(child_handle)
    assert document.set_pointer_capture(child_handle)
    assert document.show_overlay(
        overlay_handle,
        int(OverlayFlag.Tooltip | OverlayFlag.PointerTransparent),
    )

    snapshot = document.inspect_snapshot()
    assert snapshot["theme_revision"] == document.theme_revision
    assert snapshot["roots"] == [root_handle]
    assert snapshot["overlays"] == [
        {
            "handle": overlay_handle,
            "flags": int(OverlayFlag.Tooltip | OverlayFlag.PointerTransparent),
        }
    ]
    assert snapshot["interaction"]["focused"] == child_handle
    assert snapshot["interaction"]["pointer_capture"] == child_handle
    assert snapshot["interaction"]["cursor_intent"] == CursorIntent.Default
    assert "hovered" in snapshot["interaction"]
    assert "pressed" in snapshot["interaction"]

    by_handle = {item["handle"].index: item for item in snapshot["widgets"]}
    root_data = by_handle[root_handle.index]
    child_data = by_handle[child_handle.index]
    assert root_data["type_name"] == "PythonWidget"
    assert root_data["debug_name"] == "snapshot-root"
    assert root_data["parent"] is None
    assert root_data["children"] == [child_handle]
    assert root_data["cursor_intent"] == CursorIntent.Hand
    assert root_data["native_language"] == WidgetLanguage.Python
    assert root_data["ownership"] == WidgetOwnership.Owned
    assert child_data["parent"] == root_handle
    assert child_data["bounds"].x == 5.0
    assert child_data["bounds"].height == 20.0
    assert child_data["subtree_transform"].translation.x == 3.0
    assert child_data["subtree_transform"].scale == 0.5
    assert child_data["accumulated_transform"].translation.x == 16.0
    assert child_data["accumulated_transform"].translation.y == 28.0
    assert child_data["accumulated_transform"].scale == 1.0
    assert child_data["flags"] & int(WidgetFlag.Focusable)
    assert child_data["dirty_flags"] == child.native.dirty_flags

    assert document.destroy_widget_recursive(root_handle)
    assert not root.alive
    assert root_data["debug_name"] == "snapshot-root"
    assert root_data["children"] == [child_handle]


def test_python_registered_widget_document_serialization_round_trip_and_rollback(new_document):
    type_name = "test.python.SerializableWidget"
    created = []
    serializer_mode = {"invalid": False}

    class SerializableWidget(Widget):
        def __init__(self):
            self.value = -1
            created.append(self)

    def serialize_state(widget):
        if serializer_mode["invalid"]:
            return object()
        return {"value": widget.value, "nested": [True, None, 2.5, "state"]}

    def deserialize_state(widget, state):
        assert state["nested"] == [True, None, 2.5, "state"]
        widget.value = state["value"]

    assert unregister_widget_type(type_name)
    try:
        register_widget_type(
            type_name,
            SerializableWidget,
            owner="test.python.serialization",
            serialize_state=serialize_state,
            deserialize_state=deserialize_state,
        )
        source = new_document()
        parent = source.create_registered_widget(type_name)
        child = source.create_registered_widget(type_name)
        created[0].value = 41
        created[1].value = 82
        parent.stable_id = "serialization-root"
        parent.name = "Serializable Root"
        parent.debug_name = "serialization-debug"
        parent.bounds = Rect(1.0, 2.0, 300.0, 180.0)
        child.preferred_size = Size(70.0, 24.0)
        child.focusable = True
        child.enabled = False
        child.cursor_intent = CursorIntent.Crosshair
        child.style_role = StyleRole.Button
        assert parent.append_child(child)
        assert source.add_root(parent.handle)

        serialized = source.serialize()
        assert serialized["$schema"] == "termin.gui.document"
        assert serialized["version"] == 3
        assert serialized["widgets"][0]["type"] == type_name
        assert serialized["widgets"][0]["state"]["value"] == 41
        assert serialized["widgets"][0]["children"] == [1]
        assert serialized["roots"] == [0]

        restored = new_document()
        restored.restore(serialized)
        assert len(created) == 4
        assert created[2].value == 41
        assert created[3].value == 82
        assert created[2].native.stable_id == "serialization-root"
        assert created[2].native.name == "Serializable Root"
        assert created[2].native.debug_name == "serialization-debug"
        assert created[2].bounds.width == 300.0
        assert [item.handle for item in created[2].native.children] == [created[3].handle]
        assert created[3].native.parent.handle == created[2].handle
        assert created[3].native.preferred_size.width == 70.0
        assert created[3].focusable
        assert not created[3].enabled
        assert created[3].cursor_intent == CursorIntent.Crosshair
        assert created[3].native.style_role == StyleRole.Button
        restored_snapshot = restored.inspect_snapshot()
        assert restored_snapshot["roots"] == [created[2].handle]

        with pytest.raises(RuntimeError, match="failed to restore"):
            restored.restore(serialized)
        assert restored.live_widget_count == 2

        malformed = source.serialize()
        malformed["widgets"][0]["children"][0] = 0
        rejected = new_document()
        with pytest.raises(RuntimeError, match="failed to restore"):
            rejected.restore(malformed)
        assert rejected.live_widget_count == 0

        serializer_mode["invalid"] = True
        with pytest.raises(ValueError, match="serialized widget state"):
            source.serialize()
        assert source.live_widget_count == 2
    finally:
        assert unregister_widget_type(type_name)


def test_python_widget_paint_builds_draw_list(document):
    widget = DemoWidget()
    handle = document.adopt_root(widget, "DemoWidget")
    assert handle
    assert document.root_count == 1
    assert document.live_widget_count == 1

    draw_list = DrawList()
    paint_context = PaintContext(draw_list)
    document.paint_roots(paint_context)

    assert widget.paint_count == 1
    assert draw_list.command_count == 6

    clip, fill, stroke, line, text, pop = draw_list.commands
    assert clip.type == DrawCommandType.PushClip
    assert clip.rect.width == 64.0
    assert fill.type == DrawCommandType.FillRect
    assert fill.rect.x == 1.0
    assert fill.rect.width == 30.0
    assert fill.color.g == pytest.approx(0.2)
    assert stroke.type == DrawCommandType.StrokeRect
    assert stroke.rect.y == 3.0
    assert stroke.rect.height == 12.0
    assert stroke.color.b == pytest.approx(0.6)
    assert stroke.thickness == 1.5
    assert line.type == DrawCommandType.Line
    assert line.p0.x == 4.0
    assert line.p1.y == 7.0
    assert line.thickness == 2.0
    assert text.type == DrawCommandType.Text
    assert text.p0.x == 8.0
    assert text.p0.y == 9.0
    assert text.text == "hello"
    assert text.font_size == 13.0
    assert text.color.r == pytest.approx(0.9)
    assert pop.type == DrawCommandType.PopClip


def test_python_extended_draw_commands_copy_polyline_points():
    draw_list = DrawList()
    context = PaintContext(draw_list)
    white = SrgbColor(1.0, 1.0, 1.0, 1.0)
    points = [Point(1.0, 2.0), Point(3.0, 4.0), Point(5.0, 6.0)]

    context.fill_rounded_rect(Rect(0.0, 0.0, 20.0, 10.0), 3.0, white)
    context.stroke_rounded_rect(Rect(1.0, 1.0, 18.0, 8.0), 2.0, white, 1.5)
    context.fill_circle(Point(10.0, 10.0), 5.0, white, 20)
    context.stroke_circle(Point(10.0, 10.0), 6.0, white, 2.0, 24)
    context.draw_arc(Point(10.0, 10.0), 7.0, 0.25, 2.5, white, 1.0, 12)
    context.draw_polyline(points, white, 3.0)
    context.draw_text("snapshot", Point(1.0, 1.0), 12.0, white)
    points[1].x = 99.0

    commands = draw_list.commands
    draw_list.clear()
    assert [command.type for command in commands] == [
        DrawCommandType.FillRoundedRect,
        DrawCommandType.StrokeRoundedRect,
        DrawCommandType.FillCircle,
        DrawCommandType.StrokeCircle,
        DrawCommandType.Arc,
        DrawCommandType.Polyline,
        DrawCommandType.Text,
    ]
    assert commands[0].radius == 3.0
    assert commands[4].segments == 12
    assert commands[5].points[1].x == 3.0
    assert commands[6].text == "snapshot"


def test_python_uniform_transform_draw_commands_preserve_value():
    draw_list = DrawList()
    context = PaintContext(draw_list)
    transform = UniformTransform(Point(10.0, 20.0), 2.0)
    assert transform.valid
    context.push_uniform_transform(transform)
    context.fill_rect(Rect(1.0, 2.0, 3.0, 4.0), SrgbColor(1.0, 1.0, 1.0, 1.0))
    context.pop_transform()

    push, fill, pop = draw_list.commands
    assert push.type == DrawCommandType.PushUniformTransform
    assert push.transform.translation.x == 10.0
    assert push.transform.translation.y == 20.0
    assert push.transform.scale == 2.0
    assert fill.type == DrawCommandType.FillRect
    assert pop.type == DrawCommandType.PopTransform


def test_python_paint_exception_propagates(document):
    class FailingWidget(Widget):
        def paint(self, context):
            raise RuntimeError("paint failed")

    document.adopt_root(FailingWidget(), "FailingWidget")

    with pytest.raises(RuntimeError, match="paint failed"):
        document.paint_roots(PaintContext(DrawList()))


def test_python_widget_complete_vtable_and_common_state(document):
    class InteractiveWidget(Widget):
        def __init__(self):
            self.measured = []
            self.layouts = []
            self.pointer_events = []
            self.key_events = []
            self.text_events = []
            self.focus_events = []

        def measure(self, constraints):
            self.measured.append(constraints.max_size.width)
            return Size(80.0, 24.0)

        def layout(self, rect):
            assert self.bounds.x == rect.x
            assert self.bounds.width == rect.width
            self.layouts.append(rect.width)

        def pointer_event(self, event):
            self.pointer_events.append(event.type)
            return EventResult.Handled

        def key_event(self, event):
            self.key_events.append(event.key)
            return EventResult.Handled

        def text_event(self, text):
            self.text_events.append(text)
            return EventResult.Handled

        def focus_event(self, focused):
            self.focus_events.append(focused)

    widget = InteractiveWidget()
    handle = document.adopt_root(widget, "InteractiveWidget")
    widget.focusable = True
    widget.native.preferred_size = Size(80.0, 24.0)

    measured = widget.native.measure(Constraints(Size(), Size(100.0, 50.0)))
    assert measured.width == 80.0
    assert widget.measured == [100.0]
    document.layout_roots(Rect(5.0, 6.0, 100.0, 40.0))
    assert widget.layouts == [100.0]
    assert widget.bounds.x == 5.0
    assert widget.bounds.height == 40.0
    assert document.hit_test(20.0, 20.0) == handle

    assert pointer(document, PointerEventType.Down, 20.0, 20.0) == EventResult.Handled
    assert document.focused_widget == handle
    assert widget.pointer_events == [PointerEventType.Enter, PointerEventType.Down]
    assert widget.focus_events == [True]

    assert key_down(document, KeyCode.Enter) == EventResult.Handled
    assert document.dispatch_text_event("hello") == EventResult.Handled
    assert widget.key_events == [KeyCode.Enter]
    assert widget.text_events == ["hello"]


def test_python_pointer_cancel_is_mutation_safe_and_reasoned(document):
    events = []

    class CancelingWidget(Widget):
        def pointer_event(self, event):
            events.append((event.type, event.cancel_reason))
            if event.type == PointerEventType.Cancel:
                document.destroy_widget(self.handle)
            return EventResult.Handled

    widget = CancelingWidget()
    handle = document.adopt_root(widget, "canceling-widget")
    assert document.set_pointer_capture(handle)
    assert document.cancel_pointer_interaction(
        PointerCancelReason.HostCaptureLost
    )
    assert events == [
        (PointerEventType.Cancel, PointerCancelReason.HostCaptureLost)
    ]
    assert not document.is_alive(handle)
    assert not document.pointer_capture
    assert not document.pressed_widget


def test_python_routing_bubbles_and_survives_target_destroy(document):
    events = []

    class Parent(Widget):
        def pointer_event(self, event):
            events.append(("parent", event.type))
            return EventResult.Handled if event.type == PointerEventType.Down else EventResult.Ignored

    class SelfDestroyingChild(Widget):
        def pointer_event(self, event):
            events.append(("child", event.type))
            if event.type == PointerEventType.Down:
                document.destroy_widget(self.handle)
            return EventResult.Ignored

    parent = Parent()
    child = SelfDestroyingChild()
    parent_handle = document.adopt_root(parent, "parent")
    child_handle = document.adopt(child, "child")
    assert parent.native.append_child(child.native)
    parent.bounds = Rect(0.0, 0.0, 100.0, 40.0)
    child.bounds = Rect(0.0, 0.0, 100.0, 40.0)

    assert pointer(document, PointerEventType.Down, 10.0, 10.0) == EventResult.Handled
    assert events == [
        ("child", PointerEventType.Enter),
        ("child", PointerEventType.Down),
        ("parent", PointerEventType.Down),
    ]
    assert not document.is_alive(child_handle)
    assert document.pressed_widget == parent_handle


def test_python_cursor_intents_inherit_notify_and_reset(document):
    changes = []
    parent = Widget()
    child = Widget()
    document.adopt_root(parent, "cursor-parent")
    child_handle = document.adopt(child, "cursor-child")
    assert parent.native.append_child(child.native)
    parent.bounds = Rect(0.0, 0.0, 100.0, 40.0)
    child.bounds = Rect(0.0, 0.0, 100.0, 40.0)
    parent.cursor_intent = CursorIntent.Hand
    document.set_cursor_changed_handler(changes.append)

    pointer(document, PointerEventType.Move, 10.0, 10.0)
    assert document.cursor_intent == CursorIntent.Hand
    assert changes == [CursorIntent.Hand]

    child.cursor_intent = CursorIntent.Crosshair
    assert document.cursor_intent == CursorIntent.Crosshair
    child.cursor_intent = CursorIntent.Default
    assert document.cursor_intent == CursorIntent.Default
    child.cursor_intent = CursorIntent.Text
    child.visible = False
    assert document.cursor_intent == CursorIntent.Default
    assert changes[-1] == CursorIntent.Default

    child.visible = True
    pointer(document, PointerEventType.Move, 10.0, 10.0)
    assert document.cursor_intent == CursorIntent.Text
    document.destroy_widget(child_handle)
    assert document.cursor_intent == CursorIntent.Default

    document.set_cursor_changed_handler(None)
    previous_changes = changes.copy()
    parent.cursor_intent = CursorIntent.Move
    pointer(document, PointerEventType.Move, 10.0, 10.0)
    assert document.cursor_intent == CursorIntent.Move
    assert changes == previous_changes


def test_builtin_widgets_publish_semantic_cursor_intents(document):
    assert document.create_text_input().widget.cursor_intent == CursorIntent.Text
    assert document.create_text_area().widget.cursor_intent == CursorIntent.Text
    assert document.create_button().widget.cursor_intent == CursorIntent.Hand
    assert document.create_checkbox().widget.cursor_intent == CursorIntent.Hand
    assert document.create_canvas().widget.cursor_intent == CursorIntent.Inherit


def test_python_focus_events_and_tab_traversal(document):
    root = Widget()
    document.adopt_root(root, "root")
    focus_events = []
    handles = {}
    for name in ("first", "skipped", "third"):
        child = Widget()
        child.focus_event = lambda focused, label=name: focus_events.append((label, focused))
        handles[name] = document.adopt(child, name)
        assert root.native.append_child(child.native)
        child.focusable = True
        child.enabled = name != "skipped"

    assert document.focus_next()
    assert document.focused_widget == handles["first"]
    assert document.focus_next()
    assert document.focused_widget == handles["third"]
    assert key_down(document, KeyCode.Tab, modifiers=ModifierFlag.Shift) == EventResult.Handled
    assert document.focused_widget == handles["first"]
    assert focus_events == [
        ("first", True),
        ("first", False),
        ("third", True),
        ("third", False),
        ("first", True),
    ]


def test_python_key_event_normalizes_unregistered_platform_key_code():
    event = KeyEvent()
    event.raw_key = 61  # GLFW_KEY_EQUAL; valid platform key, absent from KeyCode.

    assert event.key == KeyCode.Unknown
    assert event.raw_key == 61

    event.key = KeyCode.Delete
    assert event.key == KeyCode.Delete
    assert event.raw_key == KeyCode.Delete.value


def test_python_overlay_order_dismissal_and_tooltip_placement(document):
    paint_order = []
    dismissals = []

    class OverlayWidget(Widget):
        def __init__(self, name):
            self.name = name

        def paint(self, context):
            paint_order.append(self.name)

        def overlay_dismissed(self, reason):
            dismissals.append(reason)

    root = OverlayWidget("root")
    popup = OverlayWidget("popup")
    tooltip = OverlayWidget("tooltip")
    document.adopt_root(root, "root")
    popup_handle = document.adopt(popup, "popup")
    tooltip_handle = document.adopt(tooltip, "tooltip")
    root.bounds = Rect(0.0, 0.0, 100.0, 80.0)
    popup.bounds = Rect(10.0, 10.0, 40.0, 30.0)
    tooltip.bounds = Rect(12.0, 12.0, 30.0, 20.0)
    assert document.show_overlay(
        popup_handle,
        int(OverlayFlag.DismissOnOutside),
    )
    assert document.show_overlay(tooltip_handle, int(OverlayFlag.Tooltip))
    assert document.overlay_count == 2
    assert document.hit_test(20.0, 20.0) == popup_handle

    document.paint(PaintContext(DrawList()))
    assert paint_order == ["root", "popup", "tooltip"]

    assert pointer(document, PointerEventType.Down, 90.0, 70.0) == EventResult.Handled
    assert dismissals == [OverlayDismissReason.Outside]
    assert document.overlay_count == 1

    placed = tooltip_rect(
        Rect(0.0, 0.0, 100.0, 80.0),
        Point(95.0, 75.0),
        Size(30.0, 20.0),
    )
    assert placed.x == 66.0
    assert placed.y == 56.0


def test_python_document_owned_overlay_layout_binding(document):
    class MeasuredOverlay(Widget):
        def measure(self, constraints):
            return Size(
                min(40.0, constraints.max_size.width),
                min(20.0, constraints.max_size.height),
            )

    anchor = Widget()
    overlay = MeasuredOverlay()
    anchor_handle = document.adopt_root(anchor, "anchor")
    overlay_handle = document.adopt(overlay, "overlay")
    anchor.bounds = Rect(10.0, 10.0, 60.0, 20.0)
    geometry = OverlayGeometry()
    geometry.placement = OverlayPlacement.AnchorBelow
    geometry.anchor = anchor_handle
    geometry.margin = 4.0
    geometry.match_anchor_width = True
    assert document.show_overlay_placed(
        overlay_handle,
        0,
        geometry,
        Rect(0.0, 0.0, 100.0, 80.0),
    )
    assert _rect(overlay.bounds) == (10.0, 30.0, 60.0, 20.0)

    anchor.bounds = Rect(50.0, 45.0, 40.0, 10.0)
    document.layout_roots(Rect(0.0, 0.0, 80.0, 60.0))
    assert _rect(overlay.bounds) == (4.0, 4.0, 72.0, 20.0)


def test_python_widget_tree_recursive_destroy_and_stale_refs(document):
    destroyed = []

    class TrackedWidget(Widget):
        def __init__(self, name):
            self.name = name

        def on_destroy(self):
            destroyed.append(self.name)

    parent = TrackedWidget("parent")
    child = TrackedWidget("child")
    parent_handle = document.adopt_root(parent, "parent")
    child_handle = document.adopt(child, "child")
    parent_ref = parent.native
    child_ref = child.native

    assert parent_ref.append_child(child_ref)
    assert parent_ref.children[0].handle == child_handle
    assert child_ref.parent.handle == parent_handle
    assert document.root_count == 1

    assert document.destroy_widget_recursive(parent_handle)
    assert destroyed == ["child", "parent"]
    assert not parent_ref.alive
    assert not child_ref.alive
    assert not document.is_alive(parent_handle)
    assert not document.is_alive(child_handle)
    with pytest.raises(RuntimeError, match="stale"):
        _ = child_ref.bounds


def test_document_retain_and_deleter_own_python_widget_lifetime(document):
    destroyed = []

    class RetainedWidget(Widget):
        def on_destroy(self):
            destroyed.append("destroyed")

    widget = RetainedWidget()
    weak_widget = weakref.ref(widget)
    handle = document.adopt(widget, "retained")
    native = widget.native
    del widget
    gc.collect()

    assert weak_widget() is not None
    assert native.alive
    assert document.destroy_widget(handle)
    gc.collect()
    assert weak_widget() is None
    assert destroyed == ["destroyed"]
    assert not native.alive


def test_explicit_document_destruction_invalidates_widget_refs(document):
    widget = Widget()
    document.adopt(widget, "document-child")
    native = widget.native
    assert native.alive

    tc_ui_document_destroy(document)
    assert not document.valid
    assert not native.alive
    assert not widget.alive
    with pytest.raises(RuntimeError, match="stale"):
        _ = native.visible


def test_python_base_widget_routes_canonical_children(document):
    class ChildWidget(Widget):
        def __init__(self):
            self.paint_count = 0
            self.pointer_events = []

        def paint(self, context):
            self.paint_count += 1

        def pointer_event(self, event):
            self.pointer_events.append(event.type)
            return EventResult.Handled

    parent = Widget()
    child = ChildWidget()
    document.adopt_root(parent, "parent")
    child_handle = document.adopt(child, "child")
    assert parent.native.append_child(child.native)
    parent.bounds = Rect(0.0, 0.0, 100.0, 100.0)
    child.bounds = Rect(10.0, 10.0, 40.0, 30.0)
    parent.mouse_transparent = True

    assert document.hit_test(20.0, 20.0) == child_handle
    draw_list = DrawList()
    document.paint_roots(PaintContext(draw_list))
    assert child.paint_count == 1

    assert pointer(document, PointerEventType.Down, 20.0, 20.0) == EventResult.Handled
    assert child.pointer_events == [PointerEventType.Enter, PointerEventType.Down]


def test_python_widget_rejects_double_adoption_without_false_destroy(new_document):
    destroyed = []

    class TrackedWidget(Widget):
        def on_destroy(self):
            destroyed.append("destroyed")

    first_document = new_document()
    second_document = new_document()
    widget = TrackedWidget()
    first_handle = first_document.adopt(widget, "tracked")

    with pytest.raises(RuntimeError, match="already adopted"):
        second_document.adopt(widget, "duplicate")

    assert destroyed == []
    assert widget.alive
    assert first_document.is_alive(first_handle)
    assert first_document.destroy_widget(first_handle)
    assert destroyed == ["destroyed"]

    second_handle = second_document.adopt(widget, "readopted")
    assert widget.alive
    assert second_document.is_alive(second_handle)


def test_style_override_fields_round_trip_preserves_existing_button_style(document):
    style = StyleOverride()
    assert style.fields == 0

    style.fields = StyleField.Foreground
    assert style.fields is StyleField.Foreground
    style.fields = 0
    assert style.fields == 0

    color_fields = StyleField.Foreground | StyleField.Background
    style.fields = int(color_fields)
    assert isinstance(style.fields, StyleField)
    assert style.fields == color_fields
    style.value.foreground = SrgbColor(1.0, 0.75, 0.0, 1.0)
    style.value.background = SrgbColor(0.25, 0.0, 0.0, 1.0)

    button = document.create_button("Apply").widget
    assert document.add_root(button.handle)
    button.style_override = style

    override = button.style_override
    override.fields |= StyleField.FontRole
    override.value.font_role = FontRole.Title
    button.style_override = override

    assert button.style_override.fields == color_fields | StyleField.FontRole
    resolved = button.resolve_style()
    assert resolved.font_role == FontRole.Title
    assert resolved.foreground.g == 0.75
    assert resolved.background.r == 0.25


def test_theme_style_inheritance_state_and_runtime_update(document):
    parent = Widget()
    child = Widget()
    document.adopt_root(parent, "style-parent")
    document.adopt(child, "style-child")
    assert parent.native.append_child(child.native)
    child.native.style_role = StyleRole.Button

    inherited = StyleOverride()
    inherited.fields = StyleField.FontSize | StyleField.Foreground
    inherited.flags = 1
    inherited.value.font_size = 19.0
    inherited.value.foreground = SrgbColor(1.0, 0.5, 0.25, 1.0)
    parent.native.style_override = inherited

    resolved = child.native.resolve_style()
    assert resolved.font_size == 19.0
    assert resolved.foreground.g == pytest.approx(0.5)

    local = StyleOverride()
    local.fields = StyleField.FontSize
    local.value.font_size = 23.0
    child.native.style_override = local
    resolved = child.native.resolve_style(int(StyleState.Hovered))
    assert resolved.font_size == 23.0
    assert resolved.background.r > 0.20

    initial_revision = document.theme_revision
    theme = document.theme
    theme.role(StyleRole.Button).base.font_size = 17.0
    theme.role(StyleRole.Button).base.background = SrgbColor(0.44, 0.2, 0.1, 1.0)
    child.native.clear_style_override()
    document.theme = theme
    assert document.theme_revision == initial_revision + 1
    assert child.native.resolve_style().font_size == 19.0
    assert child.native.resolve_style().background.r == pytest.approx(0.44)
    assert child.native.dirty_flags != 0


def test_default_theme_borders_are_opt_in(document):

    for role in (StyleRole.Generic, StyleRole.Panel, StyleRole.Label, StyleRole.Button):
        assert document.theme.role(role).base.border_width == 0.0, role
    for role in (StyleRole.Separator, StyleRole.Checkbox):
        assert document.theme.role(role).base.border_width == 1.0, role


def test_renderer_font_exposes_document_text_metrics(document):
    renderer = DrawListRenderer()
    assert renderer.set_default_font_path(str(_bundled_font_path()), 14)
    document.presentation_metrics = PresentationMetrics.identity(
        Size(800.0, 600.0)
    )
    renderer.bind_text_measurer(document)

    narrow = document.measure_text("iii", 18.0)
    wide = document.measure_text("WWW", 18.0)
    assert wide.width > narrow.width
    assert wide.line_height > 0.0

    del renderer
    gc.collect()
    assert document.measure_text("still alive", 14.0).width > 0.0


@pytest.fixture
def clipboard(document):
    entries = [""]
    document.set_clipboard_handlers(lambda: entries[-1], entries.append)
    return entries


def test_native_rich_text_model_view_wrap_selection_and_lifetime(document, clipboard):
    model = RichTextModel()
    model.set_html("<pre>A<br><span style='color:#50fa7b; font-weight:bold; font-style:italic'>B &amp; λ</span></pre>")
    assert model.text == "A\nB & λ"
    segment = model.lines[1][0]
    assert segment.style.bold
    assert segment.style.italic
    assert segment.style.color.g == pytest.approx(250 / 255.0)

    model.set_lines([[RichTextSegment("alpha beta gamma", RichTextStyle(SrgbColor(0.2, 0.8, 0.3, 1.0), True))]])
    renderer = DrawListRenderer()
    assert renderer.set_default_font_path(str(_bundled_font_path()), 14)
    renderer.bind_text_measurer(document)
    view = document.create_rich_text_view(model)
    assert document.add_root(view.handle)
    document.layout_roots(Rect(0.0, 0.0, 70.0, 60.0))
    assert view.visual_line_count > 1
    view.select_all()
    assert view.selected_text == "alpha beta gamma"
    assert document.set_focus(view.handle)
    assert key_down(document, KeyCode.C, modifiers=ModifierFlag.Ctrl) == EventResult.Handled
    assert clipboard[-1] == "alpha beta gamma"

    del model
    gc.collect()
    assert view.model.text == "alpha beta gamma"
    stale_handle = view.handle
    assert document.destroy_widget_recursive(view.handle)
    assert not view.widget.alive
    assert stale_handle == view.handle


def test_native_frame_time_graph_uses_bounded_injected_model(document):
    model = FrameTimeModel()
    model.max_samples = 3
    for sample in (10.0, 15.0, 20.0, 40.0):
        model.add_sample(sample)
    assert model.samples == [15.0, 20.0, 40.0]

    graph = document.create_frame_time_graph(model)
    assert graph.model is model
    assert graph.target_frame_ms == pytest.approx(1000 / 60)
    assert graph.warning_frame_ms == pytest.approx(1000 / 30)

    del model
    gc.collect()
    assert graph.model.samples == [15.0, 20.0, 40.0]
    with pytest.raises(ValueError, match="non-negative"):
        graph.model.add_sample(-1.0)


def test_native_frame_timeline_selection_follow_and_projection(document):
    model = FrameTimelineModel()
    model.set_samples([FrameTimelineSample(index, 16. + index, 5., max(0., index - 2.), 16., index == 8)
                       for index in range(1, 11)])
    timeline = document.create_frame_timeline(model)
    selected = []
    timeline.connect_selection_changed(selected.append)
    assert document.add_root(timeline.handle)
    document.layout_roots(Rect(0.0, 0.0, 300.0, 180.0))
    assert timeline.selected_id == 10
    timeline.window_size = 8
    timeline.scroll_offset = 2
    assert timeline.visible_range == [0, 8]
    assert timeline.select(4)
    assert timeline.selected_id == 4
    assert not timeline.follow_latest
    assert selected[-1] == 4
    timeline.follow_latest = True
    assert timeline.selected_id == 10

    model.set_samples([FrameTimelineSample(20, 20.0, 7.0, target_ms=16.0)])
    assert timeline.selected_id == 20
    with pytest.raises(ValueError, match="unique"):
        model.set_samples([FrameTimelineSample(1, 1.0, 1.0), FrameTimelineSample(1, 2.0, 1.0)])


@pytest.mark.parametrize(("create", "text", "selection"), [
    pytest.param(lambda doc, s: doc.create_text_input(s), "aé🙂b", "é🙂", id="input"),
    pytest.param(lambda doc, s: doc.create_text_area(s), "aé\nwide\n🙂z", "é\nwide\n", id="area"),
])
def test_editable_text_exchanges_utf8_with_python_clipboard(document, clipboard, create, text, selection):
    editor = create(document, text)
    changes = []
    editor.connect_changed(changes.append)
    assert document.add_root(editor.handle)
    assert document.set_focus(editor.handle)

    end = 1 + len(selection.encode())
    editor.select(1, end)
    assert editor.selected_text == selection
    assert key_down(document, KeyCode.X, modifiers=ModifierFlag.Ctrl) == EventResult.Handled
    assert clipboard[-1] == selection
    assert editor.text == text.replace(selection, "")
    assert editor.caret == 1
    assert key_down(document, KeyCode.V, modifiers=ModifierFlag.Ctrl) == EventResult.Handled
    assert editor.text == text
    assert editor.caret == end
    editor.text = ""
    assert changes == [text.replace(selection, ""), text, ""]


def test_single_line_input_submits_normalized_text(document, clipboard):
    editor = document.create_text_input("")
    submitted = []
    editor.connect_submitted(submitted.append)
    assert document.add_root(editor.handle)
    assert document.set_focus(editor.handle)
    assert editor.widget.dispatch_text_event("first\r\nsecond\nthird") == EventResult.Handled
    clipboard.append("\r\nnext\nline")
    assert key_down(document, KeyCode.V, modifiers=ModifierFlag.Ctrl) == EventResult.Handled
    assert key_down(document, KeyCode.Enter) == EventResult.Handled
    assert submitted == ["first second third next line"]


@pytest.mark.parametrize(
    ("factory", "text", "placeholder", "runtime_type"),
    [
        (lambda document, value: document.create_text_input(value),
         "scene-01", "Enter scene name", "termin.gui.TextInput"),
        (lambda document, value: document.create_text_area(value),
         "prompt\nline two", "Enter prompt", "termin.gui.TextArea"),
    ],
    ids=["input", "area"],
)
def test_native_editable_text_serialization_preserves_placeholder(
    new_document, factory, text, placeholder, runtime_type
):
    source = new_document()
    widget = factory(source, text)
    widget.placeholder = placeholder
    assert widget.placeholder == placeholder
    widget.widget.stable_id = "editable-text"
    assert source.add_root(widget.handle)

    serialized = source.serialize()
    assert serialized["widgets"][0]["type"] == runtime_type
    assert serialized["widgets"][0]["state"] == {
        "text": text,
        "placeholder": placeholder,
    }

    restored = new_document()
    restored.restore(serialized)
    assert restored.serialize() == serialized

    widget.placeholder = ""
    assert widget.placeholder == ""
    malformed = source.serialize()
    malformed["widgets"][0]["state"]["placeholder"] = 42
    rejected = new_document()
    with pytest.raises(RuntimeError, match="failed to restore"):
        rejected.restore(malformed)
    assert rejected.live_widget_count == 0


@pytest.mark.parametrize("icon", [False, True], ids=["button", "icon"])
def test_button_bindings_forward_primary_click_and_ignore_key_repeat(document, icon):
    button = document.create_icon_button("I") if icon else document.create_button("Apply")
    if not icon:
        button.set_text("Commit")
    button.widget.bounds = Rect(0., 0., 80., 28.)
    clicks = []
    button.connect_clicked(lambda: clicks.append(True))
    for kind in (PointerEventType.Down, PointerEventType.Up):
        assert pointer(button.widget, kind, 4., 4.) == EventResult.Handled
    assert clicks == [True]

    key = KeyEvent()
    key.type = KeyEventType.Down
    key.key = KeyCode.Enter
    assert button.widget.dispatch_key_event(key) == EventResult.Handled
    key.repeat = True
    assert button.widget.dispatch_key_event(key) == EventResult.Handled
    assert clicks == [True, True]


def test_group_replacement_detaches_old_child_and_invalidates_current_wrapper(document):
    group = document.create_group_box("Rendering")
    old, new = document.create_panel(), document.create_panel()
    group.title = "Display"
    group.set_padding(EdgeInsets(8., 6., 10., 12.))
    group.set_background(SrgbColor(0.1, 0.2, 0.3, 1.))
    group.set_border(SrgbColor(0.8, 0.9, 1., 1.), 2.)
    group.set_content(old)
    group.set_content(new)
    assert group.title == "Display"
    assert group.content_handle == new.handle
    assert old.widget.parent is None
    group.widget.layout(Rect(0., 0., 180., 120.))
    assert _rect(new.widget.bounds) == pytest.approx((8, 36, 162, 72))

    assert document.destroy_widget_recursive(group.handle)
    assert old.widget.alive and not new.widget.alive
    with pytest.raises(RuntimeError, match="stale"):
        _ = group.title


def test_scroll_area_reports_both_offsets_until_disconnected(document):
    scroll = document.create_scroll_area()
    content = document.create_vstack()
    content.widget.preferred_size = Size(200., 300.)
    scroll.set_content(content)
    scroll.set_scroll_axes(False, True)
    scroll.set_scrollbar_policy(ScrollBarPolicy.Hidden, ScrollBarPolicy.Always)
    scroll.widget.layout(Rect(0., 0., 100., 80.))
    assert scroll.content_handle == content.handle
    assert not scroll.horizontal_scroll_enabled and scroll.vertical_scroll_enabled
    assert not scroll.horizontal_scrollbar_visible and scroll.vertical_scrollbar_visible
    assert (scroll.content_size.width, scroll.content_size.height) == (100., 300.)

    changes = []
    connection = scroll.connect_changed(lambda x, y: changes.append((x, y)))
    scroll.scroll_x = 48.
    scroll.scroll_y = 96.
    assert (scroll.scroll_x, scroll.scroll_y) == (0., 96.)
    assert content.widget.bounds.y == -96.
    assert scroll.disconnect_changed(connection)
    scroll.scroll_y = 48.
    scroll.ensure_visible(content.widget)
    assert changes == [(0., 96.)]


def test_tabs_forward_selection_after_page_removal(document):
    tabs = document.create_tab_view()
    first = document.create_panel()
    changes = []
    tabs.connect_selection_changed(changes.append)
    tabs.add_page("First", first)
    tabs.add_page("Second", document.create_panel())
    assert tabs.page_handle(0) == first.handle
    tabs.selected_index = 1
    tabs.set_page_title(1, "Renamed")
    assert tabs.page_title(1) == "Renamed"
    assert tabs.remove_page(1)
    assert tabs.page_count == 1
    assert tabs.selected_index == 0
    assert changes == [1, 0]


def test_splitter_binds_both_panes_and_fraction(document):
    splitter = document.create_splitter(True, "split")
    first, second = document.create_panel(), document.create_panel()
    splitter.set_first(first)
    splitter.set_second(second)
    splitter.set_min_extents(40., 50.)
    splitter.set_divider_thickness(6.)
    splitter.split_fraction = 0.25
    splitter.widget.layout(Rect(0., 0., 200., 80.))
    assert splitter.divider_thickness == 6.
    assert splitter.split_fraction == 0.25
    assert (first.widget.bounds.width, second.widget.bounds.width) == pytest.approx((48.5, 145.5))


def test_checkbox_reports_boolean_values(document):
    checkbox = document.create_checkbox(True)
    changes = []
    checkbox.connect_changed(changes.append)
    checkbox.checked = False
    assert checkbox.checked is False
    assert changes == [False]


def test_numeric_control_bindings_forward_changes_and_exceptions(document):
    spin = document.create_spin_box(2.)
    spin.set_range(-5., 5.)
    spin.step = 0.5
    spin.decimals = 1
    slider = document.create_slider_edit(0.25)
    slider.set_range(0., 1.)
    slider.set_step(0.05)
    slider.label = "Exposure"
    slider.widget.layout(Rect(0., 0., 300., 52.))
    assert [child.handle for child in slider.widget.children] == [slider.slider_handle, slider.spin_box_handle]

    for control, value, error in [(spin, 3.5, ValueError), (slider, 0.5, RuntimeError)]:
        changes = []
        control.connect_changed(changes.append)
        control.value = value
        assert control.value == pytest.approx(value)
        assert changes == pytest.approx([value])

        def fail(_value, exception=error):
            raise exception("numeric callback failed")

        control.connect_changed(fail)
        with pytest.raises(error, match="numeric callback failed"):
            control.value = 1.


def test_combo_callback_receives_index_and_text_and_propagates_errors(document):
    combo = document.create_combo_box()
    combo.add_item("First")
    combo.add_item("Second")
    changes = []
    combo.connect_changed(lambda index, text: changes.append((index, text)))
    combo.selected_index = 1
    assert combo.item_count == 2
    assert combo.item_text(1) == combo.selected_text == "Second"
    assert changes == [(1, "Second")]

    def fail(_index, _text):
        raise LookupError("combo callback failed")

    combo.connect_changed(fail)
    with pytest.raises(LookupError, match="combo callback failed"):
        combo.selected_index = 0


def test_native_image_and_progress_properties(document):
    image = document.create_image_widget()
    assert image.intrinsic_size.width == 64.
    assert image.fit == ImageFit.Contain
    image.set_preserve_aspect(False)
    assert image.fit == ImageFit.Stretch
    image.fit = ImageFit.Cover
    assert image.fit == ImageFit.Cover

    progress = document.create_progress_bar(0.25)
    assert progress.value == 0.25
    progress.value = 0.75
    assert progress.value == 0.75


def test_canvas_forwards_pointer_coordinates_and_unsets_python_painter(document):
    canvas = document.create_canvas()
    canvas.widget.bounds = Rect(0.0, 0.0, 160.0, 100.0)
    assert canvas.fit_mode
    assert canvas.zoom == pytest.approx(1.0)
    assert canvas.texture_sampling == TextureSampling.Linear
    canvas.texture_sampling = TextureSampling.Nearest
    assert canvas.texture_sampling == TextureSampling.Nearest
    zooms = []
    points = []
    canvas.connect_zoom_changed(zooms.append)
    canvas.connect_pointer_input(lambda point, _event: points.append(point))
    canvas.set_zoom(2.0, Point(80.0, 50.0))
    assert not canvas.fit_mode
    assert zooms == [pytest.approx(2.0)]
    assert pointer(canvas.widget, PointerEventType.Move, 80.0, 50.0) == EventResult.Handled
    assert points[-1].x == pytest.approx(80.0)
    assert points[-1].y == pytest.approx(50.0)
    canvas.clear_texture()
    paints = []

    def paint_overlay(context):
        paints.append(True)
        context.draw_line(
            Point(0.0, 0.0),
            Point(10.0, 10.0),
            SrgbColor(1.0, 0.0, 0.0, 1.0),
            1.0,
        )

    canvas.set_paint_callback(paint_overlay)
    draw_list = DrawList()
    canvas.widget.paint(PaintContext(draw_list))
    assert paints == [True]
    assert [command.type for command in draw_list.commands] == [
        DrawCommandType.FillRect,
        DrawCommandType.PushClip,
        DrawCommandType.Line,
        DrawCommandType.PopClip,
    ]
    canvas.set_paint_callback(None)
    canvas.set_paint_callback(None)
    canvas.widget.paint(PaintContext(DrawList()))
    assert paints == [True]
