"""Main-thread editor state, viewport discovery and runtime input for MCP."""

from __future__ import annotations

from termin.display._display_native import (
    TC_INPUT_PRESS,
    TC_INPUT_RELEASE,
    TC_INPUT_REPEAT,
    TC_MOUSE_BUTTON_LEFT,
    TC_MOUSE_BUTTON_MIDDLE,
    TC_MOUSE_BUTTON_RIGHT,
    _viewport_dispatch_key,
    _viewport_dispatch_mouse_button,
    _viewport_dispatch_mouse_move,
    _viewport_dispatch_scroll,
)
from termin.editor_core.project_context import current_project_path
from termin.engine import SceneRole


_ACTIONS = {"press": TC_INPUT_PRESS, "release": TC_INPUT_RELEASE, "repeat": TC_INPUT_REPEAT}
_BUTTONS = {"left": TC_MOUSE_BUTTON_LEFT, "right": TC_MOUSE_BUTTON_RIGHT, "middle": TC_MOUSE_BUTTON_MIDDLE}


def _display_id(display) -> str:
    index, generation = display.handle
    return f"display:{index}:{generation}"


def _viewport_id(viewport) -> str:
    return f"viewport:{viewport.handle:016x}"


def _viewport_position(viewport, event: dict) -> tuple[float, float]:
    _, _, width, height = viewport.pixel_rect
    if width <= 0 or height <= 0:
        raise ValueError("Viewport has no framebuffer area")
    x, y = event["x"], event["y"]
    if event["space"] == "normalized":
        if not (0 <= x <= 1 and 0 <= y <= 1):
            raise ValueError("Normalized position must be within [0, 1]")
        return x * (width - 1), y * (height - 1)
    if not (0 <= x < width and 0 <= y < height):
        raise ValueError("Pixel position is outside the viewport")
    return x, y


