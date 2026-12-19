import json
from pathlib import Path
import struct

import pytest

from termin.project_build import export_runtime_package
from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
from termin.project_build.runtime_package_validator import validate_runtime_package


def _write_rig(project: Path) -> None:
    binary = struct.pack("<8f", 0, 1, 0, 2, 0, 4, 2, 0)
    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Joint", "translation": [0, 2, 0]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 8},
            {"buffer": 0, "byteOffset": 8, "byteLength": 24},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR"},
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"},
        ],
        "skins": [{"name": "Rig", "joints": [0]}],
        "animations": [{
            "name": name, "samplers": [{"input": 0, "output": 1}],
            "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}],
        } for name in ("Unused", "Walk")],
    }
    header = json.dumps(document).encode()
    header += b" " * (-len(header) % 4)
    (project / "Actor.glb").write_bytes(
        struct.pack("<4sIIII", b"glTF", 2, 28 + len(header) + len(binary), len(header), 0x4E4F534A)
        + header + struct.pack("<II", len(binary), 0x004E4942) + binary
    )
    (project / "Actor.glb.meta").write_text(json.dumps({
        "uuid": "model", "convert_to_z_up": True,
        "resources": {"animations": {"Walk": "walk", "Unused": "unused"}, "skeletons": {"skeleton": "rig"}},
    }))


def _scene() -> dict:
    return {"uuid": "scene", "entities": [{
        "uuid": "actor", "name": "Actor", "components": [
            {"type": "SkeletonController", "data": {
                "skeleton": {"uuid": "rig"}, "bone_entities": [{"uuid": "joint"}],
            }},
            {"type": "AnimationPlayer", "data": {
                "clips": [{"type": "uuid", "uuid": "walk", "name": "Walk"}],
                "node_targets": [{"uuid": "joint"}],
            }},
        ], "children": [{"uuid": "joint", "name": "Joint", "components": []}],
    }]}


def test_package_rig_without_mesh(tmp_path: Path, fake_shader_compiler: Path) -> None:
    project = tmp_path / "source"
    project.mkdir()
    _write_rig(project)
    (project / "Actor.scene").write_text(json.dumps(_scene()))
    result = export_runtime_package(project, "Actor.scene", tmp_path / "package", shader_compiler=fake_shader_compiler)
    assert not [d for d in result.diagnostics if d.level == "error"]
    project.rename(tmp_path / "offline")
    manifest = json.loads(result.manifest_path.read_text())
    rigs = {r["uuid"]: r for r in manifest["resources"] if r["type"] in ("animation_clip", "skeleton")}
    assert set(rigs) == {"walk", "rig"}
    assert rigs["walk"]["name"] == "Walk"
    clip = (result.package_dir / rigs["walk"]["path"]).read_bytes()
    assert struct.unpack("<4sIiBBIII8d", clip) == (
        b"TRA1", 1, 0, 0, 0, 3, 2, 6, 0, 1, 0, 0, 2, 4, 0, 2,
    )
    skin = (result.package_dir / rigs["rig"]["path"]).read_bytes()
    assert struct.unpack("<4sIiI5s26d", skin) == (
        b"TRS1", 1, -1, 5, b"Joint", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
        0, 0, 2, 0, 0, 0, 1, 1, 1, 1,
    )


def test_package_reports_missing_rig_references(tmp_path: Path, fake_shader_compiler: Path) -> None:
    (tmp_path / "Actor.scene").write_text(json.dumps(_scene()))
    result = export_runtime_package(tmp_path, "Actor.scene", tmp_path / "out", shader_compiler=fake_shader_compiler)
    for kind in ("animation_clip", "skeleton"):
        assert any(d.level == "error" and f"Cannot resolve {kind}" in d.message for d in result.diagnostics)
    diagnostics = validate_runtime_package(result.package_dir)
    assert any(d.path.endswith(".clips[0]") and "missing animation_clip" in d.message for d in diagnostics)
    assert any(d.path.endswith(".skeleton") and "missing skeleton" in d.message for d in diagnostics)


@pytest.mark.parametrize("clips", [None, {}, [None], [{"uuid": "../walk"}], [{"uuid": "x" * 64}]])
def test_invalid_animation_reference_has_field_diagnostic(clips) -> None:
    diagnostics = []
    refs = collect_runtime_refs({"type": "AnimationPlayer", "data": {"clips": clips}}, diagnostics)
    assert not refs.animation_clips
    [error] = diagnostics
    assert error.level == "error" and ".data.clips" in error.path
