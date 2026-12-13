"""Transitional built-in shader catalog and source lookup."""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path
from typing import Any


def builtin_shader_catalog_entry(uuid_value: str) -> dict[str, Any]:
    catalog = builtin_shader_catalog()
    shaders = catalog.get("shaders")
    if not isinstance(shaders, list):
        raise ValueError("Built-in shader catalog has no shader list")
    for entry in shaders:
        if isinstance(entry, dict) and entry.get("uuid") == uuid_value:
            return entry
    raise KeyError(f"Built-in shader catalog has no entry for '{uuid_value}'")


def builtin_shader_catalog() -> dict[str, Any]:
    catalog_path = builtin_shader_catalog_path()
    data = json.loads(catalog_path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ValueError(f"Built-in shader catalog is not an object: {catalog_path}")
    version = data.get("version")
    if version != 1:
        raise ValueError(f"Built-in shader catalog has unsupported version: {version}")
    return data


def builtin_shader_catalog_path() -> Path:
    filename = "engine-shader-catalog.json"
    for root in builtin_shader_roots():
        path = root / filename
        if path.exists():
            return path
    roots = ", ".join(str(root) for root in builtin_shader_roots())
    raise FileNotFoundError(f"Built-in shader catalog '{filename}' was not found in: {roots}")


def builtin_shader_source(filename: str) -> str:
    # A missing stage must not be silently borrowed from a different catalog.
    return (builtin_shader_catalog_path().parent / filename).read_text(encoding="utf-8")


def _repo_builtin_shader_root() -> Path | None:
    # The installed SDK can itself live inside a checkout. Only a source
    # import from the editor package should use the checkout's shader files.
    module = Path(__file__).resolve()
    for parent in module.parents:
        if parent.name == "editor" and module.is_relative_to(parent / "termin-project-build/python"):
            return parent.parent / "graphics/termin-graphics/resources/builtin_shaders"
    return None


def builtin_shader_roots() -> list[Path]:
    roots = []
    repo_builtin_root = _repo_builtin_shader_root()
    if repo_builtin_root is not None:
        roots.append(repo_builtin_root)

    sdk_env = os.environ.get("TERMIN_SDK")
    if sdk_env:
        roots.append(Path(sdk_env).resolve() / "share" / "termin" / "builtin_shaders")

    roots.append(Path(sys.prefix).resolve() / "share" / "termin" / "builtin_shaders")
    return roots
