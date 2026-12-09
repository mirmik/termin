"""Read the JSON scene graph shared by the SDK and its development hosts."""

import json
from pathlib import Path
from typing import Any


_RESOURCE_REFERENCE_MARKERS = {
    "mesh": ("tc_mesh", "mesh"),
    "material": ("tc_material", "material"),
    "sprite_asset": ("sprite_asset", "sprite"),
    "ui_document": ("ui_document", "ui_document"),
}


def matches_scene_resource_reference(value: dict[str, Any], resource_type: str) -> bool:
    """Match the explicit kind or role of a serialized resource reference."""
    kind, role = _RESOURCE_REFERENCE_MARKERS[resource_type]
    return value.get("kind") == kind or value.get("role") == role


def extract_scene_data(document: object, path: str | Path) -> dict[str, Any]:
    """Select and check the scene graph before creating a scene."""
    if not isinstance(document, dict):
        raise ValueError(f"{path}: scene JSON root must be an object")

    scene = document.get("scene")
    field = "scene"
    if scene is None:
        legacy_scenes = document.get("scenes")
        if isinstance(legacy_scenes, list) and legacy_scenes:
            scene = legacy_scenes[0]
            field = "scenes[0]"
        elif "entities" in document:
            scene = document
            field = "root"
        else:
            raise ValueError(f"{path}: scene file has no scene data")

    if not isinstance(scene, dict):
        raise ValueError(f"{path}: {field} must be a scene object")
    if "entities" in scene and not isinstance(scene["entities"], list):
        raise ValueError(f"{path}: {field}.entities must be an array")
    uuid = scene.get("uuid", "")
    if not isinstance(uuid, str) or "\0" in uuid:
        raise ValueError(f"{path}: Scene UUID must be a string without NUL characters")
    return scene


def read_scene_data(path: str | Path) -> dict[str, Any]:
    """Read a source .scene file and report JSON and structure errors with its path."""
    try:
        with open(path, encoding="utf-8") as stream:
            document = json.load(stream)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError(f"{path}: invalid scene JSON: {error}") from error
    return extract_scene_data(document, path)
