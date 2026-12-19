"""Declared desktop resource roots, resolved against composed scenes."""

from __future__ import annotations

import json
from collections.abc import Iterable
from pathlib import Path, PurePosixPath

from .models import RuntimePackageExportDiagnostic


def _json_source(root: Path, name: str) -> Path:
    path = PurePosixPath(name)
    if (path.is_absolute() or path.as_posix() != name or ".." in path.parts
            or any(c in name for c in "\\:\0") or path.suffix != ".json"):
        raise ValueError(f"expected a portable project-relative JSON path, got {name!r}")
    source = (root / name).resolve()
    if not source.is_relative_to(root):
        raise ValueError(f"JSON source escapes project root: {name}")
    return source


def _components(entities: list):
    for entity in entities:
        if isinstance(entity, dict):
            yield from entity.get("components", [])
            yield from _components(entity.get("children", []))


def _strings(document: dict, key: str) -> list[str]:
    values = document.get(key, [])
    if not isinstance(values, list) or not all(isinstance(v, str) and v for v in values):
        raise ValueError(f"{key} must be a list of non-empty strings")
    return values


def export_includes(
    root: Path,
    package: Path,
    includes: Iterable[str],
    scenes: dict[str, dict],
    textures: dict[str, str],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> list[str]:
    """Merge UUID roots with scene refs and copy selected JSON without rewriting it."""
    fields: dict[str, set[str]] = {}
    files: dict[str, str] = {}
    for name in includes:
        try:
            if not name.endswith(".resources.json"):
                raise ValueError("expected a .resources.json descriptor")
            document = json.loads(_json_source(root, name).read_text(encoding="utf-8"))
            if not isinstance(document, dict) or not document or document.keys() - {"textures", "json_fields", "json_files"}:
                raise ValueError("expected resources with textures, json_fields or json_files")
            mapping = document.get("textures", {})
            if not isinstance(mapping, dict):
                raise ValueError("textures must map names to UUIDs")
            for key, uid in mapping.items():
                if (not key or not isinstance(uid, str) or not uid or len(uid.encode()) >= 64
                        or any(c in uid for c in "/\\:\0")):
                    raise ValueError(f"invalid texture reference {key!r}: {uid!r}")
                textures.setdefault(uid, key)
            for field in _strings(document, "json_fields"):
                component, _, key = field.partition(".")
                if not component or not key or "." in key:
                    raise ValueError(f"expected Component.field, got {field!r}")
                fields.setdefault(component, set()).add(key)
            for path in _strings(document, "json_files"):
                files.setdefault(path, name)
        except (OSError, ValueError) as error:
            diagnostics.append(RuntimePackageExportDiagnostic("error", name, str(error)))

    if fields:
        for identity, scene in scenes.items():
            for component in _components(scene.get("entities", [])):
                if not isinstance(component, dict) or not isinstance(component.get("data"), dict):
                    continue
                kind = component.get("type")
                for key in sorted(fields.get(kind, ())):
                    value = component["data"].get(key, "")
                    if not isinstance(value, str):
                        diagnostics.append(RuntimePackageExportDiagnostic(
                            "error", identity, f"{kind}.{key} must be a JSON path string",
                        ))
                    elif value:
                        files.setdefault(value, f"{identity} {kind}.{key}")

    paths = []
    for name, context in sorted(files.items()):
        try:
            payload = _json_source(root, name).read_bytes()
            json.loads(payload.decode("utf-8"))
            relative = "data/" + name
            destination = package / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(payload)
            paths.append(relative)
        except (OSError, ValueError) as error:
            diagnostics.append(RuntimePackageExportDiagnostic("error", context, f"{name}: {error}"))
    return paths
