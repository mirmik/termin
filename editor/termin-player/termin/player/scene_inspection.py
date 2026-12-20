"""Query saved graphs or the live project catalog with `termin inspect`."""

from __future__ import annotations

import argparse
from collections import Counter
from difflib import get_close_matches
import json
from pathlib import Path
import sys

from termin.base import log
from termin.player.authoring_cli import read_scene_sources, reserve_json_output, resolve_authoring_project
from termin.player.project_authoring import AuthoringProject, open_authoring_project
from termin.player.project_runtime_support import iter_project_files
from termin.project_modules.scene_source import SceneSource, assemble_scene
from termin.scene import ComponentRegistry
from termin.scene.scene_overrides import FieldAddress
from termin_assets.data_asset import without_implicit_asset_metadata_writes


def _matches(query: str, *values: str | None) -> bool:
    return not query or any(query in value.casefold() for value in values if value)


def _selection(key: str, rows: list, limit: int | None) -> dict:
    return {key: rows[:limit], "matched": len(rows)}


def _overview(project: AuthoringProject) -> dict:
    root = project.project_root
    settings = project.settings

    def indexed(names):
        return {index: name for index, name in enumerate(names) if name}

    return {
        "scenes": sorted(
            Path(path).relative_to(root).as_posix()
            for path in iter_project_files(root) if path.lower().endswith(".scene")
        ),
        "asset_counts": dict(sorted(Counter(
            record.type_id for record in project.resource_manager.iter_asset_records()
        ).items())),
        "component_count": len(ComponentRegistry.instance().list_all()),
        "layers": indexed(settings.layer_names),
        "flags": indexed(settings.flag_names),
        "render_phases": indexed(settings.render_phase_names),
    }


def _source_path(project: AuthoringProject, source: str) -> str | None:
    if not source:
        return None
    path = Path(source)
    if path.is_relative_to(project.project_root):
        path = path.relative_to(project.project_root)
    return path.as_posix()


def _assets(project: AuthoringProject, kind: str, query: str, limit: int | None) -> dict:
    rows = []
    for record in project.resource_manager.iter_asset_records():
        if kind and record.type_id != kind:
            continue
        source = _source_path(project, record.path)
        if _matches(query, record.name, record.type_id, record.uuid, source):
            rows.append({"type": record.type_id, "name": record.name, "uuid": record.uuid, "path": source})
    rows.sort(key=lambda row: (row["type"], row["name"], row["uuid"]))
    return _selection("assets", rows, limit)


def _component(name: str, query: str, limit: int | None) -> dict:
    from termin.inspect import InspectRegistry

    registry = ComponentRegistry.instance()
    if not registry.has(name):
        alternatives = get_close_matches(name, registry.list_all())
        hint = f" Did you mean {', '.join(alternatives)}?" if alternatives else " Try --components."
        raise ValueError(f"Unknown component {name!r}.{hint}")

    # The registry walks base classes first. Python components may redeclare
    # inherited paths, and an author can only address one field by that path.
    by_path = {field.path: field for field in InspectRegistry.instance().all_fields(name)}
    fields = []
    for field in by_path.values():
        if not _matches(query, field.path, field.label, field.kind):
            continue
        row = {
            "path": field.path, "kind": field.kind, "label": field.label,
            "declared_by": field.type_name, "serializable": field.is_serializable,
            "inspectable": field.is_inspectable,
        }
        if field.choices:
            row["choices"] = [{"value": choice.value, "label": choice.label} for choice in field.choices]
        if field.kind in ("int", "float", "double", "vec2", "vec3", "vec4"):
            row.update(min=field.min, max=field.max, step=field.step)
        fields.append(row)
    return {
        **registry.get_info(name), "requires": registry.requirements_of(name),
        **_selection("fields", fields, limit),
    }


