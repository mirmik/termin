import json
from unittest.mock import Mock

import pytest

from termin.editor_core import pipeline_editor_model
from termin.editor_core.pipeline_editor_model import PipelineEditorController
from termin.nodegraph.model import Graph


_COLOR_NODES = [
    {"type": "RenderTargetInput", "node_type": "render_target_input"},
    {"type": "PipelineOutput", "node_type": "pipeline_output"},
]
_COLOR_EDGE = {"from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "color"}


def _write(path, **document):
    path.write_text(json.dumps(document), encoding="utf-8")
    return path


def test_graph_replacement_keeps_one_way_xr_validation():
    controller = PipelineEditorController()
    graph_controller = controller.graph_controller
    validator = graph_controller.validator
    replacement = Graph()
    controller.set_graph(replacement)

    assert controller.graph_controller is graph_controller
    assert graph_controller.graph is replacement
    assert graph_controller.validator is validator
    context = dict(src_node_id="source", src_socket="fbo", dst_node_id="target", dst_socket="fbo")
    assert validator.validate("external_xr_multiview_fbo", "multiview_fbo", **context)
    assert not validator.validate("multiview_fbo", "external_xr_multiview_fbo", **context)


def test_graph_edits_preserve_pipeline_identity_and_fbo_socket_names(tmp_path, player_runtime):
    source = _write(
        tmp_path / "source.pipeline", uuid="pipeline-uuid", execution_model="xr_multiview",
        nodes=_COLOR_NODES, connections=[_COLOR_EDGE],
    )
    controller = PipelineEditorController()
    graphs, statuses = [], []
    controller.graph_changed.connect(graphs.append)
    controller.status_changed.connect(statuses.append)
    graph = controller.load(source)
    assert controller.graph is graph and graphs == [graph]
    assert controller.file_path == source and controller.file_uuid == "pipeline-uuid"
    assert graph.data["execution_model"] == "xr_multiview"
    assert graph.nodes["node_1"].params["color_content"] == "display_linear"
    target = graph.nodes["node_0"]
    assert target.data["socket_labels"]["outputs"]["color"] == "FBO"

    split = controller.create_node("fbo_split", "FBO Split", 200, 0)
    assert controller.graph_controller.connect(target.id, "color", split.id, "fbo").ok
    output = controller.create_node("output", "RenderTarget", 30, 40)
    assert controller.rename_node(output.id, "Final")
    assert graph.nodes[output.id].title == "Final"
    assert graphs == [graph] * 4

    path = tmp_path / "saved.pipeline"
    assert controller.save(path) == path
    assert statuses == [f"Loaded: {source}", f"Saved: {path}"]
    saved = json.loads(path.read_text())
    assert saved["uuid"] == "pipeline-uuid" and saved["execution_model"] == "xr_multiview"
    assert saved["nodes"][-1]["name"] == "Final"
    assert _COLOR_EDGE in saved["connections"]
    assert dict(_COLOR_EDGE, to_node=2, to_socket="fbo") in saved["connections"]

    restored = controller.load(path)
    target = restored.nodes["node_0"]
    assert [(s.name, s.socket_type) for s in target.outputs] == [("color", "fbo")]
    assert target.data["socket_labels"]["outputs"]["color"] == "FBO"
    assert {(e.src_socket, e.dst_socket) for e in restored.edges.values()} == {("color", "fbo"), ("color", "color")}


@pytest.mark.parametrize(("update", "message"), [
    ({"uuid": 42}, "uuid must be a string"),
    ({"nodes": {}}, "nodes must be a list"),
    ({"connections": {}}, "connections must be a list"),
    ({"viewport_frames": {}}, "viewport_frames must be a list"),
    ({"connections": [None]}, "connection 0 must be an object"),
    ({"connections": [dict(_COLOR_EDGE, from_node=True)]}, "from_node must be an integer"),
    ({"connections": [dict(_COLOR_EDGE, to_node="1")]}, "to_node must be an integer"),
    ({"connections": [dict(_COLOR_EDGE, from_node=2)]}, "from_node is out of range"),
    ({"connections": [dict(_COLOR_EDGE, to_node=-1)]}, "to_node is out of range"),
    ({"connections": [dict(_COLOR_EDGE, from_socket="")]}, "from_socket must be a nonempty string"),
    ({"connections": [dict(_COLOR_EDGE, to_socket=7)]}, "to_socket must be a nonempty string"),
    ({"connections": [dict(_COLOR_EDGE, from_socket="missing")]}, "connection 0 rejected.*socket not found"),
])
def test_failed_load_keeps_the_open_pass_list(tmp_path, update, message):
    controller = PipelineEditorController()
    previous = _write(tmp_path / "previous.pipeline", uuid="previous-uuid", passes=[])
    graph = controller.load(previous)
    graph_controller = controller.graph_controller
    changes = []
    controller.graph_changed.connect(changes.append)
    document = {"uuid": "replacement-uuid", "nodes": _COLOR_NODES, "connections": [_COLOR_EDGE], **update}
    broken = _write(tmp_path / "broken.pipeline", **document)

    with pytest.raises(ValueError, match=message):
        controller.load(broken)

    assert controller.graph is graph and graph_controller.graph is graph
    assert controller.graph_controller is graph_controller
    assert controller.file_path == previous and controller.file_uuid == "previous-uuid"
    assert controller.source_format == "pass-list"
    assert controller.status == f"Load failed: {broken}"
    assert not changes


def test_pipeline_editor_preserves_authored_tonemap(tmp_path, player_runtime):
    connections = [
        {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
        {"from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "color"},
    ]
    source = _write(tmp_path / "legacy.pipeline", connections=connections, nodes=[
        {"type": "FBO", "name": "hdr", "node_type": "resource"},
        {"type": "TonemapPass", "name": "Snow", "params": {"exposure": 0.5, "method": 1}},
        {"type": "PipelineOutput", "node_type": "pipeline_output"},
    ])
    controller = PipelineEditorController()
    node = controller.load(source).nodes["node_1"]
    assert node.data["graph_type"] == "TonemapPass"
    assert node.params["exposure"] == 0.5 and node.params["method"] == 1
    assert "exposure_ev" not in node.params
    saved = controller.save(tmp_path / "copy.pipeline")
    converted = json.loads(saved.read_text())
    assert converted["connections"] == connections
    assert converted["nodes"][1]["type"] == "TonemapPass"
    assert converted["nodes"][1]["name"] == "Snow"
    assert controller.load(saved).nodes["node_1"].params["exposure"] == 0.5


def test_pass_list_edits_preserve_untouched_passes_and_unknown_metadata(tmp_path, player_runtime):
    ui = {
        "type": "UIWidgetPass", "pass_name": "UI", "viewport_name": "main",
        "enabled": False, "future_pass": {"opaque": True},
        "data": {"include_internal_entities": True, "future_parameter": {"opaque": "value"}},
    }
    tonemap = {
        "type": "TonemapPass", "pass_name": "Snow", "enabled": False,
        "other": {"keep": True}, "data": {"method": 2, "exposure": 4.0},
    }
    original = {
        "uuid": "rich-pipeline-uuid", "name": "Rich", "execution_model": "xr_multiview",
        "custom_root": {"future": [1, 2, 3]},
        "pipeline_specs": [{"resource": "scene", "resource_type": "external", "future_spec": True}],
        "targets": [{
            "viewport_name": "main", "export_name": "display", "color_content": "display_linear",
            "width": 1920, "height": 1080, "future_target": "preserve",
        }],
        "resource_views": {"scene.color": {"parent": "scene", "attachment": "color", "future_view": 9}},
        "fbo_compositions": {"scene-composed": {"color": "scene.color", "future_composition": "preserve"}},
        "passes": [ui, tonemap, {"type": "UIWidgetPass", "pass_name": "Removed", "obsolete": "delete", "data": {}}],
    }
    source = _write(tmp_path / "rich.pipeline", **original)
    controller = PipelineEditorController()
    graph = controller.load(source)
    assert controller.source_format == "pass-list"
    node = graph.nodes["node_0"]
    assert node.params["include_internal_entities"] is True

    assert controller.rename_node(node.id, "Renamed UI")
    controller.set_param(node, "include_internal_entities", False)
    assert controller.remove_node("node_2")
    added = controller.create_node("pass", "UIWidgetPass", 20, 30)
    assert controller.rename_node(added.id, "Added UI")
    controller.set_param(added, "include_internal_entities", True)

    saved = controller.save(tmp_path / "saved.pipeline")
    assert json.loads(source.read_text()) == original
    renamed = dict(ui, pass_name="Renamed UI", data=dict(ui["data"], include_internal_entities=False))
    added_pass = {
        "type": "UIWidgetPass", "pass_name": "Added UI",
        "data": dict(added.params, include_internal_entities=True),
    }
    assert json.loads(saved.read_text()) == dict(original, passes=[renamed, tonemap, added_pass])

    controller.set_param(node, "include_internal_entities", True)
    controller.save()
    renamed["data"]["include_internal_entities"] = True
    assert json.loads(saved.read_text()) == dict(original, passes=[renamed, tonemap, added_pass])


@pytest.fixture
def pass_list(tmp_path, player_runtime):
    source = _write(tmp_path / "source.pipeline", uuid="pipeline-uuid", passes=[
        {"type": "UIWidgetPass", "pass_name": "UI", "data": {"include_internal_entities": True}},
    ])
    controller = PipelineEditorController()
    controller.load(source)
    return controller


@pytest.mark.parametrize("unsupported", ["edge", "group", "non-pass"])
def test_pass_list_rejects_graph_only_edits_before_writing(pass_list, unsupported):
    controller = pass_list
    graph = controller.graph_controller
    if unsupported == "edge":
        target = graph.create_node("pass", title="Target")
        graph.add_output_socket("node_0", "out")
        graph.add_input_socket(target.id, "in")
        assert graph.connect("node_0", "out", target.id, "in").ok
        message = "graph connections"
    elif unsupported == "group":
        graph.add_group("Viewport", 0, 0, 100, 100)
        message = "viewport groups"
    else:
        controller.create_node("resource", "FBO", 0, 0)
        message = "non-pass node"
    source = controller.file_path
    before = source.read_bytes()
    with pytest.raises(ValueError, match=message):
        controller.save()
    assert source.read_bytes() == before
    assert controller.status == f"Save failed: {source}"


@pytest.mark.parametrize("failure", ["validation", "write", "reload"])
def test_failed_pass_list_save_preserves_original_file(pass_list, monkeypatch, failure):
    controller = pass_list
    source = controller.file_path
    if failure == "validation":
        document = json.loads(source.read_text())
        controller.load(_write(source, **document, execution_model="invalid"))
        error, message = ValueError, "invalid execution model"
    elif failure == "write":
        monkeypatch.setattr(pipeline_editor_model.os, "replace", Mock(side_effect=OSError("write rejected")))
        error, message = OSError, "write rejected"
    else:
        monkeypatch.setattr(pipeline_editor_model, "reload_pipeline_asset", lambda path: False)
        error, message = RuntimeError, "reload failed"

    controller.set_param(controller.graph.nodes["node_0"], "include_internal_entities", False)
    before = source.read_bytes()
    with pytest.raises(error, match=message):
        controller.save()
    assert source.read_bytes() == before
    assert controller.file_path == source
    assert controller.status == f"Save failed: {source}"


def test_pipeline_editor_controller_mutations_emit_only_for_changes():
    controller = PipelineEditorController()
    events = []
    controller.graph_changed.connect(events.append)
    source = controller.create_node("render_target_input", "RenderTargetInput", 0, 0)
    target = controller.create_node("pipeline_output", "PipelineOutput", 300, 0)
    assert target.params["color_content"] == "display_linear"
    assert controller.graph_controller.connect(source.id, "color", target.id, "color").ok
    controller.notify_graph_changed()
    assert events == [controller.graph] * 3

    assert not controller.remove_node("missing")
    assert not controller.remove_edge("missing")
    assert len(events) == 3
    assert controller.remove_edge(next(iter(controller.graph.edges)))
    assert len(events) == 4
    assert controller.remove_node(target.id)
    assert len(events) == 5
