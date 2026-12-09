"""Save and restore project-local editor state for a scene."""

from __future__ import annotations

from contextlib import contextmanager
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import TYPE_CHECKING, Callable, Iterator

from termin.base import log
from termin.editor_core.debug_geometry import (
    legacy_debug_geometry,
    restore_debug_geometry,
    scene_debug_geometry_flags,
)

if TYPE_CHECKING:
    from termin.editor_core.editor_scene_attachment import EditorSceneAttachment
    from termin.scene import Entity


class EditorStateIO:
    """Collect and apply camera, selection, hierarchy, display and debug state."""

    def __init__(
        self,
        attachment: "EditorSceneAttachment | None",
        interaction_system=None,
    ) -> None:
        self._attachment = attachment
        self._interaction = interaction_system

        # Optional callbacks — wire from UI layer
        self.get_scene: Callable[[], object | None] | None = None
        self.get_expanded_entity_uuids: Callable[[], list[str] | None] | None = None
        self.set_expanded_entity_uuids: Callable[[list[str]], None] | None = None
        self.get_displays_data: Callable[[], list | None] | None = None
        self.set_displays_data: Callable[[list | None], None] | None = None
        self.on_entity_selected: Callable[["Entity"], None] | None = None

    # ------------------------------------------------------------------
    # Collect
    # ------------------------------------------------------------------

    def collect(self) -> dict:
        """Collect current editor state for saving."""
        editor_data: dict = {}

        # Camera. EditorSceneAttachment also keeps a live-session cache.
        if self._attachment is not None:
            camera_data = self._attachment.get_camera_data()
            if camera_data is not None:
                editor_data["camera"] = camera_data

        scene = self.get_scene() if self.get_scene is not None else None
        if scene is not None:
            editor_data["debug_geometry"] = scene_debug_geometry_flags(scene)

        # Selection
        if self._interaction is not None:
            selected = self._interaction.selection.selected
            if selected is not None and selected.valid():
                editor_data["selected_entity"] = selected.uuid

        # Displays
        if self.get_displays_data is not None:
            displays = self.get_displays_data()
            if displays is not None:
                editor_data["displays"] = displays

        # Expanded entities
        if self.get_expanded_entity_uuids is not None:
            expanded = self.get_expanded_entity_uuids()
            if expanded:
                editor_data["expanded_entities"] = expanded

        return editor_data

    # ------------------------------------------------------------------
    # Apply
    # ------------------------------------------------------------------

    def apply(self, editor_data: dict) -> None:
        """Apply editor state loaded from file."""
        # Camera
        camera_data = editor_data.get("camera")
        if camera_data is not None and self._attachment is not None:
            self._attachment.set_camera_data(camera_data)

        scene = self.get_scene() if self.get_scene is not None else None
        if scene is not None:
            values = (
                editor_data["debug_geometry"]
                if "debug_geometry" in editor_data else legacy_debug_geometry(camera_data)
            )
            restore_debug_geometry(scene, values)

        # Selection
        selected_uuid = editor_data.get("selected_entity")
        if selected_uuid and scene is not None:
            entity = scene.get_entity(selected_uuid)
            if entity is not None and entity.selectable:
                if self._interaction is not None:
                    self._interaction.selection.select(entity)
                if self.on_entity_selected is not None:
                    self.on_entity_selected(entity)

        # Displays (always call — may need to attach viewport_configs)
        if self.set_displays_data is not None:
            self.set_displays_data(editor_data.get("displays"))

        # Expanded entities
        expanded = editor_data.get("expanded_entities")
        if expanded is not None and self.set_expanded_entity_uuids is not None:
            self.set_expanded_entity_uuids(expanded)

    @contextmanager
    def stage_save(self, path: Path) -> Iterator[None]:
        """Prepare the state file and publish it when the scene save succeeds."""
        payload = json.dumps(self.collect(), ensure_ascii=False, indent=2)
        path.parent.mkdir(parents=True, exist_ok=True)
        if path.is_dir():
            raise IsADirectoryError(f"Editor state path is a directory: {path}")
        with TemporaryDirectory(prefix=".save-", dir=path.parent) as directory:
            staged = Path(directory) / "state.json"
            staged.write_text(payload + "\n", encoding="utf-8")
            yield
            staged.replace(path)

    @staticmethod
    def read(path: Path) -> dict | None:
        """Read optional project-local state."""
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(data, dict):
                raise ValueError("editor state must be a JSON object")
            return data
        except FileNotFoundError:
            return None
        except (OSError, ValueError) as exc:
            log.error(f"Failed to read editor state '{path}': {exc}")
            return None

    @staticmethod
    def take_legacy_state(file_data: object, scene_data: dict | None) -> dict:
        """Read embedded state and remove its fields from the scene payload."""
        camera = None
        if scene_data is not None:
            camera = scene_data.pop("editor_camera", None)
            metadata = scene_data.get("metadata")
            removed, metadata_camera = take_legacy_camera_metadata(metadata)
            if removed and not metadata:
                del scene_data["metadata"]
            if camera is None:
                camera = metadata_camera

        if not isinstance(file_data, dict):
            return {}
        embedded = file_data.get("editor")
        editor_data = dict(embedded) if isinstance(embedded, dict) else {}
        if editor_data.get("camera") is None and isinstance(camera, dict):
            editor_data["camera"] = camera
        old_selection = file_data.get("editor_state")
        if editor_data.get("selected_entity") is None and isinstance(old_selection, dict):
            selected = old_selection.get("selected_entity_name")
            if selected:
                editor_data["selected_entity"] = selected
        return editor_data


def take_legacy_camera_metadata(metadata: object) -> tuple[bool, dict | None]:
    """Remove obsolete editor keys, preserving other scene metadata."""
    if not isinstance(metadata, dict):
        return False, None
    termin = metadata.get("termin")
    if not isinstance(termin, dict):
        return False, None
    editor = termin.get("editor")
    if not isinstance(editor, dict):
        return False, None
    if "entities_data" not in editor and "viewport_camera_name" not in editor:
        return False, None

    camera = editor.pop("entities_data", None)
    editor.pop("viewport_camera_name", None)
    if not editor:
        del termin["editor"]
    if not termin:
        del metadata["termin"]
    return True, camera if isinstance(camera, dict) else None
