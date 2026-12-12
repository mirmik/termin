"""Main-thread editor state, viewport discovery and runtime input for MCP."""

from __future__ import annotations

import logging
import math
from uuid import uuid4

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


_logger = logging.getLogger(__name__)
_ACTIONS = {"press": TC_INPUT_PRESS, "release": TC_INPUT_RELEASE, "repeat": TC_INPUT_REPEAT}
_BUTTONS = {"left": TC_MOUSE_BUTTON_LEFT, "right": TC_MOUSE_BUTTON_RIGHT, "middle": TC_MOUSE_BUTTON_MIDDLE}


def _display_id(display) -> str:
    index, generation = display.handle
    return f"display:{index}:{generation}"


def _viewport_id(viewport) -> str:
    return f"viewport:{viewport.handle:016x}"


def _framebuffer_rect(rect, scale: float) -> list[float]:
    # The native GUI snaps the two corners after scaling, with ties away from zero.
    def snap(value: float) -> float:
        return math.copysign(math.floor(abs(value * scale) + 0.5), value)

    left, top = snap(rect.x), snap(rect.y)
    return [left, top, snap(rect.x + rect.width) - left, snap(rect.y + rect.height) - top]


def _clip_rect(rect: list[float], clip: list[float]) -> list[float]:
    x, y = max(rect[0], clip[0]), max(rect[1], clip[1])
    right = min(rect[0] + rect[2], clip[0] + clip[2])
    bottom = min(rect[1] + rect[3], clip[1] + clip[3])
    return [x, y, max(0, right - x), max(0, bottom - y)]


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

    def __init__(self, scene_manager, scene_provider, game_mode, workspace, host, composition: str) -> None:
        self._scene_manager = scene_manager
        self._scene_provider = scene_provider
        self._game_mode = game_mode
        self._workspace = workspace
        self._host = host
        self._composition = composition
        self._screenshot: dict | None = None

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
            "window": self._describe_window(self._host.window.framebuffer_size()),
        }

    def _describe_window(self, framebuffer_size) -> dict:
        width, height = framebuffer_size
        document = self._host.document
        scale = document.presentation_metrics.density_scale if document.has_presentation_metrics else None
        return {
            "id": "main",
            "composition": self._composition,
            "framebuffer_size": [width, height],
            "ui_scale": scale,
            "logical_size": [width / scale, height / scale] if scale is not None else None,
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

    def select_display(self, display_id: str) -> dict:
        workspace = self._workspace
        if workspace is not None:
            for index, display in enumerate(workspace.displays):
                if _display_id(display) != display_id:
                    continue
                changed = workspace.tabs.selected_index != index
                if workspace.select_display(display):
                    return {"active_display_id": display_id, "changed": changed}
                break
        return {"changed": False, "error": "Display is unavailable; call list_viewports again"}

    def _ensure_display_composed(self) -> None:
        # Layout may just have replaced the selected tab's surface. Waiting for
        # the GUI would then finish a frame that sampled an unwritten texture.
        workspace = self._workspace
        if workspace is None:
            return
        presentation = workspace.selected_display_presentation()
        if presentation is None:
            return
        display, _, _ = presentation
        manager = workspace.rendering_manager
        if not display.enabled or manager.has_cached_presentation(display):
            return

        # Resolve the new surface without advancing the simulation, then paint
        # it into the UI once. Never send or write a stale image on failure.
        manager.render_pending()
        if manager.has_cached_presentation(display) and self._host.render():
            current = workspace.selected_display_presentation()
            if (current is not None and current[0].handle == display.handle
                    and manager.has_cached_presentation(display)):
                return
        _logger.error("Selected Display changed or could not be composed for screenshot capture")
        raise RuntimeError("Display is not ready for capture; capture the editor again")

    def capture_screenshot(self, *, output_path: str | None, include_image: bool) -> dict:
        image = self._host.capture_screenshot(
            output_path=output_path, include_image=include_image, before_readback=self._ensure_display_composed,
        )
        window = self._describe_window((image["width"], image["height"]))
        snapshot = {
            "capture_id": uuid4().hex,
            "window": window,
            "display": self._describe_screenshot_display(window),
        }
        self._screenshot = snapshot
        return {**image, **snapshot}

    def _describe_screenshot_display(self, window: dict) -> dict | None:
        workspace = self._workspace
        presentation = workspace.selected_display_presentation() if workspace is not None else None
        if presentation is None:
            return None
        display, widget, page = presentation
        display_width, display_height = display.framebuffer_size()
        if not display.enabled or not widget.texture_id or min(display_width, display_height) <= 0:
            return None
        scale = window["ui_scale"]
        if scale is None:
            raise RuntimeError("Captured editor frame has no UI presentation metrics")
        width, height = window["framebuffer_size"]
        display_rect = _framebuffer_rect(widget.surface_rect_in_document, scale)
        if min(display_rect[2:]) <= 0:
            return None
        page_clip = _clip_rect(_framebuffer_rect(page.bounds_in_document, scale), [0, 0, width, height])
        display_clip = _clip_rect(display_rect, page_clip)
        image_x, image_y, image_width, image_height = display_rect
        scale_x, scale_y = image_width / display_width, image_height / display_height
        viewports = []
        for viewport in display.viewports:
            info = self._describe_viewport(viewport)
            px, py, pw, ph = info["pixel_rect"]
            if not info["enabled"] or info["render_target"] is None or min(pw, ph) <= 0:
                continue
            rect = [image_x + px * scale_x, image_y + py * scale_y, pw * scale_x, ph * scale_y]
            visible = _clip_rect(rect, display_clip)
            if min(visible[2:]) > 0:
                viewports.append({**info, "screenshot_rect": rect, "screenshot_clip_rect": visible})
        return {
            "id": _display_id(display),
            "name": display.name,
            "framebuffer_size": [display_width, display_height],
            "screenshot_rect": display_rect,
            "viewports": viewports,
        }

    def _screenshot_position(self, display, viewport, event: dict) -> tuple[float, float]:
        screenshot = self._screenshot
        if screenshot is None or event["capture_id"] != screenshot["capture_id"]:
            raise ValueError("Screenshot capture is stale; capture the editor again")
        captured_display = screenshot["display"]
        if captured_display is None or captured_display["id"] != _display_id(display):
            raise ValueError("Viewport's Display was not in the screenshot")
        captured = next((v for v in captured_display["viewports"] if v["id"] == _viewport_id(viewport)), None)
        if captured is None:
            raise ValueError("Viewport was not in the screenshot")
        pixel_rect = list(viewport.pixel_rect)
        if captured["pixel_rect"] != pixel_rect or captured_display["framebuffer_size"] != list(display.framebuffer_size()):
            raise ValueError("Viewport geometry changed; capture the editor again")
        x, y = event["x"], event["y"]
        cx, cy, cw, ch = captured["screenshot_clip_rect"]
        if not (cx <= x < cx + cw and cy <= y < cy + ch):
            raise ValueError("Screenshot position is outside the viewport")
        sx, sy, sw, sh = captured["screenshot_rect"]
        _, _, pw, ph = pixel_rect
        return (x - sx) * pw / sw, (y - sy) * ph / sh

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
                if event["space"] == "screenshot":
                    x, y = self._screenshot_position(display, viewport, event)
                else:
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
            "depth": viewport.depth,
            "input_mode": viewport.input_mode,
            "scene": self._describe_scene(viewport.scene),
            "region": list(viewport.rect),
            "pixel_rect": list(viewport.pixel_rect),
            "render_target": (
                {"id": f"target:{target.index}:{target.generation}", "name": target.name}
                if target is not None and target.alive else None
            ),
        }
