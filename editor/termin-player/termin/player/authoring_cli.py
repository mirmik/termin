"""Project selection and machine-readable output for standalone SDK commands."""

from collections.abc import Callable
import os
import sys
from pathlib import Path
from typing import TextIO

from termin.scene.scene_document import SceneDocument, read_scene_chain, read_scene_document


def resolve_authoring_project(project: Path | None, source: Path | None = None) -> Path:
    if project is not None:
        project = project.expanduser().resolve()
        if project.suffix.lower() == ".terminproj" and not project.is_dir():
            return project
        directories = (project,)
    else:
        directory = source.parent if source is not None and source.is_absolute() else Path.cwd()
        directories = (directory, *directory.parents)

    for directory in directories:
        files = sorted(path for path in directory.glob("*.terminproj") if path.is_file())
        if len(files) > 1:
            raise ValueError(f"multiple .terminproj files in {directory}; pass one with --project")
        if files:
            return files[0]
    raise ValueError(f"could not find a .terminproj file from {directories[0]}; pass --project")


def read_scene_sources(
    path: Path, project_root: Path | None = None, *, read_bytes: Callable[[Path], bytes] = Path.read_bytes,
) -> tuple[SceneDocument, ...]:
    """Only derived documents need a project boundary. Keep external trial scenes readable."""
    if path.suffix.lower() != ".scene":
        raise ValueError(f"{path}: expected a .scene file")
    document = read_scene_document(path, read_bytes=read_bytes)
    if document.scene is not None:
        return (document,)
    if project_root is None:
        project_root = resolve_authoring_project(None, document.path).parent
    return read_scene_chain(project_root, document, read_bytes=read_bytes)


def reserve_json_output() -> TextIO:
    """Keep stdout for one JSON report, including during native process teardown."""
    sys.stdout.flush()
    output = os.fdopen(os.dup(sys.stdout.fileno()), "w", encoding="utf-8")
    os.dup2(sys.stderr.fileno(), sys.stdout.fileno())
    return output
