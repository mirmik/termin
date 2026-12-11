"""Open a source project for offline scene authoring in the SDK Python."""

from __future__ import annotations

from collections.abc import Iterator
from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
from pathlib import Path
from threading import Lock
from typing import TYPE_CHECKING

from termin.player.project_runtime_support import SourceAssetIssue, open_source_project_resources
from termin.player.project_settings import PROJECT_RENDER_PHASE_CAPACITY, load_project_runtime_settings

if TYPE_CHECKING:
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.engine import SceneManager
    from termin.player.project_settings import ProjectRuntimeSettings


_LOG_PREFIX = "[ProjectAuthoring]"
_authoring_lock = Lock()


@dataclass(frozen=True)
class AuthoringProject:
    """Services available while an SDK authoring context is open."""

    project_file: Path
    settings: ProjectRuntimeSettings
    scene_manager: SceneManager
    resource_manager: DefaultResourceManager
    asset_issues: tuple[SourceAssetIssue, ...] = ()

    @property
    def project_root(self) -> Path:
        return self.project_file.parent


@contextmanager
def open_authoring_project(project_file: str | Path) -> Iterator[AuthoringProject]:
    """Open a .terminproj in a dedicated SDK Python process.

    The context owns the process-wide project registries. It can be opened
    again after exit, and scenes managed by it are closed before module unload.
    """
    from termin.base import log
    from termin.bootstrap import bootstrap_player, shutdown_player
    from termin.engine import SceneManager, scene as engine_scene
    from termin.render import configure_project_render_phases
    from termin_assets import get_resource_manager

    project_file = Path(project_file).expanduser().resolve()
    if project_file.suffix.lower() != ".terminproj":
        raise ValueError(f"expected a .terminproj file: {project_file}")
    if not project_file.is_file():
        raise FileNotFoundError(f"project file does not exist: {project_file}")
    if not _authoring_lock.acquire(blocking=False):
        raise RuntimeError("an authoring project is already open in this process")

    with ExitStack() as cleanup:
        cleanup.callback(_authoring_lock.release)
        if get_resource_manager() is not None or engine_scene.tc_scene_registry_count() != 0:
            raise RuntimeError("opening an authoring project requires an unused SDK process")
        try:
            cleanup.callback(shutdown_player)
            bootstrap_player()
            settings = load_project_runtime_settings(project_file.parent)
            cleanup.callback(configure_project_render_phases, ("",) * PROJECT_RENDER_PHASE_CAPACITY)
            configure_project_render_phases(settings.render_phase_names)
            scene_manager = SceneManager()
            scene_manager.configure_entity_classification(settings.layer_names, settings.flag_names)
            asset_issues: list[SourceAssetIssue] = []
            resource_manager = cleanup.enter_context(open_source_project_resources(
                project_file.parent, log_prefix=_LOG_PREFIX, scene_manager=scene_manager, asset_issues=asset_issues,
            ))
            cleanup.callback(scene_manager.close_all_scenes)
        except Exception as error:
            log.error(f"{_LOG_PREFIX} Failed to open {project_file}: {error}")
            raise

        yield AuthoringProject(project_file, settings, scene_manager, resource_manager, tuple(asset_issues))
