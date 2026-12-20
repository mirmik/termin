from __future__ import annotations

import json
from pathlib import Path

import pytest

from termin_build import artifact_manifest
from termin_build.local_wheel_artifacts import (
    LOCAL_WHEEL_MANIFEST_NAME,
    LocalWheelArtifactError,
    build_local_wheel_artifact_set,
    compose_local_wheel_artifact_set,
    publish_local_wheel_artifact_set,
    validate_local_wheel_artifact_set,
    write_local_wheel_manifest,
)
from termin_build.package_manifest import PackageEntry
from termin_build.python_abi import PythonAbiIdentity


def _write_sdk_manifest(sdk_prefix: Path) -> None:
    python_abi = PythonAbiIdentity.current()
    payload = {
        "schema": artifact_manifest.SCHEMA_VERSION,
        "manifest_kind": artifact_manifest.SDK_MANIFEST_KIND,
        "python_abi": python_abi.to_dict(),
        "native_build_id": artifact_manifest.compute_native_build_id([], python_abi),
        "artifacts": [],
    }
    sdk_prefix.mkdir(parents=True)
    (sdk_prefix / artifact_manifest.SDK_MANIFEST_NAME).write_text(
        json.dumps(payload),
        encoding="utf-8",
    )


def _packages() -> list[PackageEntry]:
    return [
        PackageEntry("one", "one", (), ()),
        PackageEntry("two", "two", (), ()),
    ]


def test_build_and_publish_use_one_canonical_wheel_payload(tmp_path: Path) -> None:
    sdk_prefix = tmp_path / "sdk"
    build_wheels = tmp_path / "build" / "termin-wheels"
    public_wheels = sdk_prefix / "wheels"
    _write_sdk_manifest(sdk_prefix)
    calls = []

    def run(command, *, cwd, env):
        calls.append((command, cwd, env))
        wheel_dir = Path(command[command.index("--wheel-dir") + 1])
        (wheel_dir / "one-1-py3-none-any.whl").write_bytes(b"one")
        (wheel_dir / "two-1-py3-none-any.whl").write_bytes(b"two")
        return 0

    result = build_local_wheel_artifact_set(
        repo_root=tmp_path,
        sdk_prefix=sdk_prefix,
        bindings_dir=tmp_path / "bindings",
        wheel_dir=build_wheels,
        build_python=tmp_path / "python",
        packages=_packages(),
        run=run,
        clear_build_caches=lambda root: calls.append(("clear", root)),
    )
    assert result == 0
    assert sum(1 for call in calls if isinstance(call, tuple) and len(call) == 3) == 1
    build_call = next(
        call for call in calls if isinstance(call, tuple) and len(call) == 3
    )
    assert build_call[2]["TERMIN_PIP_BUNDLE_LIBS"] == "0"

    publish_local_wheel_artifact_set(
        build_wheels,
        public_wheels,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=2,
    )

    source = validate_local_wheel_artifact_set(
        build_wheels,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=2,
    )
    published = validate_local_wheel_artifact_set(
        public_wheels,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=2,
    )
    assert published == source
    assert (public_wheels / LOCAL_WHEEL_MANIFEST_NAME).is_file()


@pytest.mark.parametrize("failure", [None, "exit", "collision"])
def test_parallel_wheel_batches_publish_only_complete_sets(tmp_path: Path, failure: str | None):
    sdk_prefix = tmp_path / "sdk"
    _write_sdk_manifest(sdk_prefix)
    destination = tmp_path / "wheels"

    def run(command, *, cwd, env):
        output = Path(command[command.index("--wheel-dir") + 1])
        package = Path(command[-1]).name
        assert command[-2] == str(output)
        if failure == "exit" and package == "two":
            return 7
        name = "one" if failure == "collision" else package
        (output / f"{name}-1-py3-none-any.whl").write_bytes(package.encode())
        return 0

    result = build_local_wheel_artifact_set(
        repo_root=tmp_path, sdk_prefix=sdk_prefix, bindings_dir=tmp_path / "bindings",
        wheel_dir=destination, build_python=tmp_path / "python", packages=_packages(),
        run=run, clear_build_caches=lambda root: None, jobs=8,
    )
    if failure:
        assert result != 0
        assert not destination.exists()
    else:
        assert result == 0
        validate_local_wheel_artifact_set(destination, sdk_prefix=sdk_prefix, expected_wheel_count=2)


