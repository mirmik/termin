"""Read a project's scene sources and publish only the edited derived layer."""

from __future__ import annotations

from collections.abc import Callable
from copy import deepcopy
from dataclasses import dataclass
import json
import logging
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
from tempfile import NamedTemporaryFile
from typing import Any
from uuid import uuid4


_log = logging.getLogger(__name__)
_VERSION = "1.0"


def _scene_path(root: Path, path: str | Path) -> Path:
    absolute = (root / path).resolve()
    if not absolute.is_relative_to(root) or absolute == root:
        raise ValueError(f"{path}: scene is outside project root {root}")
    if absolute.suffix != ".scene":
        raise ValueError(f"{path}: expected a .scene file")
    return absolute


def _require_uuid(value: object, field: str) -> None:
    # Existing scene projects may use stable, human-readable identifiers.
    if not isinstance(value, str) or not value.strip() or "\0" in value:
        raise ValueError(f"{field} must be a non-empty UUID without NUL characters")


def _canonical_reference(path: object) -> bool:
    if not isinstance(path, str) or "\0" in path or "\\" in path or PureWindowsPath(path).anchor:
        return False
    relative = PurePosixPath(path)
    return ".." not in relative.parts and relative.as_posix() == path and relative.suffix == ".scene"


def _validate_layer(data: dict[str, Any]) -> None:
    if any(key in data for key in ("scene", "scenes", "entities")):
        raise ValueError("derived_scene cannot also contain a full scene")
    if data.get("version") != _VERSION:
        raise ValueError(f"unsupported derived_scene version {data.get('version')!r}")
    layer = data.get("derived_scene")
    if not isinstance(layer, dict):
        raise ValueError("derived_scene must be an object")
    _require_uuid(layer.get("uuid"), "derived_scene.uuid")
    if not isinstance(layer.get("overrides"), dict):
        raise ValueError("derived_scene.overrides must be an object")
    base = layer.get("base")
    if not isinstance(base, dict):
        raise ValueError("derived_scene.base must be an object")
    _require_uuid(base.get("uuid"), "derived_scene.base.uuid")
    path = base.get("path")
    if not _canonical_reference(path):
        raise ValueError(f"derived_scene.base.path must be a canonical project-relative .scene path, got {path!r}")


@dataclass(frozen=True, slots=True)
class SceneDocument:
    """One source file. The full graph, if present, is a view into the raw document."""

    path: Path
    data: dict[str, Any]
    scene: dict[str, Any] | None

    @property
    def uuid(self) -> str:
        if self.scene is not None:
            return self.scene.get("uuid", "")
        return self.data["derived_scene"]["uuid"]

    @property
    def overrides(self) -> dict[str, Any] | None:
        return None if self.scene is not None else self.data["derived_scene"]["overrides"]

    def with_overrides(self, overrides: dict[str, Any]) -> SceneDocument:
        """Replace the local edits without sharing mutable data with either input."""
        if self.scene is not None:
            raise ValueError(f"{self.path}: a full scene has no overrides")
        if not isinstance(overrides, dict):
            raise ValueError(f"{self.path}: derived_scene.overrides must be an object")
        layer = {**self.data["derived_scene"], "overrides": overrides}
        return SceneDocument(self.path, deepcopy({**self.data, "derived_scene": layer}), None)


def read_scene_document(path: Path, *, read_bytes: Callable[[Path], bytes] = Path.read_bytes) -> SceneDocument:
    """Read one file without following its base or requiring a project for standalone scenes."""
    from .scene_file import extract_scene_data

    path = path.resolve()
    try:
        data = json.loads(read_bytes(path).decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError(f"{path}: invalid scene JSON: {error}") from error
    if isinstance(data, dict) and "derived_scene" in data:
        try:
            _validate_layer(data)
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error
        return SceneDocument(path, data, None)
    return SceneDocument(path, data, extract_scene_data(data, path))


def read_scene_chain(
    project_root: Path, path: str | Path | SceneDocument, *, read_bytes: Callable[[Path], bytes] = Path.read_bytes,
) -> tuple[SceneDocument, ...]:
    """Return sources in application order. A custom reader can track the exact bytes used for each layer."""
    root = Path(project_root).resolve()
    if isinstance(path, SceneDocument):
        # A file-only reader can discover the project after identifying a
        # derived document. Apply the same boundary to its original snapshot.
        _scene_path(root, path.path)
        document = path
    else:
        document = read_scene_document(_scene_path(root, path), read_bytes=read_bytes)
    documents = [document]
    seen_paths = {document.path}
    seen_ids = {document.uuid}
    while document.scene is None:
        base = document.data["derived_scene"]["base"]
        try:
            target = _scene_path(root, base["path"])
            if target.relative_to(root).as_posix() != base["path"]:
                raise ValueError(f"non-canonical base path {base['path']!r} resolves to {target}")
            if target in seen_paths:
                raise ValueError("cycle in scene inheritance")
            document = read_scene_document(target, read_bytes=read_bytes)
            _require_uuid(document.uuid, "base scene UUID")
            if document.uuid != base["uuid"]:
                raise ValueError(f"base UUID mismatch, expected {base['uuid']!r}, found {document.uuid!r}")
            if document.uuid in seen_ids:
                raise ValueError(f"duplicate scene UUID {document.uuid!r}")
        except (OSError, ValueError) as error:
            chain = " -> ".join(entry.path.relative_to(root).as_posix() for entry in documents)
            raise ValueError(f"Scene chain {chain} -> {base['path']}: {error}") from error
        seen_paths.add(target)
        seen_ids.add(document.uuid)
        documents.append(document)
    return tuple(reversed(documents))


def new_derived_document(project_root: Path, path: str | Path, base: SceneDocument) -> SceneDocument:
    """Describe a new layer without modifying its base or writing any files."""
    root = Path(project_root).resolve()
    destination = _scene_path(root, path)
    source = _scene_path(root, base.path)
    if destination == source:
        raise ValueError(f"{destination}: a scene cannot inherit from itself")
    if destination.exists():
        raise FileExistsError(f"Cannot create a derived scene over an existing document: {destination}")
    _require_uuid(base.uuid, f"{source}: base scene UUID")
    data = {
        "version": _VERSION,
        "derived_scene": {
            "uuid": str(uuid4()),
            "base": {"path": source.relative_to(root).as_posix(), "uuid": base.uuid},
            "overrides": {},
        },
    }
    _validate_layer(data)
    return SceneDocument(destination, data, None)


def write_scene_document(document: SceneDocument) -> None:
    """Atomically publish a derived file. The base chain is never rewritten."""
    path = document.path
    if document.scene is not None:
        raise ValueError(f"{path}: expected a derived document, cannot write a full scene")
    try:
        _validate_layer(document.data)
        path.parent.mkdir(parents=True, exist_ok=True)
        temporary = NamedTemporaryFile(
            mode="w", encoding="utf-8", dir=path.parent, prefix=f".{path.name}.", suffix=".tmp", delete=False,
        )
        try:
            with temporary:
                json.dump(document.data, temporary, ensure_ascii=False, indent=2, allow_nan=False)
                temporary.write("\n")
            os.replace(temporary.name, path)
        finally:
            Path(temporary.name).unlink(missing_ok=True)
    except (OSError, ValueError, TypeError):
        _log.exception("Could not save derived scene %s", path)
        raise
