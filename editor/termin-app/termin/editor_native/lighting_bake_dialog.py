"""Native controls for checking and baking a saved scene's light probes."""

from __future__ import annotations

import weakref

from termin.editor_core.lighting_bake_controller import LightingBakeController
from termin.gui_native import DialogAction, Size
from termin.player.bake_lighting import baked_settings

from .metrics import EDITOR_UI_METRICS as METRICS


_QUALITIES = ("preview", "final")


def _report(message: str, result: dict | None, live_changes: dict) -> str:
    lines = [message]
    result = result or {}
    grid = result.get("grid")
    if grid:
        dimensions = " × ".join(map(str, grid["size"]))
        lines.append(f'{grid["probes"]:,} probes ({dimensions}) at {grid["spacing"]:g} m spacing.')
    changes = live_changes if live_changes.get("changed_entities") or live_changes.get("sky_changed") else result
    if changes.get("sky_changed") and "Sky lighting changed." not in message:
        lines.append("Sky lighting changed.")
    bounds = changes.get("affected_bounds")
    if bounds:
        corners = [[round(v, 3) for v in bounds[key]] for key in ("min", "max")]
        lines.append(f"Affected area in metres, from {corners[0]} to {corners[1]}.")
    for item in changes.get("changed_entities", ()):
        description = "surface changed" if item.get("reason") == "surface" else item["change"]
        lines.append(f'{item["name"]} ({description})')
    for issue in result.get("diagnostics", ()):
        if issue["message"] not in message:
            lines.append(issue["message"])
    return "\n".join(lines)


class NativeLightingBakeDialog:
    def __init__(self, document, controller: LightingBakeController, *, viewport, request_render) -> None:
        self.document = document
        self.controller = controller
        self.viewport = viewport
        self.request_render = request_render
        self._settings_key = None
        self._showing_job = False
        root = document.create_vstack("native-bake-lighting")
        root.stable_id = "editor.bake-lighting"
        root.preferred_size = Size(560.0, 390.0)
        root.set_layout_padding(METRICS.dialog_insets)
        root.set_layout_spacing(METRICS.dialog_spacing)
        for text in (
            "Enable Bake Static Lighting on each static Mesh Renderer.",
            "Only the saved scene is used. Press Ctrl+S to include edits.",
        ):
            root.add_fixed_child(document.create_label(text), METRICS.section_row)
        self.quality = document.create_combo_box()
        for name in _QUALITIES:
            self.quality.add_item(name.title())
        self.spacing = document.create_spin_box(1.0)
        self.spacing.set_range(0.01, 1000.0)
        self.spacing.step = 0.1
        self.spacing.decimals = 2
        self.bounces = document.create_spin_box(0.0)
        self.bounces.set_range(0.0, 4.0)
        self.bounces.step = 1.0
        self.bounces.decimals = 0
        for key, label, control in (
            ("quality", "Quality", self.quality),
            ("spacing", "Grid step (m)", self.spacing),
            ("bounces", "Bounces", self.bounces),
        ):
            row = document.create_hstack(f"lighting-{key}")
            row.set_layout_spacing(METRICS.spacing)
            row.add_fixed_child(document.create_label(label), METRICS.form_label)
            control.widget.stable_id = f"editor.bake-lighting.{key}"
            row.add_stretch_child(control.widget)
            root.add_fixed_child(row, METRICS.field_row)
        for text in (
            "Choose 0 for sky visibility only. 1–4 bounces require Vulkan.",
            "Surface Bake adds colored light from the sky and emissive surfaces.",
        ):
            root.add_fixed_child(document.create_label(text), METRICS.section_row)
        self.report = document.create_text_area()
        self.report.widget.enabled = False
        root.add_stretch_child(self.report.widget)
        self.dialog = document.create_dialog("Bake Lighting")
        self.dialog.set_content(root)
        weak_self = weakref.ref(self)

        def finished(value) -> None:
            owner = weak_self()
            if owner is not None and value.action_id in {"bake", "check"}:
                owner.controller.start(
                    quality=_QUALITIES[owner.quality.selected_index],
                    spacing=owner.spacing.value,
                    bounces=round(owner.bounces.value),
                    check=value.action_id == "check",
                )

        self.dialog.connect_finished(finished)
        self.controller.changed.connect(self._updated)

    def show(self) -> bool:
        if self.dialog.open:
            return False
        target = self.controller.target()
        key = (target.path, target.artifact_stamp()) if target is not None else None
        if key is None or self._settings_key != key:
            settings = baked_settings(target.path) if target is not None else None
            self.quality.selected_index = _QUALITIES.index(settings["quality"]) if settings else 0
            self.spacing.value = settings["spacing"] if settings else 1.0
            self.bounces.value = settings.get("bounces", 0) if settings else 0
            self._settings_key = key
        self._showing_job = self.controller.running
        self._refresh(self.controller.message)
        shown = self.dialog.show(self.viewport())
        if shown:
            self.request_render()
        return shown

    def _updated(self, message: str) -> None:
        if self.dialog.open:
            # Native dialog actions are immutable while the overlay is open.
            if self._showing_job != self.controller.running:
                self.dialog.close()
                self.show()
            else:
                self.report.text = _report(message, self.controller.result, self.controller.live_changes)

    def _refresh(self, message: str) -> None:
        actions = []
        target = self.controller.target()
        ready = self.controller.project_file is not None and target is not None
        enabled = ready and not self.controller.running
        if enabled:
            actions.extend([DialogAction("check", "Check"), DialogAction("bake", "Bake", is_default=True)])
        self.dialog.actions = [*actions, DialogAction("close", "Close", is_cancel=True)]
        self.quality.widget.enabled = enabled
        self.spacing.widget.enabled = enabled
        self.bounces.widget.enabled = enabled
        if not ready:
            self.report.text = "Open a project and save an authoring scene before baking."
        else:
            self.report.text = _report(
                message or f"Check or bake {target.path.name}.", self.controller.result, self.controller.live_changes,
            )

    def close(self) -> None:
        self.controller.changed.disconnect(self._updated)
        if self.dialog.open:
            self.dialog.close()
        if self.document.is_alive(self.dialog.handle):
            self.document.destroy_widget_recursive(self.dialog.handle)
