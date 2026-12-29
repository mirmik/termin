import json
from unittest.mock import Mock

import pytest

from termin.editor_core.pipeline_editor_model import PipelineEditorController
from termin.editor_core.pipeline_inspector_model import PipelineInspectorController
from termin.editor_native.pipeline_inspector import build_native_pipeline_inspector
from termin.gui_native import Rect


def test_pipeline_summary_opens_the_selected_graph_and_clears_edit_action(
    tmp_path, text_document, request_ui_render, click_widget,
):
    path = tmp_path / "main.pipeline"
    path.write_text(json.dumps({
        "nodes": [
            {"type": "RenderTargetInput", "node_type": "render_target_input"},
            {"type": "PipelineOutput", "node_type": "pipeline_output"},
        ],
        "connections": [{"from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "color"}],
    }), encoding="utf-8")
    editor = PipelineEditorController()
    opened = Mock()
    controller = PipelineInspectorController(editor, open_editor=opened)
    inspector = build_native_pipeline_inspector(text_document, controller, request_render=request_ui_render)
    assert text_document.add_root(inspector.root.handle)
    inspector.set_target(None, file_path=str(path))
    text_document.layout_roots(Rect(0, 0, 800, 600))
    assert inspector.controls["path"].text == str(path)
    assert inspector.controls["nodes"].text == "2"
    assert inspector.controls["connections"].text == "1"
    request_ui_render.assert_called()

    click_widget(inspector.controls["edit"].widget)
    opened.assert_called_once_with()
    assert editor.file_path == path

    inspector.set_target(None)
    assert "edit" not in inspector.controls
    with pytest.raises(ValueError, match="no editable source"):
        controller.edit()
    opened.assert_called_once_with()
    assert text_document.destroy_widget_recursive(inspector.root.handle)
