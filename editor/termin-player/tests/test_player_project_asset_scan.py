import json
from pathlib import Path
import struct
import uuid
from unittest.mock import Mock

import pytest

from termin.player import project_runtime_support
from termin.player import project_settings


def test_source_project_settings_treat_missing_ignored_paths_as_empty(monkeypatch, tmp_path: Path):
    settings_dir = tmp_path / "project_settings"
    settings_dir.mkdir()
    (settings_dir / "project.json").write_text("{}", encoding="utf-8")
    warnings: list[str] = []
    monkeypatch.setattr(project_settings, "_log_warning", warnings.append)

    settings = project_settings.load_project_runtime_settings(tmp_path)

    assert settings.ignored_resource_paths == ()
    assert warnings == []


@pytest.mark.parametrize("include_render_resources", [True, False], ids=["player", "headless"])
def test_source_scan_filters_files_before_preload(tmp_path, monkeypatch, resources, include_render_resources):
    settings = tmp_path / "project_settings/project.json"
    settings.parent.mkdir()
    # Invalid exclusions must not hide the root or cancel a valid one.
    settings.write_text(json.dumps({"ignored_resource_paths": ["Ignored", ".", "../outside"]}), encoding="utf-8")
    assets = {
        "Assets/Keep.shader": "shader",
        "Assets/Surface.material": "material",
        "Assets/Menu.uiscript": "ui",
        "Assets/Step.wav": "audio_clip",
        "Assets/Lighting.pipeline": "pipeline",
    }
    ids = {}
    for name in [*assets, "dist/Game/site-packages/termin/Old.shader", "Ignored/Skip.shader"]:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        ids[name] = str(uuid.uuid4())
        metadata = json.dumps({"uuid": ids[name]})
        if path.suffix in (".material", ".pipeline"):
            path.write_text(metadata, encoding="utf-8")
        else:
            path.touch()
            path.with_suffix(path.suffix + ".meta").write_text(metadata, encoding="utf-8")

    plugins = project_runtime_support.create_asset_import_plugin_map()
    for extension in (".shader", ".pipeline"):
        plugin = plugins[extension]
        monkeypatch.setattr(plugin, "preload", Mock(wraps=plugin.preload))
    monkeypatch.setattr(project_runtime_support, "create_asset_import_plugin_map", lambda: plugins)

    count = project_runtime_support.scan_project_assets(
        tmp_path, log_prefix="[Test]", include_render_resources=include_render_resources,
    )

    plugins[".shader"].preload.assert_called_once_with(str(tmp_path / "Assets/Keep.shader"))
    if not include_render_resources:
        plugins[".pipeline"].preload.assert_not_called()
        del assets["Assets/Lighting.pipeline"]
    assert count == len(assets)
    for name, kind in assets.items():
        assert resources.get_runtime_asset_by_uuid(kind, ids[name]) is not None, name


@pytest.fixture
def resources(monkeypatch):
    manager = project_runtime_support.DefaultResourceManager()
    monkeypatch.setattr(project_runtime_support.DefaultResourceManager, "instance", lambda: manager)
    try:
        yield manager
    finally:
        manager.clear_runtime_state()


def test_source_scan_excludes_rejected_files_from_loaded_count(resources, tmp_path):
    mesh = tmp_path / "Bare.obj"
    mesh.write_text("", encoding="utf-8")
    issues = []
    assert project_runtime_support.scan_project_assets(tmp_path, log_prefix="[Test]", asset_issues=issues) == 0
    issue, = issues
    assert (issue.type_id, issue.path, issue.code) == ("mesh", str(mesh), "missing_asset_uuid")
    assert not mesh.with_suffix(".obj.meta").exists()


def test_headless_scan_resolves_embedded_glb_animation(resources, tmp_path: Path):
    clip_id = str(uuid.uuid4())
    model = tmp_path / "Guard.glb"
    binary = struct.pack("<8f", 0, 1, 0, 0, 0, 1, 0, 0)
    document = {
        "asset": {"version": "2.0"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "Root"}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [{"buffer": 0, "byteLength": 8}, {"buffer": 0, "byteOffset": 8, "byteLength": 24}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"},
        ],
        "animations": [{
            "name": "Walk",
            "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}],
            "samplers": [{"input": 0, "output": 1}],
        }],
    }
    encoded = json.dumps(document).encode()
    encoded += b" " * (-len(encoded) % 4)
    chunks = struct.pack("<I4s", len(encoded), b"JSON") + encoded
    chunks += struct.pack("<I4s", len(binary), b"BIN\0") + binary
    model.write_bytes(struct.pack("<4sII", b"glTF", 2, 12 + len(chunks)) + chunks)
    model.with_suffix(".glb.meta").write_text(json.dumps({
        "uuid": str(uuid.uuid4()), "resources": {"animations": {"Walk": clip_id}},
    }))
    assert project_runtime_support.scan_project_assets(tmp_path, log_prefix="[Test]", include_render_resources=False) == 1
    clip = resources.get_runtime_asset_by_uuid("animation_clip", clip_id)
    assert clip is not None and clip.ensure_loaded()
    assert clip.duration == 1.0
