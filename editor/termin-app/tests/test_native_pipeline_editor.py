import json

import pytest

from termin.base import MouseButton
from termin.bootstrap import bootstrap_player
from termin.editor_core import pipeline_editor_model
from termin.editor_core.pipeline_editor_model import PipelineEditorController
from termin.editor_core.pipeline_inspector_model import PipelineInspectorController
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.pipeline_editor import build_native_pipeline_editor
from termin.editor_native.ui_host import resolve_native_ui_font
from termin.gui_native import (
    DrawCommandType,
    DrawList,
    DrawListRenderer,
    EventResult,
    KeyCode,
    KeyEvent,
    KeyEventType,
    PaintContext,
    PointerEvent,
    PointerEventType,
    PresentationMetrics,
    Rect,
    Size,
    tc_ui_document_create,
    tc_ui_document_destroy,
)
from termin.nodegraph.cpp_view import CppNodeGraphView
from termin.render_components import material_pass


@pytest.fixture
def editor(tmp_path):
    bootstrap_player()
    document = tc_ui_document_create()
    document.presentation_metrics = PresentationMetrics.identity(Size(1280.0, 800.0))
    renderer = DrawListRenderer()
    assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
    renderer.bind_text_measurer(document)

    def viewport():
        return Rect(0.0, 0.0, 1280.0, 800.0)

    def request_render():
        pass

    view = build_native_pipeline_editor(
        document,
        PipelineEditorController(),
        dialog_service=NativeDialogService(document, viewport=viewport, request_render=request_render),
        viewport=viewport,
        request_render=request_render,
        default_directory=tmp_path,
    )
    try:
        view.show()
        yield view
    finally:
        view.close()
        tc_ui_document_destroy(document)


def _layout(editor):
    editor.document.layout_roots(editor.viewport())


def _parameter_key(editor, node_id, name, key):
    parameter = editor.graph_view.parameter_widget(node_id, name)
    assert parameter is not None and parameter.bounds_in_document.width > 0
    assert editor.document.set_focus(parameter.handle)
    event = KeyEvent()
    event.type = KeyEventType.Down
    event.key = key
    assert editor.document.dispatch_key_event(event) == EventResult.Handled
    return parameter


def _pointer(editor, phase, world, button=MouseButton.LEFT):
    event = PointerEvent()
    event.type = phase
    event.x, event.y = editor.graph_view.world_to_screen(*world)
    event.button = button.value
    assert editor.document.dispatch_pointer_event(event) == EventResult.Handled


def _context_commands(editor, world):
    _pointer(editor, PointerEventType.Down, world, MouseButton.RIGHT)
    assert editor.context_menu.open
    return {command.data.stable_id for command in editor.context_model.commands}


def test_native_pipeline_editor_routes_connections_and_context_after_load(editor, tmp_path):
    path = tmp_path / "xr.pipeline"
    nodes = [
        {
            "type": "XR Multiview Target", "node_type": "external_xr_multiview_fbo",
            "x": -360, "y": -180, "width": 180, "height": 66,
        },
        {"type": "Multiview FBO Split", "node_type": "multiview_fbo_split", "x": 40, "y": -180},
    ]
    path.write_text(json.dumps({"uuid": "xr-pipeline", "nodes": nodes, "connections": []}))
    graph_controller = editor.controller.graph_controller
    validator = graph_controller.validator
    inspector = PipelineInspectorController(editor.controller, open_editor=editor.refresh)
    assert inspector.set_target(None, file_path=str(path)).available
    inspector.edit()
    _layout(editor)
    assert editor.dialog.open
    assert isinstance(editor.graph_view, CppNodeGraphView)
    assert editor.graph_view.controller is graph_controller
    assert graph_controller.validator is validator
    assert graph_controller.graph is editor.controller.graph
    assert editor.path_label.text == str(path)

    graph = graph_controller.graph
    source, target = graph.nodes.values()
    start = (source.x + source.width, source.y + 36)
    end = (target.x, target.y + 36)
    _pointer(editor, PointerEventType.Down, start)
    _pointer(editor, PointerEventType.Move, end)
    _pointer(editor, PointerEventType.Up, end)
    edge, = graph.edges.values()
    assert (edge.src_node_id, edge.src_socket, edge.dst_node_id, edge.dst_socket) == (
        source.id, "fbo", target.id, "fbo",
    )

    assert {"rename-node", "delete-node"} <= _context_commands(editor, (-300, -168))
    editor.context_menu.dismiss()
    assert "delete-edge" in _context_commands(editor, ((start[0] + end[0]) / 2, start[1]))
    editor.context_menu.dismiss()
    editor.save()
    saved = json.loads(path.read_text())
    assert saved["uuid"] == "xr-pipeline"
    assert (saved["nodes"][0]["width"], saved["nodes"][0]["height"]) == (180, 66)
    assert saved["connections"] == [
        {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "fbo"},
    ]

    editor.execute_context("delete-edge")
    assert not graph.edges
    assert "add-pipeline-output" in _context_commands(editor, (-175, 70))
    editor.context_menu.dismiss()
    editor.execute_context("add-pipeline-output")
    added, = [node for node in graph.nodes.values() if node.kind == "pipeline_output"]
    assert (added.x, added.y) == pytest.approx((-175, 70))


