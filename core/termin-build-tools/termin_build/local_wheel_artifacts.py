"""Build identity and atomic publication for first-party SDK wheels."""

from __future__ import annotations

from collections.abc import Callable, Sequence
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import sys
import tempfile
import uuid

from .artifact_manifest import (
    ArtifactManifest,
    ArtifactManifestError,
    SDK_MANIFEST_KIND,
    SDK_MANIFEST_NAME,
)
from .package_manifest import PackageEntry
from .python_abi import PythonAbiIdentity


LOCAL_WHEEL_MANIFEST_NAME = "termin-local-wheel-artifacts.json"
LOCAL_WHEEL_MANIFEST_SCHEMA = 1
LOCAL_WHEEL_MANIFEST_KIND = "termin-local-wheel-artifact-set"


class LocalWheelArtifactError(RuntimeError):
    """The local wheel set is incomplete, stale, mixed, or corrupted."""


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _wheel_entries(wheel_dir: Path) -> list[dict[str, str]]:
    return [{"filename": wheel.name, "sha256": _sha256_file(wheel)} for wheel in sorted(wheel_dir.glob("*.whl"))]


def _artifact_manifest(sdk_prefix: Path) -> ArtifactManifest:
    try:
        manifest = ArtifactManifest.load(sdk_prefix / SDK_MANIFEST_NAME)
        manifest.require_kind(SDK_MANIFEST_KIND)
        manifest.validate_all(expected_python_abi=manifest.python_abi)
        return manifest
    except (ArtifactManifestError, OSError) as error:
        raise LocalWheelArtifactError(
            f"cannot validate SDK artifact manifest: {error}"
        ) from error


