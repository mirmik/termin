from __future__ import annotations

import hashlib
import json
import runpy
import struct
from pathlib import Path

import pytest

from termin.project_build.runtime_package_blob import (
    MAGIC,
    build_runtime_package_blob,
    write_runtime_package_blob,
)


def parse_blob(blob: bytes) -> tuple[dict, bytes]:
    assert blob.startswith(MAGIC)
    header_size = struct.unpack_from("<I", blob, len(MAGIC))[0]
    header_start = len(MAGIC) + 4
    header = json.loads(blob[header_start:header_start + header_size])
    return header, blob[header_start + header_size:]


def test_runtime_package_blob_is_deterministic_and_hash_indexed(tmp_path: Path) -> None:
    package = tmp_path / "package"
    (package / "scenes").mkdir(parents=True)
    (package / "manifest.json").write_text(
        '{"version":3,"world_controller":null}', encoding="utf-8"
    )
    (package / "scenes" / "Main.scene.json").write_bytes(b"scene")

    first = build_runtime_package_blob(package)
    second = build_runtime_package_blob(package)
    assert first == second
    header, payload = parse_blob(first)
    assert header["version"] == 1
    assert [entry["path"] for entry in header["entries"]] == [
        "manifest.json",
        "scenes/Main.scene.json",
    ]
    for entry in header["entries"]:
        content = payload[entry["offset"]:entry["offset"] + entry["size"]]
        assert hashlib.sha256(content).hexdigest() == entry["sha256"]


def test_runtime_package_blob_does_not_include_previous_output(tmp_path: Path) -> None:
    package = tmp_path / "package"
    package.mkdir()
    (package / "manifest.json").write_text("{}", encoding="utf-8")
    output = package / "package.trpkg"
    write_runtime_package_blob(package, output)
    first = output.read_bytes()
    write_runtime_package_blob(package, output)
    assert output.read_bytes() == first


def test_runtime_package_blob_rejects_non_directory(tmp_path: Path) -> None:
    with pytest.raises(ValueError, match="not a directory"):
        build_runtime_package_blob(tmp_path / "missing")


def test_runtime_package_blob_rejects_symlink_escape(tmp_path: Path) -> None:
    package = tmp_path / "package"
    package.mkdir()
    outside = tmp_path / "outside.bin"
    outside.write_bytes(b"outside")
    (package / "escaped.bin").symlink_to(outside)

    with pytest.raises(ValueError, match="escapes bundle root"):
        build_runtime_package_blob(package)


@pytest.mark.parametrize(
    ("requirements", "message"),
    [
        (None, None),
        ({"backends": ["webgpu"]}, None),
        ({"backends": ["webgl2"]}, None),
        ({"platform": {"os": "web", "arch": "wasm32"}, "backends": ["webgpu", "webgl2"]}, None),
        ({"platform": {"os": "linux", "arch": "x86_64"}, "backends": ["vulkan"]}, "linux/x86_64"),
        ({"platform": {"os": "web", "arch": "wasm64"}, "backends": ["webgpu"]}, "web/wasm64"),
        ({"backends": ["vulkan"]}, "vulkan"),
        ({"backends": []}, "non-empty list"),
        ({"backends": ["webgpu", "webgpu"]}, "distinct"),
    ],
)
def test_standalone_web_scene_checks_package_target(tmp_path: Path, requirements, message) -> None:
    root = Path(__file__).resolve().parents[3]
    bundle = runpy.run_path(str(root / "platform/termin-web-core/tools/package_web_html.py"))["bundle"]
    package = tmp_path / "package"
    package.mkdir()
    manifest = {"version": 4}
    if requirements is not None:
        manifest["target_requirements"] = requirements
    (package / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
    (package / "before.txt").write_text("nonzero manifest offset", encoding="utf-8")
    blob = write_runtime_package_blob(package, tmp_path / "scene.trpkg")
    viewer = tmp_path / "viewer.html"
    viewer.write_text('<head></head><script type="module"></script>', encoding="utf-8")
    (tmp_path / "termin_web_core.wasm").write_bytes(b"wasm")
    if message:
        with pytest.raises(ValueError, match=message):
            bundle(viewer, blob)
    else:
        assert 'data-termin-asset="scene.trpkg"' in bundle(viewer, blob)
