import json
from pathlib import Path
import struct
import uuid

from termin_assets import AssetRegistration, PreLoadResult

from termin.player import project_runtime_support
from termin.player import project_settings


class RecordingResourceManager:
    def __init__(self) -> None:
        self.results: list[PreLoadResult] = []

    def register_file(self, result: PreLoadResult) -> AssetRegistration:
        self.results.append(result)
        return AssetRegistration(result.resource_type, "test-uuid", Path(result.path).stem)


class RecordingPreloader:
    priority = 0

    def __init__(self, type_id: str = "shader") -> None:
        self.type_id = type_id
        self.paths: list[str] = []

    def preload(self, path: str) -> PreLoadResult:
        self.paths.append(path)
        return PreLoadResult(resource_type=self.type_id, path=path)


def test_source_project_settings_treat_missing_ignored_paths_as_empty(monkeypatch, tmp_path: Path):
    settings_dir = tmp_path / "project_settings"
    settings_dir.mkdir()
    (settings_dir / "project.json").write_text("{}", encoding="utf-8")
    warnings: list[str] = []
    monkeypatch.setattr(project_settings, "_log_warning", warnings.append)

    settings = project_settings.load_project_runtime_settings(tmp_path)

    assert settings.ignored_resource_paths == ()
    assert warnings == []


def test_source_asset_scan_ignores_generated_and_project_ignored_paths(monkeypatch, tmp_path: Path):
    project = tmp_path / "Game"
    keep = project / "Assets" / "Keep.shader"
    generated = project / "dist" / "Game" / "site-packages" / "termin" / "Old.shader"
    ignored = project / "Ignored" / "Skip.shader"

    keep.parent.mkdir(parents=True)
    generated.parent.mkdir(parents=True)
    ignored.parent.mkdir(parents=True)
    keep.write_text("@language slang\n", encoding="utf-8")
    generated.write_text("#version 330 core\n", encoding="utf-8")
    ignored.write_text("@language slang\n", encoding="utf-8")

    settings_dir = project / "project_settings"
    settings_dir.mkdir()
    (settings_dir / "project.json").write_text(
        json.dumps({"ignored_resource_paths": ["Ignored"]}),
        encoding="utf-8",
    )

    preloader = RecordingPreloader()
    monkeypatch.setattr(
        project_runtime_support,
        "create_asset_import_plugin_map",
        lambda: {".shader": preloader},
    )

    manager = RecordingResourceManager()
    monkeypatch.setattr(
        project_runtime_support.DefaultResourceManager,
        "instance",
        staticmethod(lambda: manager),
    )

    loaded_count = project_runtime_support.scan_project_assets(project, log_prefix="[Test]")

    assert loaded_count == 1
    assert preloader.paths == [str(keep)]
    assert [result.path for result in manager.results] == [str(keep)]


def test_source_asset_scan_does_not_allow_malformed_settings_to_ignore_project_root(monkeypatch, tmp_path: Path):
    project = tmp_path / "Game"
    keep = project / "Assets" / "Keep.shader"
    keep.parent.mkdir(parents=True)
    keep.write_text("@language slang\n", encoding="utf-8")

    settings_dir = project / "project_settings"
    settings_dir.mkdir()
    (settings_dir / "project.json").write_text(
        json.dumps({"ignored_resource_paths": [".", "../outside"]}),
        encoding="utf-8",
    )

    preloader = RecordingPreloader()
    monkeypatch.setattr(
        project_runtime_support,
        "create_asset_import_plugin_map",
        lambda: {".shader": preloader},
    )
    monkeypatch.setattr(
        project_runtime_support.DefaultResourceManager,
        "instance",
        staticmethod(RecordingResourceManager),
    )

    assert project_runtime_support.scan_project_assets(project, log_prefix="[Test]") == 1
    assert preloader.paths == [str(keep)]


def test_source_scan_excludes_rejected_files_from_loaded_count(monkeypatch, tmp_path):
    mesh = tmp_path / "Bare.obj"
    mesh.write_text("", encoding="utf-8")
    manager = project_runtime_support.DefaultResourceManager()
    monkeypatch.setattr(project_runtime_support.DefaultResourceManager, "instance", staticmethod(lambda: manager))
    issues = []
    assert project_runtime_support.scan_project_assets(tmp_path, log_prefix="[Test]", asset_issues=issues) == 0
    issue, = issues
    assert (issue.type_id, issue.path, issue.code) == ("mesh", str(mesh), "missing_asset_uuid")
    assert not mesh.with_suffix(".obj.meta").exists()


def test_headless_asset_scan_registers_component_assets_without_render_pipelines(
    monkeypatch,
    tmp_path: Path,
) -> None:
    project = tmp_path / "Game"
    material = project / "Assets" / "Surface.material"
    pipeline = project / "Assets" / "Lighting.pipeline"
    audio = project / "Assets" / "Step.wav"
    menu = project / "Assets" / "Menu.uiscript"
    material.parent.mkdir(parents=True)
    material.write_text("{}", encoding="utf-8")
    pipeline.write_text("{}", encoding="utf-8")
    audio.write_bytes(b"wave")
    menu.write_text("Document {}", encoding="utf-8")

    material_preloader = RecordingPreloader("material")
    pipeline_preloader = RecordingPreloader("pipeline")
    audio_preloader = RecordingPreloader("audio_clip")
    menu_preloader = RecordingPreloader("ui")
    monkeypatch.setattr(
        project_runtime_support,
        "create_asset_import_plugin_map",
        lambda: {
            ".material": material_preloader, ".pipeline": pipeline_preloader,
            ".wav": audio_preloader, ".uiscript": menu_preloader,
        },
    )
    manager = RecordingResourceManager()
    monkeypatch.setattr(
        project_runtime_support.DefaultResourceManager,
        "instance",
        staticmethod(lambda: manager),
    )

    loaded_count = project_runtime_support.scan_project_assets(
        project,
        log_prefix="[Test]",
        include_render_resources=False,
    )

    assert loaded_count == 3
    assert menu_preloader.paths == [str(menu)]
    assert material_preloader.paths == [str(material)]
    assert pipeline_preloader.paths == []
    assert audio_preloader.paths == [str(audio)]
    assert {result.resource_type for result in manager.results} == {"material", "audio_clip", "ui"}


def test_headless_scan_resolves_embedded_glb_animation(monkeypatch, tmp_path: Path):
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
    manager = project_runtime_support.DefaultResourceManager()
    monkeypatch.setattr(project_runtime_support.DefaultResourceManager, "instance", staticmethod(lambda: manager))
    assert project_runtime_support.scan_project_assets(tmp_path, log_prefix="[Test]", include_render_resources=False) == 1
    clip = manager.get_runtime_asset_by_uuid("animation_clip", clip_id)
    assert clip is not None and clip.ensure_loaded()
    assert clip.duration == 1.0