def write_local_wheel_manifest(
    wheel_dir: Path,
    *,
    sdk_prefix: Path,
    expected_wheel_count: int,
) -> Path:
    artifact_manifest = _artifact_manifest(sdk_prefix)
    wheels = _wheel_entries(wheel_dir)
    if len(wheels) != expected_wheel_count:
        raise LocalWheelArtifactError(
            f"expected {expected_wheel_count} local wheels, found {len(wheels)} under {wheel_dir}"
        )
    payload = {
        "schema": LOCAL_WHEEL_MANIFEST_SCHEMA,
        "manifest_kind": LOCAL_WHEEL_MANIFEST_KIND,
        "native_build_id": artifact_manifest.native_build_id,
        "python_abi": artifact_manifest.python_abi.to_dict(),
        "wheels": wheels,
    }
    output = wheel_dir / LOCAL_WHEEL_MANIFEST_NAME
    output.write_text(
        json.dumps(payload, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    return output


def _read_local_wheel_set(
    wheel_dir: Path,
    *,
    expected_wheel_count: int | None = None,
) -> tuple[dict[str, object], PythonAbiIdentity]:
    manifest_path = wheel_dir / LOCAL_WHEEL_MANIFEST_NAME
    try:
        for path in wheel_dir.iterdir():
            if path.is_symlink() or not path.is_file():
                raise LocalWheelArtifactError(f"unexpected entry in local wheel directory: {path}")
        payload = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise LocalWheelArtifactError(f"cannot read local wheel artifact manifest {manifest_path}: {error}") from error
    if not isinstance(payload, dict):
        raise LocalWheelArtifactError("local wheel artifact manifest must be an object")
    if payload.get("schema") != LOCAL_WHEEL_MANIFEST_SCHEMA:
        raise LocalWheelArtifactError("unsupported local wheel artifact schema")
    if payload.get("manifest_kind") != LOCAL_WHEEL_MANIFEST_KIND:
        raise LocalWheelArtifactError("invalid local wheel artifact manifest kind")

    declared = payload.get("wheels")
    if not isinstance(declared, list):
        raise LocalWheelArtifactError("local wheel artifact list is missing")
    actual_entries = _wheel_entries(wheel_dir)
    if declared != actual_entries:
        raise LocalWheelArtifactError("local wheel files do not match their artifact manifest")
    allowed_files = {
        LOCAL_WHEEL_MANIFEST_NAME,
        *(entry["filename"] for entry in actual_entries),
    }
    unexpected = sorted(
        entry.name for entry in wheel_dir.iterdir() if entry.name not in allowed_files
    )
    if unexpected:
        raise LocalWheelArtifactError(
            "local wheel artifact directory contains unexpected entries: "
            + ", ".join(unexpected)
        )
    if expected_wheel_count is not None and len(actual_entries) != expected_wheel_count:
        raise LocalWheelArtifactError(
            f"expected {expected_wheel_count} local wheels, found {len(actual_entries)} under {wheel_dir}"
        )
    if not isinstance(payload.get("native_build_id"), str) or not payload["native_build_id"]:
        raise LocalWheelArtifactError("missing local wheel artifact native_build_id")
    try:
        abi = PythonAbiIdentity.from_mapping(
            payload.get("python_abi"),
            context="local wheel artifact Python ABI",
        )
    except RuntimeError as error:
        raise LocalWheelArtifactError(str(error)) from error
    return payload, abi


def validate_local_wheel_artifact_set(
    wheel_dir: Path,
    *,
    sdk_prefix: Path,
    expected_wheel_count: int | None = None,
) -> dict[str, object]:
    payload, wheel_abi = _read_local_wheel_set(wheel_dir, expected_wheel_count=expected_wheel_count)
    artifact_manifest = _artifact_manifest(sdk_prefix)
    if payload.get("native_build_id") != artifact_manifest.native_build_id:
        raise LocalWheelArtifactError("local wheel artifact native_build_id does not match the SDK")
    try:
        wheel_abi.require_matches(
            artifact_manifest.python_abi,
            context="local wheel artifact/SDK Python ABI",
        )
    except RuntimeError as error:
        raise LocalWheelArtifactError(str(error)) from error

    return payload


def require_wheel_output_dir(destination: Path) -> None:
    """Only replace empty directories or complete, possibly older, Termin sets."""
    if destination.is_symlink() or destination.name == "..":
        raise LocalWheelArtifactError(f"refusing to replace indirect path {destination}")
    if Path.cwd().resolve().is_relative_to(destination.resolve()):
        raise LocalWheelArtifactError(f"refusing to replace working directory or parent {destination}")
    if not destination.exists():
        return
    if not destination.is_dir() or (
        os.name == "nt" and destination.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT
    ):
        raise LocalWheelArtifactError(f"refusing to replace non-directory or link {destination}")
    if any(destination.iterdir()):
        try:
            _read_local_wheel_set(destination)
        except LocalWheelArtifactError as error:
            raise LocalWheelArtifactError(f"refusing to replace {destination}: {error}") from error


def _replace_directory(prepared: Path, destination: Path) -> None:
    # pip can take minutes. Check the directory again after the build.
    require_wheel_output_dir(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    backup = destination.with_name(f".{destination.name}.previous-{uuid.uuid4().hex}")
    had_destination = destination.exists()
    if had_destination:
        destination.replace(backup)
    try:
        if had_destination:
            require_wheel_output_dir(backup)
        prepared.replace(destination)
    except Exception:
        if had_destination and backup.exists():
            backup.replace(destination)
        raise
    if had_destination:
        shutil.rmtree(backup)


def build_local_wheel_artifact_set(
    *,
    repo_root: Path,
    sdk_prefix: Path,
    bindings_dir: Path,
    wheel_dir: Path,
    build_python: Path,
    packages: Sequence[PackageEntry],
    run: Callable[..., int],
    clear_build_caches: Callable[[Path], None],
    bundle_runtime_libraries: bool = False,
    package_version: str | None = None,
    jobs: int = 1,
) -> int:
    try:
        require_wheel_output_dir(wheel_dir)
    except (LocalWheelArtifactError, OSError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    wheel_dir.parent.mkdir(parents=True, exist_ok=True)
    bundle_runtime_libraries_value = "1" if bundle_runtime_libraries else "0"
    env = os.environ.copy()
    env.update(
        {
            "TERMIN_SDK": str(sdk_prefix),
            "TERMIN_BINDINGS_DIR": str(bindings_dir),
            "TERMIN_PIP_BUNDLE_LIBS": bundle_runtime_libraries_value,
            "TERMIN_PIP_COPY_TO_SOURCE": "0",
        }
    )
    if package_version is not None:
        env["TERMIN_PYTHON_PACKAGE_VERSION"] = package_version
        # A release matrix builds the same pure wheels with multiple Python
        # interpreters. Keep their ZIP metadata byte-identical so a shared
        # distribution cannot conceal ABI-dependent build output.
        env.setdefault("SOURCE_DATE_EPOCH", "946684800")
    build_tools = str(repo_root / "core" / "termin-build-tools")
    existing_pythonpath = env.get("PYTHONPATH")
    env["PYTHONPATH"] = build_tools if not existing_pythonpath else build_tools + os.pathsep + existing_pythonpath
    clear_build_caches(repo_root)

    with tempfile.TemporaryDirectory(
        prefix=f".{wheel_dir.name}.build-",
        dir=wheel_dir.parent,
    ) as temporary_root:
        prepared = Path(temporary_root) / "wheels"
        prepared.mkdir()
        pip_cmd = [str(build_python), "-m", "pip"]
        print("Using pip: " + " ".join(pip_cmd))
        print(f"TERMIN_PIP_BUNDLE_LIBS={bundle_runtime_libraries_value}")
        print("TERMIN_PIP_COPY_TO_SOURCE=0")
        print("")
        print("========================================")
        print(f"  Building {len(packages)} Termin wheels")
        print("========================================")
        print("")
        # SDK wheels consume prebuilt bindings and use --no-deps. Each package
        # owns its setuptools build tree. Keep pip processes in separate output
        # directories so duplicate filenames cannot overwrite each other.
        workers = min(jobs, max(1, len(packages)))
        print(f"Wheel build workers: {workers}", flush=True)

        def build_batch(index: int) -> int:
            output = prepared if workers == 1 else prepared.parent / f"batch-{index}"
            if workers > 1:
                output.mkdir()
            return run(
                [
                    *pip_cmd, "wheel", "--no-build-isolation", "--no-deps",
                    "--no-cache-dir", "--wheel-dir", str(output),
                    *(str(repo_root / package.path) for package in packages[index::workers]),
                ],
                cwd=repo_root,
                env=env,
            )

        if workers == 1:
            result = build_batch(0)
            if result != 0:
                return result
        else:
            with ThreadPoolExecutor(max_workers=workers) as pool:
                results = list(pool.map(build_batch, range(workers)))
            for index, result in enumerate(results):
                if result != 0:
                    print(f"ERROR: wheel batch {index} failed ({result})", file=sys.stderr)
                    return result
            for wheel in prepared.parent.glob("batch-*/*.whl"):
                destination = prepared / wheel.name
                if destination.exists():
                    print(f"ERROR: duplicate wheel {wheel.name}", file=sys.stderr)
                    return 1
                wheel.replace(destination)
        try:
            write_local_wheel_manifest(
                prepared,
                sdk_prefix=sdk_prefix,
                expected_wheel_count=len(packages),
            )
            validate_local_wheel_artifact_set(
                prepared,
                sdk_prefix=sdk_prefix,
                expected_wheel_count=len(packages),
            )
            _replace_directory(prepared, wheel_dir)
        except (LocalWheelArtifactError, OSError) as error:
            print(
                f"ERROR: failed to prepare local wheel artifacts: {error}",
                file=sys.stderr,
            )
            return 1
    return 0


def compose_local_wheel_artifact_set(
    primary: Path,
    additions: Sequence[tuple[Path, Path, int]],
    destination: Path,
    *,
    sdk_prefix: Path,
    expected_primary_wheel_count: int,
) -> None:
    """Atomically combine validated first-party wheel sets."""
    validate_local_wheel_artifact_set(
        primary,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=expected_primary_wheel_count,
    )
    for wheel_dir, input_sdk, expected_count in additions:
        validate_local_wheel_artifact_set(
            wheel_dir,
            sdk_prefix=input_sdk,
            expected_wheel_count=expected_count,
        )

    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix=f".{destination.name}.compose-",
        dir=destination.parent,
    ) as temporary_root:
        prepared = Path(temporary_root) / "wheels"
        prepared.mkdir()
        for source in (primary, *(item[0] for item in additions)):
            for wheel in sorted(source.glob("*.whl")):
                target = prepared / wheel.name
                if target.exists():
                    raise LocalWheelArtifactError(
                        f"composed SDK wheel collision for {wheel.name}"
                    )
                shutil.copy2(wheel, target)
        expected_total = expected_primary_wheel_count + sum(
            item[2] for item in additions
        )
        write_local_wheel_manifest(
            prepared,
            sdk_prefix=sdk_prefix,
            expected_wheel_count=expected_total,
        )
        validate_local_wheel_artifact_set(
            prepared,
            sdk_prefix=sdk_prefix,
            expected_wheel_count=expected_total,
        )
        _replace_directory(prepared, destination)


def publish_local_wheel_artifact_set(
    source: Path,
    destination: Path,
    *,
    sdk_prefix: Path,
    expected_wheel_count: int,
) -> None:
    source_payload = validate_local_wheel_artifact_set(
        source,
        sdk_prefix=sdk_prefix,
        expected_wheel_count=expected_wheel_count,
    )
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix=f".{destination.name}.publish-",
        dir=destination.parent,
    ) as temporary_root:
        prepared = Path(temporary_root) / "wheels"
        shutil.copytree(source, prepared)
        published_payload = validate_local_wheel_artifact_set(
            prepared,
            sdk_prefix=sdk_prefix,
            expected_wheel_count=expected_wheel_count,
        )
        if published_payload != source_payload:
            raise LocalWheelArtifactError("published wheel artifact set differs from the runtime input")
        _replace_directory(prepared, destination)
