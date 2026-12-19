"""Toolkit-neutral project settings state and mutation policy."""

from __future__ import annotations

from dataclasses import dataclass
import logging
from typing import Callable

from termin.project.settings import ProjectSettingsManager, RenderSyncMode
from termin.project.world_controller_selection import ProjectWorldControllerSelection


_logger = logging.getLogger(__name__)
RENDER_SYNC_MODES = tuple(RenderSyncMode)


def world_controller_selection_from_fields(
    module: str,
    type_name: str,
) -> ProjectWorldControllerSelection | None:
    """Convert the dialog's two fields without accepting a partial selection."""
    if not module.strip() and not type_name.strip():
        return None
    return ProjectWorldControllerSelection.from_dict(
        {"module": module, "type": type_name}
    )


@dataclass(frozen=True)
class ProjectSettingsSnapshot:
    render_sync_mode: RenderSyncMode
    build_output_dir: str
    application_id: str
    application_label: str
    version_code: int
    version_name: str
    world_controller: ProjectWorldControllerSelection | None
    player_width: int
    player_height: int
    player_fullscreen: bool
    player_vsync: bool
    player_target_fps: int
    player_software_cursor: bool
    ignored_resource_paths: tuple[str, ...]
    render_phase_names: tuple[str, ...]


class ProjectSettingsController:
    def __init__(
        self,
        manager: ProjectSettingsManager | None = None,
        *,
        on_resource_settings_changed: Callable[[], None] | None = None,
        on_render_settings_changed: Callable[[], None] | None = None,
    ) -> None:
        self._manager = manager or ProjectSettingsManager.instance()
        self._on_resource_settings_changed = on_resource_settings_changed
        self._on_render_settings_changed = on_render_settings_changed

    def load(self) -> ProjectSettingsSnapshot:
        if self._manager.project_path is None:
            _logger.error("Project settings requested without an open project")
            raise RuntimeError("no project is open")
        settings = self._manager.settings
        return ProjectSettingsSnapshot(
            render_sync_mode=settings.render_sync_mode,
            build_output_dir=settings.build_output_dir,
            application_id=settings.application.application_id,
            application_label=settings.application.label,
            version_code=settings.application.version_code,
            version_name=settings.application.version_name,
            world_controller=settings.world_controller,
            player_width=int(settings.player_window.width),
            player_height=int(settings.player_window.height),
            player_fullscreen=bool(settings.player_window.fullscreen),
            player_vsync=bool(settings.player_window.vsync),
            player_target_fps=settings.player_window.target_fps,
            player_software_cursor=settings.player_window.software_cursor,
            ignored_resource_paths=tuple(settings.ignored_resource_paths),
            render_phase_names=tuple(settings.render_phase_names),
        )

    def set_render_sync_mode(self, mode: RenderSyncMode) -> ProjectSettingsSnapshot:
        before = self.load()
        if before.render_sync_mode != mode:
            self._manager.set_render_sync_mode(mode)
            if self._on_render_settings_changed is not None:
                self._on_render_settings_changed()
        return self.load()

    def set_player_window(
        self,
        width: int,
        height: int,
        fullscreen: bool,
        vsync: bool,
        target_fps: int | None = None,
        software_cursor: bool | None = None,
    ) -> ProjectSettingsSnapshot:
        self._manager.set_player_window(
            int(width),
            int(height),
            bool(fullscreen),
            bool(vsync),
            target_fps,
            software_cursor,
        )
        return self.load()

    def save(self, snapshot: ProjectSettingsSnapshot) -> ProjectSettingsSnapshot:
        before = self.load()
        if before.render_sync_mode != snapshot.render_sync_mode:
            self._manager.set_render_sync_mode(snapshot.render_sync_mode)
            if self._on_render_settings_changed is not None:
                self._on_render_settings_changed()
        if (
            before.application_id != snapshot.application_id
            or before.application_label != snapshot.application_label
            or before.version_code != snapshot.version_code
            or before.version_name != snapshot.version_name
        ):
            self._manager.set_application_identity(
                snapshot.application_id,
                snapshot.application_label,
                snapshot.version_code,
                snapshot.version_name,
            )
        if before.world_controller != snapshot.world_controller:
            self._manager.set_world_controller(snapshot.world_controller)
        if (
            before.player_width != int(snapshot.player_width)
            or before.player_height != int(snapshot.player_height)
            or before.player_fullscreen != bool(snapshot.player_fullscreen)
            or before.player_vsync != bool(snapshot.player_vsync)
            or before.player_target_fps != snapshot.player_target_fps
            or before.player_software_cursor != snapshot.player_software_cursor
        ):
            self._manager.set_player_window(
                int(snapshot.player_width),
                int(snapshot.player_height),
                bool(snapshot.player_fullscreen),
                bool(snapshot.player_vsync),
                snapshot.player_target_fps,
                snapshot.player_software_cursor,
            )
        resource_before = (
            before.build_output_dir,
            before.ignored_resource_paths,
        )
        self._manager.set_build_output_dir(snapshot.build_output_dir)
        self._manager.set_ignored_resource_paths(list(snapshot.ignored_resource_paths))
        phases_changed = before.render_phase_names != snapshot.render_phase_names
        if phases_changed:
            self._manager.set_render_phase_names(list(snapshot.render_phase_names))
            if self._on_render_settings_changed is not None:
                self._on_render_settings_changed()
        saved = self.load()
        resource_after = (saved.build_output_dir, saved.ignored_resource_paths)
        if resource_after != resource_before and self._on_resource_settings_changed is not None:
            self._on_resource_settings_changed()
        return saved


__all__ = [
    "ProjectSettingsController",
    "ProjectSettingsSnapshot",
    "RENDER_SYNC_MODES",
    "world_controller_selection_from_fields",
]