def _catalog(project: AuthoringProject, args: argparse.Namespace) -> dict:
    if args.component:
        return {"components": [_component(name, args.search, args.limit) for name in args.component]}
    if args.components:
        registry = ComponentRegistry.instance()
        rows = [
            name for name in sorted(registry.list_all())
            if _matches(args.search, name, registry.category_of(name), registry.display_name_of(name))
        ]
        return _selection("components", rows, args.limit)
    if args.assets is None:
        report = _overview(project)
    else:
        report = _assets(project, args.assets, args.search, args.limit)
    diagnostics = []
    for issue in project.asset_issues:
        path = _source_path(project, issue.path)
        if args.assets and issue.type_id != args.assets:
            continue
        if _matches(args.search, path, issue.type_id):
            diagnostics.append({"code": issue.code, "type": issue.type_id, "path": path, "message": issue.message})
    return {**report, "diagnostics": diagnostics[:args.limit], "diagnostic_count": len(diagnostics)}


def _scene_source(path: Path, args: argparse.Namespace) -> SceneSource:
    project = resolve_authoring_project(args.project, path) if args.project is not None or args.catalog else None
    documents = read_scene_sources(path, project.parent if project else None)
    if args.catalog:
        with without_implicit_asset_metadata_writes(), open_authoring_project(project) as catalog:
            return assemble_scene(documents, catalog.resource_manager.get_prefab_by_uuid)
    if len(documents) == 1:
        return assemble_scene(documents)

    # Builtin field kinds are available without importing any project modules.
    from termin.bootstrap import bootstrap_player, shutdown_player

    try:
        bootstrap_player()
        return assemble_scene(documents)
    finally:
        shutdown_player()


def _scene_report(source: SceneSource, args: argparse.Namespace) -> dict:
    top = source.documents[-1]
    diagnostics = source.diagnostics()
    result = {
        "uuid": top.uuid, "chain": source.chain,
        "checks": {
            "project_types": "checked" if args.catalog else "unverified",
            "unverified_types": source.unverified_types,
        },
        "diagnostics": diagnostics, "diagnostic_count": len(diagnostics),
    }
    if args.document:
        result["document"] = top.data
        if source.resolved is not None:
            result["suppressed"] = [
                {"entity_uuid": uid, "component_type": name,
                 "file": source.owner(FieldAddress(uid, name, "suppressed"))}
                for uid, name in sorted(source.resolved.suppressed, key=lambda pair: (pair[0], pair[1] or ""))
            ]
    return result


def _graph(path: Path, args: argparse.Namespace) -> dict:
    if path.suffix.lower() == ".prefab":
        from termin.prefab.persistence import load_document

        document = load_document(path)
        roots = [document.data["root"]]
        result = {"uuid": document.uuid}
    elif path.suffix.lower() == ".scene":
        source = _scene_source(path, args)
        result = _scene_report(source, args)
        if args.document:
            return {"file": str(path), **result}
        data = source.checked_data()
        roots = data.get("entities", [])
        extensions = data.get("extensions", {})
        if not isinstance(extensions, dict) or not isinstance(extensions.get("render_mount", {}), dict):
            raise ValueError(f"{path}: extensions and render_mount must be objects")
        mount = extensions.get("render_mount", {})
        result["viewports"] = mount.get("viewport_configs", [])
        result["render_targets"] = mount.get("render_target_configs", [])
        for key in ("time_scale", "fixed_timestep"):
            if key in data:
                result[key] = data[key]
    else:
        raise ValueError(f"expected a .scene or .prefab file: {path}")

    rows = []

    def walk(entities, parent: str = "") -> None:
        if not isinstance(entities, list):
            raise ValueError(f"{path}: expected an array of entities under {parent!r}")
        for index, entity in enumerate(entities):
            if not isinstance(entity, dict):
                raise ValueError(f"{path}: invalid entity at {parent}[{index}]")
            uuid = entity.get("uuid", "")
            name = entity.get("name") or uuid or f"[{index}]"
            if not isinstance(name, str) or not isinstance(uuid, str):
                raise ValueError(f"{path}: expected string name and UUID at {parent}[{index}]")
            label = f"{parent}/{name}" if parent else name
            components = entity.get("components", [])
            if not isinstance(components, list) or not all(
                isinstance(item, dict) and isinstance(item.get("type"), str) for item in components
            ):
                raise ValueError(f"{path}: invalid components on {label}")
            types = [component["type"] for component in components]
            if _matches(args.search, label, uuid, *types):
                row = {"path": label, "uuid": uuid, "components": components if args.details else types}
                for key in ("pose", "scale", "layer", "flags", "enabled", "visible", "pickable", "selectable"):
                    if key in entity:
                        row[key] = entity[key]
                rows.append(row)
            walk(entity.get("children", []), label)

    walk(roots)
    return {"file": str(path), **result, **_selection("entities", rows, args.limit)}


