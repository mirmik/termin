from pathlib import Path

import pytest


@pytest.fixture
def smoke(monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[3] / "scripts"))
    import windows_d3d11_editor_smoke

    return windows_d3d11_editor_smoke


@pytest.fixture
def graph():
    return {
        "ok": True,
        "current_target_index": 1,
        "targets": [
            {"index": 0, "label": "Main / Main Viewport / Main Target", "renderable": True},
            {"index": 1, "label": "Editor / (Editor) / (Editor)", "renderable": True},
        ],
        "resources": ["color_scene", "color", "color+widgets"],
        "schedule": [
            {"name": "Color", "writes": ["color_scene"]},
            {"name": "UIWidget", "writes": ["color+widgets"]},
        ],
    }


def test_editor_captures_export_without_present_pass(smoke, graph):
    assert smoke.editor_target_index(graph | {"current_target_index": 0}) == 1
    assert smoke.editor_color_capture(graph) == (1, "color+widgets")


@pytest.mark.parametrize("change", [
    {"current_target_index": 0},
    {"targets": []},
    {"resources": ["color_scene", "color", "OUTPUT"]},
    {"schedule": []},
    {"schedule": [{"name": "Color", "writes": ["color_scene"]}]},
    {"schedule": [{"name": "UIWidget", "writes": ["color+widgets"]}]},
])
def test_editor_rejects_missing_scene_or_final_color(smoke, graph, change):
    with pytest.raises(smoke.SmokeError):
        smoke.editor_color_capture(graph | change)
