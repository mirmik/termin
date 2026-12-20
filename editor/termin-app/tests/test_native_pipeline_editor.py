import json
from types import SimpleNamespace

import pytest

from termin.base import MouseButton
from termin.bootstrap import bootstrap_player
from termin.editor_core import pipeline_editor_model
from termin.editor_core.pipeline_editor_model import PipelineEditorController
from termin.editor_core.pipeline_inspector_model import PipelineInspectorController
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.pipeline_editor import build_native_pipeline_editor, pipeline_preview_targets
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


def test_pipeline_preview_targets_deduplicate_live_handles():
    managed = SimpleNamespace(index=3, generation=1)
    manager = SimpleNamespace(managed_render_targets=[managed])
    target = SimpleNamespace(index=3, generation=1)
    viewport = SimpleNamespace(render_target=target)
    native = SimpleNamespace(attachment=SimpleNamespace(viewport=viewport))
    assert pipeline_preview_targets(manager, None) == [managed]
    assert pipeline_preview_targets(manager, native) == [managed]
    target.generation += 1
    assert pipeline_preview_targets(manager, native) == [managed, target]
    assert manager.managed_render_targets == [managed]


@pytest.fixture
def preview_targets():
    return []


@pytest.fixture
def editor(tmp_path, preview_targets):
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
        PipelineEditorController(preview_targets=lambda: preview_targets),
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


@pytest.mark.parametrize("pass_list", [False, True])
def test_native_pipeline_editor_edits_grading_channels_as_one_vector(editor, tmp_path, pass_list):
    path = tmp_path / "grade.pipeline"
    values = {"lift": [0.125, 0.0, -0.125]}
    if pass_list:
        source = {"passes": [{"type": "ColorGradingPass", "pass_name": "Grade", "data": values}]}
    else:
        source = {
            "nodes": [
                {"type": "FBO", "name": "hdr", "node_type": "resource"},
                {"type": "ColorGradingPass", "name": "Grade", "params": values, "y": -300},
                {"type": "PipelineOutput", "node_type": "pipeline_output"},
            ],
            "connections": [
                {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
                {"from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "color"},
            ],
        }
    path.write_text(json.dumps(source))
    editor.load(path)
    _layout(editor)
    node_id = "node_0" if pass_list else "node_1"
    graph = editor.controller.graph
    assert graph.nodes[node_id].params["gain"] == [1, 1, 1]
    assert graph.nodes[node_id].params["gamma"] == [1, 1, 1]
    _parameter_key(editor, node_id, "lift[0]", KeyCode.Up)
    _parameter_key(editor, node_id, "lift[1]", KeyCode.Down)
    edited = graph.nodes[node_id].params["lift"]
    assert edited[0] > 0.125 and edited[1] < 0 and edited[2] == -0.125
    editor.save()
    saved = json.loads(path.read_text())
    params = saved["passes"][0]["data"] if pass_list else saved["nodes"][1]["params"]
    assert params["lift"] == edited
    assert not any(key.startswith("lift[") for key in params)
    editor.load(path)
    assert editor.controller.graph.nodes[node_id].params["lift"] == edited


def test_preview_only_overrides_selected_live_pass(editor, preview_targets, tmp_path):
    from termin.render_framework import RenderPipeline
    from termin.render_passes import ColorGradingPass

    path = tmp_path / "grade.pipeline"
    path.write_text(json.dumps({"nodes": [{"type": "ColorGradingPass", "params": {"exposure_ev": -2}}]}))
    editor.load(path)
    _layout(editor)
    redraws = []
    pipelines = [RenderPipeline("scene") for _ in range(3)]
    for i, pipeline in enumerate(pipelines):
        if i != 2:
            pipeline.add_pass(ColorGradingPass(pass_name="SceneGrade"))
        preview_targets.append(SimpleNamespace(
            name=f"Camera {i}", index=i, generation=1, pipeline=pipeline,
            request_render=lambda index=i: redraws.append(index),
        ))
    try:
        editor.show_context({"kind": "node", "node_id": "node_0", "world_x": 0, "world_y": 0})
        assert "preview-1" in editor._context_actions and "preview-2" not in editor._context_actions
        editor.context_menu.dismiss()
        editor.execute_context("preview-1")
        live = pipelines[1].get_pass("SceneGrade")
        assert live.get_field("exposure_ev") == -2
        assert pipelines[0].get_pass("SceneGrade").get_field("exposure_ev") == 0
        _parameter_key(editor, "node_0", "lift[1]", KeyCode.Up)
        assert live.get_field("lift")[1] > 0
        assert redraws == [1, 1]
        editor.dialog.activate("close")
        assert live.get_field("lift") == [0, 0, 0]
        assert live.get_field("exposure_ev") == 0
        assert redraws == [1, 1, 1]
        editor.execute_context("preview-1")
        preview_targets[1].pipeline = pipelines[0]
        editor.controller.set_param(editor.controller.graph.nodes["node_0"], "exposure_ev", 3)
        assert editor.controller.preview is None
        assert pipelines[0].get_pass("SceneGrade").get_field("exposure_ev") == 0
    finally:
        editor.controller.stop_preview()
        preview_targets.clear()
        for pipeline in pipelines:
            pipeline.destroy()


def test_grading_embeds_validated_lut_and_can_remove_it(editor, tmp_path, monkeypatch):
    from termin.render_passes import ColorGradingPass

    path = tmp_path / "grade.pipeline"
    path.write_text(json.dumps({"passes": [{"type": "ColorGradingPass", "pass_name": "Grade", "data": {}}]}))
    editor.load(path)
    node = editor.controller.graph.nodes["node_0"]
    assert node.data["param_specs"]["lut"]["hidden"]
    assert node.data["param_specs"]["method"]["items"][-1] == {"value": "2", "label": "None"}
    lut_path = tmp_path / "look.cube"
    data = "LUT_3D_SIZE 2\n" + "".join(f"{r} {g} {b}\n" for b in range(2) for g in range(2) for r in range(2))
    assert ColorGradingPass.validate_lut(data) == 2
    for invalid in ("DOMAIN_MIN -1 0 0\n" + data, data + "1 0 0", "LUT_3D_SIZE 129", data[:-6]):
        with pytest.raises(ValueError):
            ColorGradingPass.validate_lut(invalid)
    errors = []
    monkeypatch.setattr(NativeDialogService, "show_error", lambda self, title, msg: errors.append(msg))
    monkeypatch.setattr(NativeDialogService, "show_open_file", lambda self, *args: args[-1](str(lut_path)))
    lut_path.write_text(data)
    editor._show_lut_import(node)
    assert not errors
    editor.save()
    lut_path.write_text("bad file")
    editor.load(path)
    node = editor.controller.graph.nodes["node_0"]
    editor._show_lut_import(node)
    assert errors and node.params["lut"] == data and node.params["lut_weight"] == 1
    editor._set_lut(node, "")
    editor.save()
    params = json.loads(path.read_text())["passes"][0]["data"]
    assert not params["lut"] and params["lut_weight"] == 0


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