def test_build_can_bundle_runtime_libraries(tmp_path: Path) -> None:
    sdk_prefix = tmp_path / "sdk"
    _write_sdk_manifest(sdk_prefix)
    build_env = None

    def run(command, *, cwd, env):
        nonlocal build_env
        build_env = env
        wheel_dir = Path(command[command.index("--wheel-dir") + 1])
        (wheel_dir / "one-1-py3-none-any.whl").write_bytes(b"one")
        return 0

    result = build_local_wheel_artifact_set(
        repo_root=tmp_path,
        sdk_prefix=sdk_prefix,
        bindings_dir=tmp_path / "bindings",
        wheel_dir=tmp_path / "wheels",
        build_python=tmp_path / "python",
        packages=[PackageEntry("one", "one", (), ())],
        run=run,
        clear_build_caches=lambda root: None,
        bundle_runtime_libraries=True,
        package_version="0.2.0",
    )

    assert result == 0
    assert build_env is not None
    assert build_env["TERMIN_PIP_BUNDLE_LIBS"] == "1"
    assert build_env["TERMIN_PYTHON_PACKAGE_VERSION"] == "0.2.0"
    assert build_env["SOURCE_DATE_EPOCH"] == "946684800"


def test_validation_rejects_tampered_wheel(tmp_path: Path) -> None:
    sdk_prefix = tmp_path / "sdk"
    wheel_dir = tmp_path / "wheels"
    _write_sdk_manifest(sdk_prefix)
    wheel_dir.mkdir()
    wheel = wheel_dir / "one-1-py3-none-any.whl"
    wheel.write_bytes(b"one")

    write_local_wheel_manifest(
        wheel_dir,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=1,
    )
    wheel.write_bytes(b"tampered")

    with pytest.raises(LocalWheelArtifactError, match="do not match"):
        validate_local_wheel_artifact_set(wheel_dir, sdk_prefix=sdk_prefix)


def test_failed_rebuild_preserves_previous_artifact_set(tmp_path: Path) -> None:
    sdk_prefix = tmp_path / "sdk"
    wheel_dir = tmp_path / "wheels"
    _write_sdk_manifest(sdk_prefix)
    wheel_dir.mkdir()
    previous_wheel = wheel_dir / "one-1-py3-none-any.whl"
    previous_wheel.write_bytes(b"previous")
    write_local_wheel_manifest(
        wheel_dir,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=1,
    )
    previous_manifest = (wheel_dir / LOCAL_WHEEL_MANIFEST_NAME).read_bytes()

    result = build_local_wheel_artifact_set(
        repo_root=tmp_path,
        sdk_prefix=sdk_prefix,
        bindings_dir=tmp_path / "bindings",
        wheel_dir=wheel_dir,
        build_python=tmp_path / "python",
        packages=[PackageEntry("one", "one", (), ())],
        run=lambda *args, **kwargs: 1,
        clear_build_caches=lambda root: None,
    )

    assert result == 1
    assert previous_wheel.read_bytes() == b"previous"
    assert (wheel_dir / LOCAL_WHEEL_MANIFEST_NAME).read_bytes() == previous_manifest


def test_composition_replaces_previous_set_with_primary_and_input_wheels(
    tmp_path: Path,
) -> None:
    sdk_prefix = tmp_path / "sdk"
    primary = tmp_path / "primary"
    addition = tmp_path / "addition"
    destination = tmp_path / "composed"
    _write_sdk_manifest(sdk_prefix)
    for wheel_dir, filename in (
        (primary, "graphics-1-py3-none-any.whl"),
        (addition, "core-1-py3-none-any.whl"),
    ):
        wheel_dir.mkdir()
        (wheel_dir / filename).write_bytes(filename.encode())
        write_local_wheel_manifest(
            wheel_dir,
            sdk_prefix=sdk_prefix,
            expected_wheel_count=1,
        )
    destination.mkdir()
    (destination / "stale-1-py3-none-any.whl").write_bytes(b"stale")
    write_local_wheel_manifest(destination, sdk_prefix=sdk_prefix, expected_wheel_count=1)

    compose_local_wheel_artifact_set(
        primary,
        ((addition, sdk_prefix, 1),),
        destination,
        sdk_prefix=sdk_prefix,
        expected_primary_wheel_count=1,
    )

    validate_local_wheel_artifact_set(
        destination,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=2,
    )
    assert not (destination / "stale-1-py3-none-any.whl").exists()


