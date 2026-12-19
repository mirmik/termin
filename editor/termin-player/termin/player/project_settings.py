"""Lightweight project settings reader for player runtimes.

The editor owns the full project settings model. Player needs only the
persisted runtime subset and imports the lightweight shared resource-path
policy rather than editor/app settings code.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path

from termin.project.player_window import ProjectPlayerWindowSettings
from termin.project.render_phases import PROJECT_RENDER_PHASE_CAPACITY, normalize_render_phase_names
from termin.project.resource_paths import (
    DEFAULT_BUILD_OUTPUT_DIR,
    SERVICE_RESOURCE_IGNORE_PATHS as SERVICE_RESOURCE_IGNORE_PATHS,
    normalize_build_output_dir,
    normalize_project_resource_paths,
)

ENTITY_CLASSIFICATION_NAME_COUNT = 64


@dataclass(frozen=True)
class ProjectRuntimeSettings:
    build_output_dir: str = DEFAULT_BUILD_OUTPUT_DIR
    ignored_resource_paths: tuple[str, ...] = field(default_factory=tuple)
    render_phase_names: tuple[str, ...] = field(
        default_factory=lambda: ("",) * PROJECT_RENDER_PHASE_CAPACITY
    )
    layer_names: tuple[str, ...] = field(
        default_factory=lambda: ("",) * ENTITY_CLASSIFICATION_NAME_COUNT
    )
    flag_names: tuple[str, ...] = field(
        default_factory=lambda: ("",) * ENTITY_CLASSIFICATION_NAME_COUNT
    )
    player_window: ProjectPlayerWindowSettings = field(default_factory=ProjectPlayerWindowSettings)
    background_scene_loading: bool = False

    @staticmethod
    def from_dict(data: dict[str, object]) -> "ProjectRuntimeSettings":
        return ProjectRuntimeSettings(
            build_output_dir=normalize_build_output_dir(
                data.get("build_output_dir", DEFAULT_BUILD_OUTPUT_DIR),
                warning=lambda message: _log_warning(f"[PlayerProjectSettings] {message}"),
            ),
            ignored_resource_paths=tuple(
                normalize_project_resource_paths(
                    data.get("ignored_resource_paths", []),
                    field_name="ignored_resource_paths",
                    warning=lambda message: _log_warning(f"[PlayerProjectSettings] {message}"),
                )
            ),
            render_phase_names=tuple(normalize_render_phase_names(data.get("render_phase_names"))),
            layer_names=_classification_names(data.get("layer_names"), "layer_names"),
            flag_names=_classification_names(data.get("flag_names"), "flag_names"),
            player_window=ProjectPlayerWindowSettings.from_dict(data.get("player_window")),
            background_scene_loading=_bool_field(
                data.get("background_scene_loading"), default=False, field_name="background_scene_loading"
            ),
        )


def load_project_runtime_settings(project_path: str | Path) -> ProjectRuntimeSettings:
    settings_path = Path(project_path) / "project_settings" / "project.json"
    if not settings_path.exists():
        return ProjectRuntimeSettings()

    try:
        data = json.loads(settings_path.read_text(encoding="utf-8"))
    except Exception as exc:
        _log_error(f"[PlayerProjectSettings] Failed to read project settings: {exc}")
        return ProjectRuntimeSettings()

    if not isinstance(data, dict):
        _log_error("[PlayerProjectSettings] Project settings root must be an object")
        return ProjectRuntimeSettings()

    return ProjectRuntimeSettings.from_dict(data)


def _classification_names(value: object, field_name: str) -> tuple[str, ...]:
    if value is None:
        return ("",) * ENTITY_CLASSIFICATION_NAME_COUNT
    if not isinstance(value, list) or len(value) != ENTITY_CLASSIFICATION_NAME_COUNT:
        raise ValueError(
            f"{field_name} must contain exactly {ENTITY_CLASSIFICATION_NAME_COUNT} indexed entries"
        )
    if any(not isinstance(name, str) for name in value):
        raise ValueError(f"{field_name} entries must be strings")
    return tuple(name.strip() for name in value)


def _bool_field(value: object, *, default: bool, field_name: str) -> bool:
    if value is None:
        return default
    if isinstance(value, bool):
        return value
    _log_warning(f"[PlayerProjectSettings] {field_name} must be a boolean, using {default}")
    return default


def _log_warning(message: str) -> None:
    from termin.base import log

    log.warning(message)


def _log_error(message: str) -> None:
    from termin.base import log

    log.error(message)
