"""Notify the active editor scene when its generated lighting file changes."""

from collections.abc import Callable

from termin.editor_core.project_file_watcher import FilePreLoader


class LightingFileProcessor(FilePreLoader):
    def __init__(self, resource_manager, on_changed: Callable[[str], None]) -> None:
        super().__init__(resource_manager)
        self._on_changed = on_changed

    @property
    def extensions(self) -> set[str]:
        return {".lighting"}

    @property
    def resource_type(self) -> str:
        return "baked_lighting"

    def on_initial_file_added(self, path: str) -> None:
        # Scene loading owns the initial attachment.
        return None

    def on_file_changed(self, path: str) -> None:
        self._on_changed(path)

    on_file_added = on_file_changed
    on_file_removed = on_file_changed
