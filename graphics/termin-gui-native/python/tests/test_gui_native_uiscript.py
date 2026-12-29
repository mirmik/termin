from pathlib import Path

import pytest

from gui_input import pointer
from termin.gui_native import (
    DrawCommandType,
    DrawList,
    GridLayout,
    LayoutLength,
    LengthMode,
    PaintContext,
    PointerEventType,
    Rect,
    ScrollBarPolicy,
    Size,
    TextArea,
    TextInput,
    TextOverflow,
    TextWrapMode,
    TouchTargetPolicy,
    UiDocumentAsset,
    UiScriptError,
    UiScriptLoader,
    WidgetLayoutSpec,
)


TOOLBAR = """
uiscript: 2
root:
  type: termin.gui.OverlayLayout
  name: overlay
  layout: {width: fill, height: fill}
  children:
    - type: termin.gui.HStack
      children:
        - type: termin.gui.IconButton
          name: inspect_btn
          icon: I
          tooltip: Inspect
          size: 26
          active_color: [0.2, 0.5, 0.8, 0.95]
"""
TOOLBAR_TYPES = ["termin.gui.OverlayLayout", "termin.gui.HStack", "termin.gui.IconButton"]
REPLACEMENT = TOOLBAR.replace("inspect_btn", "replacement_btn")
INVALID = TOOLBAR.replace("layout:", "unknown_property:")


def test_generic_layout_spec_has_matching_python_and_uiscript_values():
    spec = WidgetLayoutSpec()
    assert spec.width.mode == LengthMode.Auto
    spec.width = LayoutLength(LengthMode.Percent, 0.5)
    spec.min_width = 100
    spec.touch_target_policy = TouchTargetPolicy.LayoutMinimum
    spec.minimum_touch_target = Size(48, 44)

    source = """
uiscript: 2
root:
  type: termin.gui.Panel
  layout: {width: 50%, min_width: 100, minimum_touch_target: [48, 44]}
"""
    with UiScriptLoader().load_string(source) as loaded:
        snapshot = loaded.document.inspect_snapshot()["widgets"][0]["layout_spec"]
        for layout in (spec, loaded.root.widget.layout_spec, snapshot):
            assert layout.width.mode == LengthMode.Percent
            assert layout.width.value == pytest.approx(0.5)
            assert layout.min_width == 100
            assert layout.touch_target_policy == TouchTargetPolicy.LayoutMinimum
            resolved = layout.resolve_size(Size(20, 10), Size(320, 200), True, True)
            assert (resolved.width, resolved.height) == pytest.approx((160, 44))


def test_uiscript_nested_properties_and_typed_widget_access():
    source = """
uiscript: 2
root:
  type: termin.gui.ScrollArea
  horizontal_scroll: false
  vertical_scrollbar: always
  children:
    - type: termin.gui.GridLayout
      name: grid
      columns: [{policy: flex, value: 2, min_extent: 30}]
      rows: [{policy: stretch, min_extent: 120}]
      children:
        - type: termin.gui.WrapLayout
          name: flow
          row: 0
          column: 0
          spacing: 3
          line_spacing: 4
          children:
            - type: termin.gui.Label
              name: text
              text: adaptive label
              wrap: word
              overflow: ellipsis
              max_lines: 2
"""
    with UiScriptLoader().load_string(source) as loaded:
        scroll = loaded.root.public
        assert not scroll.horizontal_scroll_enabled
        assert scroll.vertical_scrollbar_policy == ScrollBarPolicy.Always
        grid = loaded.widgets["grid"]
        assert isinstance(grid.public, GridLayout)
        assert grid.properties["columns"] == [{"policy": "flex", "value": 2, "min_extent": 30}]
        flow = loaded.named("flow")
        assert (flow.spacing, flow.line_spacing) == (3, 4)
        label = loaded.named("text")
        assert (label.wrap_mode, label.overflow, label.max_lines) == (TextWrapMode.Word, TextOverflow.Ellipsis, 2)


