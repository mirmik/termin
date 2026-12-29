from __future__ import annotations

import json
import os
from pathlib import Path
import zipfile

import pytest

from termin_build import artifact_manifest, sdk_verification
from termin_build.artifact_manifest import ArtifactManifest, ArtifactManifestError
from termin_build.cmake_ext import TerminCMakeBuildExt
from termin_build.local_wheel_artifacts import write_local_wheel_manifest
from termin_build.python_abi import PythonAbiIdentity


EXTENSION = "termin.sample._sample_native"
TARGET = "_sample_native"


@pytest.fixture
def sdk_sample(tmp_path: Path) -> tuple[Path, Path]:
    root = tmp_path / "sdk"
    binary = root / "lib/python/termin/sample/sample.so"
    binary.parent.mkdir(parents=True)
    binary.write_bytes(b"native")
    return root, binary


def _write_manifest(
    root: Path,
    binary: Path | None = None,
    *,
    build: bool = False,
    abi: PythonAbiIdentity | None = None,
) -> Path:
    abi = abi or PythonAbiIdentity.current()
    if build:
        kind, filename = artifact_manifest.BUILD_MANIFEST_KIND, artifact_manifest.BUILD_MANIFEST_NAME
    else:
        kind, filename = artifact_manifest.SDK_MANIFEST_KIND, artifact_manifest.SDK_MANIFEST_NAME
    entries = []
    if binary is not None:
        path = str(binary.resolve()) if build else Path(os.path.relpath(binary, root)).as_posix()
        entries.append(
            {
                "kind": "python-extension",
                "distribution": "termin-sample",
                "extension": EXTENSION,
                "target": TARGET,
                "path": path,
                "sha256": artifact_manifest.sha256_file(binary),
                "runtime_dependencies": [],
            }
        )
    data = {
        "schema": artifact_manifest.SCHEMA_VERSION,
        "manifest_kind": kind,
        "python_abi": abi.to_dict(),
        "native_build_id": artifact_manifest.compute_native_build_id(entries, abi),
        "artifacts": entries,
    }
    root.mkdir(parents=True, exist_ok=True)
    manifest_path = root / filename
    manifest_path.write_text(json.dumps(data), encoding="utf-8")
    return manifest_path


def test_sdk_manifest_remains_valid_after_relocation(tmp_path, sdk_sample):
    root, binary = sdk_sample
    _write_manifest(root, binary)
    relocated = root.rename(tmp_path / "relocated-sdk")
    manifest = ArtifactManifest.load(relocated / artifact_manifest.SDK_MANIFEST_NAME)

    resolved = manifest.resolve_extension(EXTENSION, expected_target=TARGET)
    assert resolved.path == relocated / binary.relative_to(root)


def test_sdk_manifest_rejects_path_escape(tmp_path):
    outside = tmp_path / "outside.so"
    outside.write_bytes(b"native")
    manifest = ArtifactManifest.load(_write_manifest(tmp_path / "sdk", outside))
    with pytest.raises(ArtifactManifestError, match="escapes SDK root"):
        manifest.resolve_extension(EXTENSION)


def test_sdk_manifest_rejects_missing_and_tampered_payload(sdk_sample):
    root, binary = sdk_sample
    manifest = ArtifactManifest.load(_write_manifest(root, binary))

    binary.write_bytes(b"tampered")
    with pytest.raises(ArtifactManifestError, match="hash mismatch"):
        manifest.resolve_extension(EXTENSION)

    binary.unlink()
    with pytest.raises(ArtifactManifestError, match="is missing"):
        manifest.resolve_extension(EXTENSION)


def test_explicit_build_manifest_uses_exact_absolute_artifact(tmp_path, sdk_sample, monkeypatch):
    root, stale = sdk_sample
    _write_manifest(root, stale)
    build_root = tmp_path / "build"
    binary = build_root / "bin/sample.so"
    binary.parent.mkdir(parents=True)
    binary.write_bytes(b"fresh")
    manifest_path = _write_manifest(build_root, binary, build=True)
    monkeypatch.setenv("TERMIN_ARTIFACT_MANIFEST", str(manifest_path))
    monkeypatch.setenv("TERMIN_SDK", str(root))

    command = object.__new__(TerminCMakeBuildExt)
    assert command._find_binding_module("termin.sample", TARGET).path == binary


def test_sdk_selection_never_falls_back_to_competing_checkout_artifact(tmp_path, monkeypatch):
    sdk_root = tmp_path / "sdk"
    _write_manifest(sdk_root)
    competing = tmp_path / "build/Release/bin" / f"{TARGET}.so"
    competing.parent.mkdir(parents=True)
    competing.write_bytes(b"stale")
    monkeypatch.delenv("TERMIN_ARTIFACT_MANIFEST", raising=False)
    monkeypatch.setenv("TERMIN_SDK", str(sdk_root))
    monkeypatch.chdir(tmp_path)

    command = object.__new__(TerminCMakeBuildExt)
    with pytest.raises(ArtifactManifestError, match="has no entry"):
        command._find_binding_module("termin.sample", TARGET)