def _inspect(args: argparse.Namespace) -> dict:
    if args.file is not None:
        path = args.file.expanduser()
        if not path.is_absolute() and (args.project is not None or not path.is_file()):
            path = resolve_authoring_project(args.project).parent / path
        return _graph(path.resolve(), args)
    with without_implicit_asset_metadata_writes(), open_authoring_project(resolve_authoring_project(args.project)) as project:
        return {"project": str(project.project_file), **_catalog(project, args)}


def main() -> int:
    parser = argparse.ArgumentParser(
        prog="termin inspect",
        description="Print one JSON report. With no selector, list scenes, asset counts,\n"
                    "named layers, flags and render phases. Catalog queries load project\n"
                    "modules. File queries use saved data unless --catalog is set.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""Examples
  termin inspect --assets mesh --search cube
  termin inspect --components --search light
  termin inspect --component LightComponent --search shadow
  termin inspect Scenes/Main.scene --search CameraComponent --details --limit 2
  termin inspect Scenes/City.scene --document
  termin inspect Scenes/CityNight.scene --catalog --details
  termin inspect Prefabs/Span.prefab

Graph search matches entity paths, entity UUIDs and component type names.
--details includes the saved data without extending the search to its values.
With --component, the limit and matched count apply to each type separately.

Exit status
  0  Query succeeded. Check diagnostic_count for catalog issues.
  1  Query failed. See the JSON error field.
  2  Invalid arguments. Usage is written to stderr without a JSON report.""",
    )
    parser.add_argument("--project", type=Path, help=".terminproj file or directory (default: discover)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("file", nargs="?", type=Path, help="Visible scene graph or saved prefab with local transforms")
    mode.add_argument("--components", action="store_true", help="List registered component types")
    mode.add_argument("--component", action="append", metavar="TYPE", help="Show requirements and fields (repeatable)")
    mode.add_argument("--assets", nargs="?", const="", metavar="TYPE", help="List assets, optionally by type, e.g. mesh")
    parser.add_argument("--search", default="", help="Case-insensitive substring in a graph, list or component fields")
    parser.add_argument("--limit", type=int, help="Maximum rows to return, matched counts all matches")
    parser.add_argument("--details", action="store_true", help="Include saved component data in graph rows")
    parser.add_argument("--document", action="store_true", help="Show the exact selected .scene document and diagnostics")
    parser.add_argument("--catalog", action="store_true", help="Load trusted project modules and resolve scene prefabs")
    parser.add_argument("--verbose", action="store_true", help="Include SDK startup logs on stderr")
    args = parser.parse_args()
    args.search = args.search.casefold()
    if (args.document or args.catalog) and (args.file is None or args.file.suffix.lower() != ".scene"):
        parser.error("--document and --catalog require a .scene file")
    if args.document and (args.details or args.search or args.limit):
        parser.error("--document shows the complete file and cannot be filtered or combined with --details")
    if args.details and args.file is None:
        parser.error("--details requires a .scene or .prefab")
    if args.limit is not None and args.limit < 1:
        parser.error("--limit must be positive")
    if (args.search or args.limit) and not (args.file or args.component or args.components or args.assets is not None):
        parser.error("--search and --limit require a file, --component, --components or --assets")

    with reserve_json_output() as output:
        if not args.verbose:
            log.set_level(log.WARN)
        try:
            report = {"ok": True, **_inspect(args)}
            print(json.dumps(report, ensure_ascii=False, allow_nan=False), file=output)
        except Exception as error:
            print(f"termin inspect: {error}", file=sys.stderr)
            print(json.dumps({"ok": False, "error": str(error)}, ensure_ascii=False), file=output)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