def test_native_pipeline_editor_can_edit_bloom_mip_levels(editor, tmp_path):
    path = tmp_path / "bloom.pipeline"
    path.write_text(json.dumps({"nodes": [{"type": "BloomPass"}], "connections": []}))
    editor.load(path)
    _layout(editor)
    assert editor.controller.graph.nodes["node_0"].params["mip_levels"] == 5
    _parameter_key(editor, "node_0", "mip_levels", KeyCode.Up)
    assert editor.controller.graph.nodes["node_0"].params["mip_levels"] == 6


def test_native_pipeline_editor_edits_and_preserves_pass_list(editor, tmp_path):
    path = tmp_path / "debug.pipeline"
    source = {
        "uuid": "debug-pipeline-uuid",
        "name": "Debug",
        "pipeline_specs": [],
        "passes": [
            {"type": "UIWidgetPass", "pass_name": "UI", "data": {"include_internal_entities": True}},
            {"type": "MaterialPass", "pass_name": "Effect", "data": {"material": {"type": "none"}}},
        ],
    }
    path.write_text(json.dumps(source))
    editor.load(path)
    _layout(editor)
    draw_list = DrawList()
    editor.document.paint(PaintContext(draw_list))
    assert DrawCommandType.Text in [command.type for command in draw_list.commands]

    graph = editor.controller.graph
    assert graph.nodes["node_1"].params["material"] == ""
    graph_events = []
    editor.controller.graph_changed.connect(graph_events.append)
    checkbox = _parameter_key(editor, "node_0", "include_internal_entities", KeyCode.Enter)
    assert graph.nodes["node_0"].params["include_internal_entities"] is False
    assert graph_events == [graph]
    editor.save()
    source["passes"][0]["data"]["include_internal_entities"] = False
    assert json.loads(path.read_text()) == source

    editor.load(path)
    assert not checkbox.alive
    _layout(editor)
    replacement = editor.graph_view.parameter_widget("node_0", "include_internal_entities")
    assert replacement is not None and replacement.alive
    assert editor.controller.graph.nodes["node_0"].params["include_internal_entities"] is False
    root = editor.document.ref(editor.graph_view.root_handle)
    editor.close()
    assert editor.graph_view.closed
    assert not root.alive and not replacement.alive
    assert not editor.document.is_alive(editor.dialog.handle)
    assert not editor.document.is_alive(editor.context_menu.handle)


def test_native_pipeline_editor_refreshes_material_input_portals(editor, monkeypatch):
    monkeypatch.setattr(pipeline_editor_model, "_material_choices", lambda: [("", "(None)"), ("mat", "Material")])
    monkeypatch.setattr(material_pass, "get_texture_inputs_for_material", lambda _uuid: [("albedo", "fbo")])
    controller = editor.controller
    material = controller.create_node("effect", "MaterialPass", 30, -190)
    target = controller.create_node("resource", "FBO", -370, -190)
    editor.refresh()
    _layout(editor)

    choice = _parameter_key(editor, material.id, "material", KeyCode.Down)
    assert controller.graph.nodes[material.id].params["material"] == "mat"
    assert choice.alive
    _layout(editor)
    assert not choice.alive
    material = controller.graph.nodes[material.id]
    index = next(i for i, socket in enumerate(material.inputs) if socket.name == "albedo")
    start = (target.x + target.width, target.y + 36)
    end = (material.x, material.y + 36 + 20 * index)
    _pointer(editor, PointerEventType.Down, start)
    _pointer(editor, PointerEventType.Move, end)
    _pointer(editor, PointerEventType.Up, end)
    edge, = controller.graph.edges.values()
    assert (edge.dst_node_id, edge.dst_socket) == (material.id, "albedo")

    _layout(editor)
    _parameter_key(editor, material.id, "material", KeyCode.Up)
    _layout(editor)
    assert "albedo" not in {socket.name for socket in controller.graph.nodes[material.id].inputs}
    assert not controller.graph.edges


def test_native_pipeline_editor_recovers_after_failed_graph_projection(editor):
    node = editor.controller.create_node("resource", "FBO", 0, 0)
    graph_controller = editor.controller.graph_controller
    graph_controller.set_node_param(node.id, "width", "invalid")
    with pytest.raises(RuntimeError, match="replace the native nodegraph"):
        editor.refresh()
    assert editor.graph_view.closed

    graph_controller.set_node_param(node.id, "width", 1024)
    editor.refresh()
    _layout(editor)
    width = editor.graph_view.parameter_widget(node.id, "width")
    assert width is not None and width.bounds_in_document.width > 0
