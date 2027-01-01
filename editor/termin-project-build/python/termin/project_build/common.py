"""Shared helpers for project build wrappers."""

from __future__ import annotations

import gc
import json
import os
from collections.abc import Iterator
from pathlib import Path


def iter_project_resource_files(project_root: Path, pattern: str = "*") -> Iterator[Path]:
    """Visit visible project files, pruning generated trees before import and export."""
    from termin.project.ignored_paths import is_path_ignored, project_ignored_roots
    from termin.project.settings import load_project_settings

    ignored = project_ignored_roots(project_root, load_project_settings(project_root))

    def fail(error: OSError) -> None:
        raise error

    for folder, directories, files in os.walk(project_root, onerror=fail):
        directory = Path(folder)
        # Exclude build scratch trees even when the project places its own
        # products elsewhere. Keep the same filters for every asset kind.
        directories[:] = sorted(
            name for name in directories
            if not name.startswith((".", "__"))
            and name not in {"build", "dist"}
            and not is_path_ignored(directory / name, ignored)
        )
        for name in sorted(files):
            if name.startswith("."):
                continue
            path = directory / name
            if path.match(pattern) and not is_path_ignored(path, ignored) and path.is_file():
                yield path


def find_project_or_standard_shader(project_root: Path, shader_name: str) -> Path:
    """Resolve project-deployed stdlib overrides before the SDK fallback."""
    matches = sorted(iter_project_resource_files(project_root, f"{shader_name}.shader"))
    if matches:
        return matches[0]
    return _standard_shader_path(shader_name)


def _standard_shader_path(shader_name: str) -> Path:
    from termin.stdlib import stdlib_root

    standard_path = stdlib_root() / "shaders" / f"{shader_name}.shader"
    if standard_path.is_file():
        return standard_path
    raise FileNotFoundError(f"shader asset '{shader_name}' was not found")


def initialize_project_build_runtime_state(log_prefix: str) -> None:
    """Initialize process runtime registries required while loading build assets."""
    try:
        from termin.bootstrap import bootstrap_runtime

        bootstrap_runtime()
    except Exception:
        from termin.base import log

        log.error(
            f"{log_prefix} Failed to initialize project build runtime state",
            exc_info=True,
        )
        raise


def initialize_project_build_player_runtime_state(log_prefix: str) -> None:
    """Initialize the Python-enabled registry contract used by desktop player bundles."""
    try:
        from termin.bootstrap import bootstrap_player

        bootstrap_player()
    except Exception:
        from termin.base import log

        log.error(
            f"{log_prefix} Failed to initialize desktop player build runtime state",
            exc_info=True,
        )
        raise


def preload_project_resources(project_root: Path, log_prefix: str) -> None:
    """Load project resources into runtime registries for non-editor builds."""
    try:
        from termin.default_assets.default_preloaders import create_default_preloaders
        from termin.default_assets.resource_manager import DefaultResourceManager
        from termin.project.settings import load_project_settings
        from termin.render import configure_project_render_phases

        # Standalone builds own the process registry until package validation
        # finishes. Editor builds already have their project's phases loaded.
        configure_project_render_phases(load_project_settings(project_root).render_phase_names)
        resource_manager = DefaultResourceManager.instance()
        processors = create_default_preloaders(resource_manager)
        by_extension = {
            extension: processor
            for processor in processors
            for extension in processor.extensions
        }
        pending: list[tuple[int, str]] = []
        project_shaders: set[str] = set()
        material_paths: list[Path] = []
        for path in iter_project_resource_files(project_root):
            extension = path.suffix.lower()
            processor = by_extension.get(extension)
            if processor is not None:
                pending.append((processor.priority, str(path)))
                if extension == ".shader":
                    project_shaders.add(path.stem)
                elif extension == ".material":
                    material_paths.append(path)

        _register_standard_shaders_for_project_materials(
            resource_manager, project_shaders, material_paths, log_prefix,
        )
        for _priority, path in sorted(pending, key=lambda item: (item[0], item[1])):
            by_extension[Path(path).suffix.lower()].on_file_added(path)
    except Exception:
        from termin.base import log
        log.error(f"{log_prefix} Failed to preload project resources", exc_info=True)


def _register_standard_shaders_for_project_materials(
    resource_manager,
    project_shaders: set[str],
    material_paths: list[Path],
    log_prefix: str,
) -> None:
    """Supply SDK dependencies missing from the project's import queue."""
    from termin.base import log
    from termin.default_assets.render.shader_asset import ShaderAsset
    for material_path in material_paths:
        try:
            document = json.loads(material_path.read_text(encoding="utf-8"))
            shader_name = document.get("shader") if isinstance(document, dict) else None
            if not isinstance(shader_name, str) or not shader_name:
                continue
            # The shader importer runs before materials and owns every visible
            # project file, including synchronized copies of standard shaders.
            if shader_name in project_shaders or resource_manager.get_shader_asset(shader_name) is not None:
                continue

            shader_path = _standard_shader_path(shader_name)
            shader_asset = ShaderAsset.from_file(shader_path, name=shader_name)
            resource_manager.register_shader_asset(
                shader_name,
                shader_asset,
                source_path=str(shader_path),
                uuid=shader_asset.uuid,
            )
        except Exception:
            log.error(
                f"{log_prefix} Failed to prepare shader dependency for "
                f"project material '{material_path}'",
                exc_info=True,
            )


def cleanup_project_build_runtime_state(log_prefix: str) -> None:
    """Release process-wide resource state created during project build."""
    try:
        from termin.default_assets.resource_manager import DefaultResourceManager

        DefaultResourceManager.shutdown_instance()
        gc.collect()
    except Exception:
        from termin.base import log

        log.error(f"{log_prefix} Failed to clean project build runtime state", exc_info=True)
    finally:
        from termin.project.render_phases import PROJECT_RENDER_PHASE_CAPACITY
        from termin.render import configure_project_render_phases

        configure_project_render_phases(("",) * PROJECT_RENDER_PHASE_CAPACITY)


def read_project_name(project_root: Path) -> str:
    project_files = sorted(project_root.glob("*.terminproj"))
    if not project_files:
        return project_root.name

    project_file = project_files[0]
    try:
        with open(project_file, "r", encoding="utf-8") as f:
            data = json.load(f)
    except Exception:
        return project_file.stem

    if not isinstance(data, dict):
        return project_file.stem

    name = data.get("name")
    if isinstance(name, str) and name != "":
        return name
    return project_file.stem