def test_composition_rejects_wheel_filename_collisions(tmp_path: Path) -> None:
    sdk_prefix = tmp_path / "sdk"
    primary = tmp_path / "primary"
    addition = tmp_path / "addition"
    _write_sdk_manifest(sdk_prefix)
    for wheel_dir in (primary, addition):
        wheel_dir.mkdir()
        (wheel_dir / "same-1-py3-none-any.whl").write_bytes(str(wheel_dir).encode())
        write_local_wheel_manifest(
            wheel_dir,
            sdk_prefix=sdk_prefix,
            expected_wheel_count=1,
        )

    with pytest.raises(LocalWheelArtifactError, match="wheel collision"):
        compose_local_wheel_artifact_set(
            primary,
            ((addition, sdk_prefix, 1),),
            tmp_path / "composed",
            sdk_prefix=sdk_prefix,
            expected_primary_wheel_count=1,
        )


@pytest.mark.parametrize(
    "kind",
    ["unrelated", "appears_later", "directory", "symlink", "unexpected_wheel"],
)
def test_wheel_publication_preserves_unmanaged_files(tmp_path, kind, capsys):
    sdk_prefix = tmp_path / "sdk"
    _write_sdk_manifest(sdk_prefix)
    destination = tmp_path / "output"
    actual = destination
    if kind == "symlink":
        actual = tmp_path / "other"
        actual.mkdir()
        try:
            destination.symlink_to(actual, target_is_directory=True)
        except OSError as error:
            pytest.skip(f"Cannot create symbolic links: {error}")
    else:
        actual.mkdir()
    original = actual / "one-1-py3-none-any.whl"
    original.write_bytes(b"old")
    if kind not in ("unrelated", "directory"):
        write_local_wheel_manifest(actual, sdk_prefix=sdk_prefix, expected_wheel_count=1)
    marker = actual / "notes"
    if kind == "unexpected_wheel":
        marker = actual / "other-1-py3-none-any.whl"
    if kind == "directory":
        marker.mkdir()
        marker = marker / "work.txt"
    if kind not in ("appears_later", "symlink"):
        marker.write_text("unrelated")
    calls = []

    def build(command, **kwargs):
        calls.append("pip")
        prepared = Path(command[command.index("--wheel-dir") + 1])
        (prepared / original.name).write_bytes(b"new")
        if kind == "appears_later":
            marker.write_text("unrelated")
        return 0

    result = build_local_wheel_artifact_set(
        repo_root=tmp_path,
        sdk_prefix=sdk_prefix,
        bindings_dir=tmp_path / "bindings",
        wheel_dir=destination,
        build_python=tmp_path / "python",
        packages=_packages()[:1],
        run=build,
        clear_build_caches=lambda root: calls.append("clear"),
    )
    assert result != 0
    assert "refusing to replace" in capsys.readouterr().err
    assert original.read_bytes() == b"old"
    if kind == "symlink":
        assert destination.is_symlink()
    else:
        assert marker.read_text() == "unrelated"
    assert calls == (["clear", "pip"] if kind == "appears_later" else [])


@pytest.mark.parametrize("kind", ["extra", "modified", "invalid_metadata", "symlink"])
def test_publisher_does_not_replace_a_folder_with_unrelated_contents(tmp_path, kind):
    sdk_prefix = tmp_path / "sdk"
    _write_sdk_manifest(sdk_prefix)
    source = tmp_path / "built"
    source.mkdir()
    (source / "one-1-py3-none-any.whl").write_bytes(b"new")
    write_local_wheel_manifest(source, sdk_prefix=sdk_prefix, expected_wheel_count=1)
    destination = tmp_path / "old"
    destination.mkdir()
    original = destination / "one-1-py3-none-any.whl"
    original.write_bytes(b"old")
    write_local_wheel_manifest(destination, sdk_prefix=sdk_prefix, expected_wheel_count=1)
    if kind == "extra":
        (destination / "keep").write_text("unchanged")
    elif kind == "modified":
        original.write_bytes(b"edited")
    elif kind == "invalid_metadata":
        (destination / LOCAL_WHEEL_MANIFEST_NAME).write_bytes(b"\xff")
    elif kind == "symlink":
        saved = tmp_path / "saved"
        original.rename(saved)
        try:
            original.symlink_to(saved)
        except OSError as error:
            pytest.skip(f"Cannot create symbolic links: {error}")
    before = {path.name: path.read_bytes() for path in destination.iterdir()}
    with pytest.raises(LocalWheelArtifactError, match="refusing to replace"):
        publish_local_wheel_artifact_set(
            source, destination, sdk_prefix=sdk_prefix, expected_wheel_count=1,
        )
    assert {path.name: path.read_bytes() for path in destination.iterdir()} == before
    assert original.is_symlink() == (kind == "symlink")
