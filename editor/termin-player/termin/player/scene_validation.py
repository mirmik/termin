"""Check a source scene against the SDK's project component and asset catalogues."""

from __future__ import annotations

import argparse
from collections.abc import Iterator
import json
import os
from pathlib import Path
import sys
from typing import Any

from termin.base import log
from termin.player.project_authoring import open_authoring_project
from termin.scene import ComponentRegistry
from termin.scene.scene_file import DuplicateEntityUuidError, matches_scene_resource_reference, read_scene_data


def _project_file(project: Path | None, scene: Path) -> Path:
    if project is not None:
        project = project.expanduser().resolve()
        if project.suffix.lower() == ".terminproj" and not project.is_dir():
            return project
        directories = (project,)
    else:
        directory = scene.parent if scene.is_absolute() else Path.cwd()
        directories = (directory, *directory.parents)

    for directory in directories:
        files = sorted(path for path in directory.glob("*.terminproj") if path.is_file())
        if len(files) > 1:
            raise ValueError(f"multiple .terminproj files in {directory}; pass one with --project")
        if files:
            return files[0]
    raise ValueError(f"could not find a .terminproj file from {directories[0]}; pass --project")


def _resource_references(value: Any, field: str = "") -> Iterator[tuple[str, str, Any]]:
    if isinstance(value, dict):
        if value.get("type") == "uuid":
            for resource_type in ("mesh", "material"):
                if matches_scene_resource_reference(value, resource_type):
                    yield field or "data", resource_type, value.get("uuid")
                    return
        for key, child in value.items():
            yield from _resource_references(child, f"{field}.{key}" if field else key)
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from _resource_references(child, f"{field}[{index}]")


def _validate_scene_data(scene_data: dict[str, Any], source: Path, resources) -> list[dict[str, Any]]:
    registry = ComponentRegistry.instance()
    diagnostics = []
    file = str(source)

    def diagnose(code: str, message: str, **location: Any) -> None:
        diagnostics.append({"code": code, "file": file, "message": message, **location})

    def check_component(component: object, location: dict) -> None:
        if not isinstance(component, dict):
            diagnose("invalid_scene", "component must be an object", **location)
            return
        type_name = component.get("type")
        if not isinstance(type_name, str) or not type_name or "\0" in type_name:
            diagnose("invalid_scene", "component type must be a nonempty string without NUL characters", **location)
            return

        location = {**location, "component_type": type_name}
        if not registry.has(type_name):
            diagnose("unknown_component", f"component type {type_name!r} is not registered", **location)

        for field, resource_type, uuid in _resource_references(component.get("data")):
            reference = {**location, "field": field, "resource_type": resource_type, "target_uuid": uuid}
            if not isinstance(uuid, str) or not uuid or "\0" in uuid:
                diagnose("invalid_resource_reference", f"{resource_type} reference requires a nonempty UUID", **reference)
            elif resources.get_runtime_asset_by_uuid(resource_type, uuid) is None:
                diagnose("missing_resource", f"{resource_type} UUID {uuid!r} is not registered", **reference)

    def walk_entities(entities: object, parent: str = "") -> None:
        if entities is None:
            return
        if not isinstance(entities, list):
            diagnose("invalid_scene", "entities or children must be an array", entity_path=parent)
            return
        for index, entity in enumerate(entities):
            if not isinstance(entity, dict):
                diagnose("invalid_scene", "entity must be an object", entity_path=f"{parent}[{index}]")
                continue
            uuid = entity.get("uuid")
            name = entity.get("name") or uuid or f"[{index}]"
            path = f"{parent}/{name}" if parent else str(name)
            location = {"entity_path": path, "entity_uuid": uuid}
            components = entity.get("components")
            if isinstance(components, list):
                for component in components:
                    check_component(component, location)
            elif components is not None:
                diagnose("invalid_scene", "components must be an array", **location)
            walk_entities(entity.get("children"), path)

    walk_entities(scene_data.get("entities"))
    return diagnostics


def _run_validation(scene: Path, project: Path | None) -> tuple[Path, list[dict[str, Any]], int]:
    scene = scene.expanduser()
    if project is None and scene.is_file():
        scene = scene.resolve()
    try:
        project_file = _project_file(project, scene)
    except (OSError, ValueError) as error:
        return scene.absolute(), [_fatal_diagnostic("project_error", scene.absolute(), error)], 2

    scene = project_file.parent / scene
    try:
        scene = scene.resolve()
        if scene.suffix.lower() != ".scene":
            raise ValueError("expected a .scene file")
        scene_data = read_scene_data(scene)
    except DuplicateEntityUuidError as error:
        diagnostic = _fatal_diagnostic("duplicate_entity_uuid", scene, error)
        diagnostic.update(
            entity_uuid=error.uuid,
            entity_path=error.entity_path,
            first_entity_path=error.first_path,
        )
        return scene, [diagnostic], 1
    except (OSError, ValueError) as error:
        return scene, [_fatal_diagnostic("invalid_scene", scene, error)], 1

    try:
        with open_authoring_project(project_file) as catalog:
            diagnostics = _validate_scene_data(scene_data, scene, catalog.resource_manager)
    except Exception as error:
        return scene, [_fatal_diagnostic("project_error", scene, error)], 2
    return scene, diagnostics, 1 if diagnostics else 0


def _fatal_diagnostic(code: str, scene: Path, error: Exception) -> dict[str, str]:
    log.error(f"[SceneValidation] {scene}: {error}")
    return {"code": code, "file": str(scene), "message": str(error)}


def _main() -> int:
    parser = argparse.ArgumentParser(prog="termin validate", description="Validate a source scene.")
    parser.add_argument("scene", type=Path, help="Project-relative or absolute .scene path")
    parser.add_argument("--project", type=Path, help=".terminproj file or project directory (default: discover)")
    args = parser.parse_args()

    # Reserve the original stdout for JSON. Modules and importers can also
    # write to stdout through native code while the project loads.
    sys.stdout.flush()
    with os.fdopen(os.dup(sys.stdout.fileno()), "w", encoding="utf-8") as output:
        os.dup2(sys.stderr.fileno(), sys.stdout.fileno())
        scene, diagnostics, exit_code = _run_validation(args.scene, args.project)
        print(json.dumps({"ok": exit_code == 0, "file": str(scene), "diagnostics": diagnostics}), file=output)
    return exit_code


if __name__ == "__main__":
    sys.exit(_main())