@pytest.mark.parametrize(
    "field, value, message",
    [
        ("kind", "shared-library", "expected 'python-extension'"),
        ("target", "wrong-target", "target mismatch"),
    ],
)
def test_manifest_rejects_wrong_extension_metadata(sdk_sample, field, value, message):
    root, binary = sdk_sample
    path = _write_manifest(root, binary)
    data = json.loads(path.read_text(encoding="utf-8"))
    data["artifacts"][0][field] = value
    with pytest.raises(ArtifactManifestError, match=message):
        ArtifactManifest(path, data).resolve_extension(EXTENSION, expected_target=TARGET)


def test_manifest_rejects_wrong_abi(sdk_sample):
    root, binary = sdk_sample
    threaded = not PythonAbiIdentity.current().free_threaded
    abi = PythonAbiIdentity(
        version="3.14",
        soabi=f"cpython-314{'t' if threaded else ''}-x86_64-linux-gnu",
        free_threaded=threaded,
        py_gil_disabled=threaded,
    )
    manifest = ArtifactManifest.load(_write_manifest(root, binary, abi=abi))
    with pytest.raises(ArtifactManifestError, match="ABI mismatch"):
        manifest.resolve_extension(EXTENSION)


def test_local_version_is_content_stable_and_changes_with_payload(sdk_sample, monkeypatch):
    sdk_root, binary = sdk_sample
    _write_manifest(sdk_root, binary)
    monkeypatch.delenv("TERMIN_ARTIFACT_MANIFEST", raising=False)
    monkeypatch.delenv("TERMIN_PYTHON_PACKAGE_VERSION", raising=False)
    monkeypatch.setenv("TERMIN_SDK", str(sdk_root))

    first = TerminCMakeBuildExt.compute_local_version("0.1.0")
    binary.touch()
    assert TerminCMakeBuildExt.compute_local_version("0.1.0") == first

    binary.write_bytes(b"second")
    _write_manifest(sdk_root, binary)
    second = TerminCMakeBuildExt.compute_local_version("0.1.0")
    assert second != first
    assert second.startswith("0.1.0+sdk")


def test_explicit_package_release_version_omits_sdk_local_version(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setenv("TERMIN_PYTHON_PACKAGE_VERSION", "0.2.0")

    assert TerminCMakeBuildExt.compute_local_version("0.1.0") == "0.2.0"


def test_wheelhouse_verification_rejects_stale_version_and_payload(sdk_sample, capsys):
    sdk_root, binary = sdk_sample
    manifest = ArtifactManifest.load(_write_manifest(sdk_root, binary))
    abi = manifest.python_abi
    version = f"0.1.0+sdk{manifest.native_build_id}"
    runtime = {
        "schema": sdk_verification.RUNTIME_MANIFEST_SCHEMA,
        "native_build_id": manifest.native_build_id,
        "python_abi": abi.to_dict(),
        "distributions": [{"name": "termin-sample", "version": version}],
    }
    (sdk_root / "python-runtime-manifest.json").write_text(json.dumps(runtime), encoding="utf-8")
    wheel_dir = sdk_root / "wheels"
    wheel_dir.mkdir()

    def publish(wheel_version: str, payload: bytes) -> None:
        info = f"termin_sample-{wheel_version}.dist-info"
        tag = f"cp{abi.version.replace('.', '')}-{abi.wheel_abi_tag}-any"
        with zipfile.ZipFile(wheel_dir / "termin_sample.whl", "w") as archive:
            archive.writestr(f"{info}/METADATA", f"Name: termin-sample\nVersion: {wheel_version}\n")
            archive.writestr(f"{info}/WHEEL", f"Wheel-Version: 1.0\nTag: {tag}\n")
            archive.writestr(f"termin/sample/{binary.name}", payload)
        # Keep the wheel index valid so verification reaches the SDK metadata and payload.
        write_local_wheel_manifest(wheel_dir, sdk_prefix=sdk_root, expected_wheel_count=1)

    publish(version, b"native")
    assert sdk_verification.verify_python_wheelhouse(sdk_root) == 0

    publish("0.1.0+sdkstale", b"native")
    assert sdk_verification.verify_python_wheelhouse(sdk_root) == 1
    assert "wheel version mismatch" in capsys.readouterr().err

    publish(version, b"tampered")
    assert sdk_verification.verify_python_wheelhouse(sdk_root) == 1
    assert "wheel native payload hash mismatch" in capsys.readouterr().err
