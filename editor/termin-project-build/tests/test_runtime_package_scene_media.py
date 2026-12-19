import json
from pathlib import Path

import numpy as np
import pytest

from termin.image import encode_png_rgba8
from termin.project_build import export_runtime_package
from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
from termin.project_build.runtime_package_validator import validate_runtime_package


def _write_asset(path: Path, uuid: str, payload: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)
    Path(f"{path}.meta").write_text(json.dumps({"uuid": uuid}), encoding="utf-8")


def _audio_scene(clip: dict | None) -> dict:
    return {"uuid": "level", "entities": [{
        "uuid": "player", "components": [{"type": "AudioSource", "data": {"clip": clip}}],
    }]}


def test_package_collects_nested_metadata_texture_and_external_audio(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "Game"
    png = encode_png_rgba8(np.array([[[12, 34, 56, 255]]], dtype=np.uint8))
    _write_asset(project / "Images" / "Preview.png", "menu-image", png)
    _write_asset(project / "Audio" / "Theme.MP3", "theme", b"compressed music")
    _write_asset(project / "Audio" / "Unused.wav", "unused", b"unused")
    preview = {"type": "uuid", "kind": "texture", "uuid": "menu-image"}
    menu = {"uuid": "menu", "entities": [], "metadata": {
        "main_menu": {"missions": [{"preview": preview}, {"preview": preview}]},
    }}
    (project / "Menu.scene").write_text(json.dumps(menu), encoding="utf-8")
    level = _audio_scene({"uuid": "theme", "name": "Theme"})
    (project / "Training.scene").write_text(json.dumps(level), encoding="utf-8")
    result = export_runtime_package(
        project, "Menu.scene", project / "dist", scenes=["Menu.scene", "Training.scene"],
        shader_compiler=fake_shader_compiler,
    )
    assert not [d for d in result.diagnostics if d.level == "error"]
    moved = tmp_path / "moved"
    result.package_dir.rename(moved)
    resources = json.loads((moved / "manifest.json").read_text())["resources"]
    [texture] = [r for r in resources if r["type"] == "texture"]
    assert texture["uuid"] == "menu-image"
    spec = json.loads((moved / texture["path"]).read_text())
    assert (moved / spec["source_path"]).read_bytes() == png
    [audio] = [r for r in resources if r["type"] == "audio_clip"]
    assert audio == {"type": "audio_clip", "uuid": "theme", "name": "Theme", "path": "audio/theme.mp3"}
    assert (moved / audio["path"]).read_bytes() == b"compressed music"


def test_package_reports_missing_external_clip(tmp_path: Path, fake_shader_compiler: Path) -> None:
    scene = _audio_scene({"uuid": "absent", "name": "Theme"})
    (tmp_path / "Level.scene").write_text(json.dumps(scene), encoding="utf-8")
    (tmp_path / "Theme.ogg.meta").write_text('{"uuid":"absent"}', encoding="utf-8")
    result = export_runtime_package(tmp_path, "Level.scene", tmp_path / "dist", shader_compiler=fake_shader_compiler)
    assert any(d.level == "error" and "AudioSource.clip" in d.message and "absent" in d.message
               for d in result.diagnostics)
    diagnostics = validate_runtime_package(result.package_dir)
    assert any(d.path.endswith(".data.clip") and "missing audio_clip" in d.message for d in diagnostics)


def test_package_validator_checks_texture_uuid_inside_metadata(tmp_path: Path, fake_shader_compiler: Path) -> None:
    preview = {"type": "uuid", "kind": "texture", "uuid": "missing-preview"}
    scene = {"uuid": "menu", "entities": [], "metadata": {"missions": [{"preview": preview}]}}
    (tmp_path / "Menu.scene").write_text(json.dumps(scene), encoding="utf-8")
    result = export_runtime_package(tmp_path, "Menu.scene", tmp_path / "dist", shader_compiler=fake_shader_compiler)
    diagnostics = validate_runtime_package(result.package_dir)
    assert any(d.path.endswith(".metadata.missions[0].preview") and "missing texture" in d.message
               for d in diagnostics)


def test_clip_collection_is_component_specific_and_allows_null() -> None:
    scene = _audio_scene(None)
    scene["metadata"] = {"clip": {"uuid": "untyped"}, "preview": {"uuid": "untyped"}}
    scene["entities"][0]["components"].append({"type": "AnimationPlayer", "data": {"clip": {"uuid": "animation"}}})
    diagnostics = []
    refs = collect_runtime_refs(scene, diagnostics)
    assert not refs.audio_clips and not refs.textures and not diagnostics


@pytest.mark.parametrize("clip", [{"name": "Theme"}, {"uuid": "../music"}, {"uuid": "x" * 64}])
def test_audio_source_rejects_invalid_clip_refs(clip: dict) -> None:
    diagnostics = []
    assert not collect_runtime_refs(_audio_scene(clip), diagnostics).audio_clips
    [error] = diagnostics
    assert error.level == "error" and error.path.endswith(".components[0].data.clip")