class EditorRuntimeAutomation:
    """Project the live editor composition into structured tool results."""

    def __init__(self, scene_manager, scene_provider, game_mode, workspace, window, composition: str) -> None:
        self._scene_manager = scene_manager
        self._scene_provider = scene_provider
        self._game_mode = game_mode
        self._workspace = workspace
        self._window = window
        self._composition = composition

    def get_editor_state(self) -> dict:
        controller = self._game_mode
        model = controller.model if controller is not None else None
        mode = "edit"
        if model is not None and model.is_game_mode:
            mode = "pause" if model.is_game_paused else "play"
        scene = self._scene_provider()
        active_scene = self._describe_scene(scene)
        workspace = self._workspace
        active_display_id = None
        if workspace is not None:
            displays = workspace.displays
            selected = workspace.tabs.selected_index
            if 0 <= selected < len(displays):
                active_display_id = _display_id(displays[selected])
        project = current_project_path()
        return {
            "mode": mode,
            "play_available": controller is not None and controller.available and active_scene is not None,
            "play_ready": bool(model and model.is_game_ready and active_scene and active_scene["role"] == "runtime"),
            "project_path": str(project) if project is not None else None,
            "active_scene": active_scene,
            "active_display_id": active_display_id,
            "window": {
                "id": "main",
                "composition": self._composition,
                "framebuffer_size": list(self._window.framebuffer_size()),
            },
        }

    def set_game_mode(self, enabled: bool) -> dict:
        controller = self._game_mode
        state = self.get_editor_state()
        before = state["mode"] != "edit"
        if before == enabled:
            return {**state, "changed": False}
        if controller is None or (enabled and not state["play_available"]):
            return {**state, "changed": False, "error": "Play is unavailable in the current editor state"}

        accepted = controller.model.set_game_mode(enabled)
        state = self.get_editor_state()
        state["changed"] = (state["mode"] != "edit") != before
        if not accepted:
            state["error"] = "Could not enter Play" if enabled else "Could not stop Play"
        return state

    def set_pause(self, paused: bool) -> dict:
        state = self.get_editor_state()
        if not state["play_ready"]:
            return {**state, "changed": False, "error": "Pause and Resume require a ready Play session"}
        before = state["mode"]
        accepted = self._game_mode.model.set_pause(paused)
        state = self.get_editor_state()
        state["changed"] = state["mode"] != before
        if not accepted:
            state["error"] = "Could not pause Play" if paused else "Could not resume Play"
        return state

    def list_viewports(self) -> dict:
        workspace = self._workspace
        if workspace is None:
            return {"displays": []}
        return {
            "displays": [
                {
                    "id": _display_id(display),
                    "name": display.name,
                    "window_id": "main",
                    "tab_index": index,
                    "kind": "editor" if workspace.is_editor_display(display) else "runtime",
                    "selected": index == workspace.tabs.selected_index,
                    "enabled": display.enabled,
                    "framebuffer_size": list(display.framebuffer_size()),
                    "viewports": [self._describe_viewport(viewport) for viewport in display.viewports],
                }
                for index, display in enumerate(workspace.displays)
            ],
        }

    def viewport_input(self, viewport_id: str, event: dict) -> dict:
        event_type = event["type"]
        result = {"viewport_id": viewport_id, "event_type": event_type, "dispatched": False, "handled": None}
        state = self.get_editor_state()
        if state["mode"] != "play" or not state["play_ready"]:
            return {**result, "error": "Viewport input requires a ready, running Play session"}

        target = self._find_viewport(viewport_id)
        if target is None:
            return {**result, "error": "Viewport is unavailable; call list_viewports again"}
        display, viewport = target
        scene = self._describe_scene(viewport.scene)
        if self._workspace.is_editor_display(display) or scene is None or scene["role"] != "runtime":
            return {**result, "error": "Viewport input requires a runtime viewport"}
        if not viewport.enabled:
            return {**result, "error": "Viewport must be enabled"}

        handle = viewport._viewport_handle()
        if event_type == "key":
            handled = _viewport_dispatch_key(
                *handle, event["key"], event["scancode"], _ACTIONS[event["action"]], event["mods"],
            )
        else:
            try:
                x, y = _viewport_position(viewport, event)
            except ValueError as exc:
                return {**result, "error": str(exc)}
            result["position_pixels"] = [x, y]
            if event_type == "mouse_move":
                handled = _viewport_dispatch_mouse_move(*handle, x, y)
            elif event_type == "mouse_button":
                handled = _viewport_dispatch_mouse_button(
                    *handle, x, y, _BUTTONS[event["button"]], _ACTIONS[event["action"]],
                    event["mods"], event["click_count"],
                )
            else:
                handled = _viewport_dispatch_scroll(*handle, x, y, event["dx"], event["dy"], event["mods"])

        if handled is None:
            return {**result, "error": "Viewport has no attached runtime input manager"}
        return {**result, "dispatched": True, "handled": handled}

    def _find_viewport(self, viewport_id: str):
        if self._workspace is None:
            return None
        for display in self._workspace.displays:
            for viewport in display.viewports:
                if _viewport_id(viewport) == viewport_id:
                    return display, viewport
        return None

    def _describe_scene(self, scene) -> dict | None:
        if scene is None or not scene.is_alive():
            return None
        key = self._scene_manager.key_of(scene)
        if key is None:
            return None
        return {
            "identity": key.identity,
            "role": "runtime" if key.role == SceneRole.RUNTIME else "authoring",
            "uuid": scene.uuid,
            "name": scene.name,
        }

    def _describe_viewport(self, viewport) -> dict:
        target = viewport.render_target
        return {
            "id": _viewport_id(viewport),
            "name": viewport.name,
            "enabled": viewport.enabled,
            "input_mode": viewport.input_mode,
            "scene": self._describe_scene(viewport.scene),
            "region": list(viewport.rect),
            "pixel_rect": list(viewport.pixel_rect),
            "render_target": (
                {"id": f"target:{target.index}:{target.generation}", "name": target.name}
                if target is not None and target.alive else None
            ),
        }