def test_uiscript_responsive_variants_update_existing_python_references():
    loader = UiScriptLoader()
    description = loader.parser.parse("""
uiscript: 2
root:
  type: termin.gui.BoxLayout
  padding: 2
  variants:
    - when: {max_width: 600}
      set: {padding: 7}
  children:
    - type: termin.gui.Panel
      name: content
      variants:
        - when: {orientation: landscape}
          set: {visible: false}
""")
    variant, = description.root.variants
    assert variant.selector == {"max_width": 600}
    assert variant.overrides == {"padding": 7}

    with loader.materialize(description) as loaded:
        root = loaded.root.widget
        content = loaded.named("content").widget
        loaded.document.layout_roots(Rect(0, 0, 599, 800))
        assert content.visible and content.bounds.x == 7
        loaded.document.layout_roots(Rect(0, 0, 800, 600))
        assert not content.visible
        loaded.document.layout_roots(Rect(0, 0, 620, 800))
        assert content.visible and content.bounds.x == 2
        assert loaded.root.widget.handle == root.handle
        assert loaded.named("content").widget.handle == content.handle


@pytest.mark.parametrize(("source", "message"), [
    ("root: {type: termin.gui.Panel}", r"document\.uiscript: expected dialect version 2"),
    ("uiscript: 1\nroot: {type: termin.gui.Panel}", "expected dialect version 2"),
    ("uiscript: 2\nroot: {type: termin.gui.Mystery}", "unknown registered widget type"),
    (TOOLBAR.replace("inspect_btn", "overlay"), "duplicate widget name 'overlay'"),
], ids=["missing-version", "old-version", "unknown-type", "duplicate-name"])
def test_uiscript_parser_translates_native_diagnostics(source, message):
    with pytest.raises(UiScriptError, match=message):
        UiScriptLoader().parser.parse(source)


def test_uiscript_reload_replaces_only_the_loaded_tree(document):
    loader = UiScriptLoader()
    existing = document.create_panel()
    assert document.add_root(existing.handle)
    with loader.load_string(TOOLBAR, document=document) as loaded:
        description = loaded.description
        assert description.version == 2
        assert description.type_dependencies == TOOLBAR_TYPES
        assert description.root.properties["layout"]["width"] == "fill"
        button = description.root.children[0].children[0]
        assert button.name == "inspect_btn"
        assert button.properties["tooltip"] == "Inspect"

        old_root = loaded.root.widget
        assert old_root.stable_id == "overlay"
        assert old_root.layout_spec.width.mode == LengthMode.Fill
        inspect = loaded.named("inspect_btn")
        assert inspect.tooltip == "Inspect"
        assert inspect.widget.preferred_size.width == 26
        assert loaded.widgets["inspect_btn"].properties["active_color"] == pytest.approx([0.2, 0.5, 0.8, 0.95])

        with pytest.raises(UiScriptError, match=r"unsupported termin\.gui\.OverlayLayout property"):
            loader.reload(loaded, INVALID)
        assert old_root.alive and inspect.widget.alive
        assert (document.live_widget_count, document.root_count) == (4, 2)

        with loader.reload(loaded, REPLACEMENT) as replacement:
            assert not old_root.alive
            assert replacement.named("replacement_btn").widget.alive
            assert (document.live_widget_count, document.root_count) == (4, 2)
        replacement.close()  # Closing an already released tree is safe.
    assert existing.widget.alive
    assert (document.live_widget_count, document.root_count) == (1, 1)


@pytest.mark.parametrize("wrapper", [TextInput, TextArea])
def test_uiscript_editable_text_lookup_returns_typed_wrapper(wrapper):
    source = f"""
uiscript: 2
root:
  type: termin.gui.{wrapper.__name__}
  name: editor
  text: initial
  placeholder: Enter value
"""
    with UiScriptLoader().load_string(source) as loaded:
        editor = loaded.named("editor")
        assert isinstance(editor, wrapper)
        assert editor.text == "initial"
        assert editor.placeholder == "Enter value"


def test_uiscript_icon_button_materializes_visual_states():
    source = """
uiscript: 2
root:
  type: termin.gui.IconButton
  name: stateful
  background_color: [0.1, 0.2, 0.3, 1]
  hover_color: [0.2, 0.3, 0.4, 1]
  active_color: [0.3, 0.4, 0.5, 1]
  size: 32
"""

    def background(document):
        draw_list = DrawList()
        document.paint_roots(PaintContext(draw_list))
        fill, = [c for c in draw_list.commands if c.type == DrawCommandType.FillRoundedRect]
        return fill.color.r, fill.color.g, fill.color.b, fill.color.a

    with UiScriptLoader().load_string(source) as loaded:
        document = loaded.document
        document.layout_roots(Rect(0, 0, 32, 32))
        assert background(document) == pytest.approx((0.1, 0.2, 0.3, 1.0))
        pointer(document, PointerEventType.Move, 8, 8)
        assert background(document) == pytest.approx((0.2, 0.3, 0.4, 1.0))
        loaded.named("stateful").active = True
        assert background(document) == pytest.approx((0.3, 0.4, 0.5, 1.0))


def test_ui_document_asset_reload_transfers_document_ownership_to_one_instance():
    compiled = UiDocumentAsset.compile_source_json("test-native-ui", "Test native UI", "UI/test.uiscript", TOOLBAR)
    asset = UiDocumentAsset.declare_compiled_json(compiled, expected_uuid="test-native-ui")
    try:
        assert asset.valid and asset.handle.valid
        assert asset.uuid == "test-native-ui"
        assert asset.source_identity == "UI/test.uiscript"
        assert asset.type_dependencies == TOOLBAR_TYPES
        with asset.instantiate() as first, asset.instantiate() as second:
            document = first.document
            old_root = first.root.widget
            assert not asset.reload_source(INVALID)
            assert asset.revision == 1 and old_root.alive
            assert asset.reload_source(REPLACEMENT)
            assert asset.revision == 2
            with asset.reload_instance(first) as replacement:
                first.close()
                assert document.valid and not old_root.alive
                assert replacement.named("replacement_btn").widget.alive
            assert not document.valid
            assert second.named("inspect_btn").widget.alive
    finally:
        removed = asset.remove()
    assert removed and not asset.valid


def test_ui_document_asset_diagnostics_include_source_identity():
    with pytest.raises(UiScriptError, match=r"UI/broken\.uiscript"):
        UiDocumentAsset.compile_source_json(
            "broken-native-ui", "Broken native UI", "UI/broken.uiscript", "uiscript: 2\nroot: {type: termin.gui.Missing}"
        )


def test_editor_camera_uiscript_anchors_controls_and_leaves_viewport_interactive():
    root = Path(__file__).resolve().parents[4]
    script = root / "engine/termin-stdlib/python/termin/stdlib/resources/uiscript/editor_camera_ui.uiscript"
    with UiScriptLoader().load(script) as loaded:
        debug = loaded.named("debug_geometry_btn").widget
        ortho = loaded.named("ortho_btn").widget
        assert debug.stable_id == "debug_geometry_btn"
        assert ortho.stable_id == "ortho_btn"
        for x, y, width, height in [(0, 0, 800, 600), (5, 7, 1000, 700)]:
            loaded.document.layout_roots(Rect(x, y, width, height))
            assert (debug.bounds.x, debug.bounds.y) == pytest.approx((x + 10, y + 10))
            assert (debug.bounds.width, debug.bounds.height) == pytest.approx((116, 28))
            assert (ortho.bounds.x + ortho.bounds.width, ortho.bounds.y) == pytest.approx((x + width - 10, y + 10))
            assert loaded.document.hit_test(ortho.bounds.x + 13, ortho.bounds.y + 13) == ortho.handle
            assert not loaded.document.hit_test(x + width / 2, y + height / 2).valid
