"""Native controls for checking and baking a saved scene's light probes."""

from __future__ import annotations

import weakref

from termin.editor_core.lighting_bake_controller import LightingBakeController
from termin.gui_native import DialogAction, Size
from termin.player.bake_lighting import baked_summary

from .metrics import EDITOR_UI_METRICS as METRICS


_QUALITIES = ("preview", "final")
_REPRESENTATIONS = {"sky": "Sky visibility", "rgb": "Indirect RGB", "sh1": "Directional SH1"}


def _grid_text(grid: dict) -> str:
    dimensions = " × ".join(map(str, grid["size"]))
    return f'{grid["probes"]:,} probes ({dimensions}) at {grid["spacing"]:g} m'


def _light_text(lights: dict) -> str:
    return f'{lights["mixed"]} mixed, {lights["baked"]} baked'


def _lightmap_text(lightmap: dict) -> str:
    width, height = lightmap["size"]
    base = " base" if lightmap.get("overrides") else ""
    info = f'{width} × {height} at {lightmap["density"]:g}{base} texels/m   {lightmap["instances"]:,} instances'
    if lightmap["texels"] is None:
        return f"Estimated lightmap {info}"
    return f'Lightmap {info}, {lightmap["texels"]:,} texels'


def _report(message: str, result: dict | None, saved: dict | None = None) -> str:
    lines = [message]
    result = result or {}
    saved = saved or {}
    grid = result.get("grid")
    if grid and grid != saved.get("grid"):
        lines.append(_grid_text(grid))
    lights = result.get("lights")
    if lights and lights != saved.get("lights"):
        lines.append(f'Light sources   {_light_text(lights)}')
    lightmap = result.get("lightmap")
    if lightmap and lightmap != saved.get("lightmap"):
        lines.append(_lightmap_text(lightmap))
    current = result if result.get("grid") else saved
    volumes = current.get("volumes", ())
    if volumes:
        for row in volumes:
            lines.append(f'{row["name"]}   {_grid_text(row["grid"])}, {row["blend_distance"]:g} m fade')
    atlas = current.get("probe_atlas")
    if atlas:
        width, height = atlas["size"]
        note = " before visibility masks" if atlas.get("estimated_without_bsp") else ""
        lines.append(f'{atlas["probes"]:,} probes total   {width} × {height} atlas{note}')
    storage = current.get("storage")
    if storage:
        lines.append(f'Lighting arrays   {storage["cpu_array_bytes"] / 2**20:.1f} MiB CPU, '
                     f'{storage["gpu_texture_bytes"] / 2**20:.1f} MiB GPU textures')
    overrides = current.get("lightmap", {}).get("overrides", ())
    if overrides:
        skipped = sum(1 for row in overrides if row["density"] == 0)
        lines.append(f'Lightmap scale overrides   {len(overrides)} meshes ({skipped} using probes only)')
    sampling = (lightmap or saved.get("lightmap") or {}).get("sampling")
    if sampling:
        lines.append(f'Lightmap sampling   {sampling["recovered_texels"]:,} recovered, '
                     f'{sampling["guarded_texels"]:,} guarded, {sampling["center_only_texels"]:,} center only.')
        for item in sampling["recoveries"][:3]:
            point = [round(v, 3) for v in item["position"]]
            lines.append(f'{item["name"]}   {item["texels"]:,} recovered on triangle '
                         f'{item["section"]}/{item["triangle"]}, e.g. at {point} m.')
    if result.get("sky_changed"):
        lines.append("Sky lighting changed.")
    for light in result.get("changed_lights", ()):
        lines.append(f'Light   {light["name"]} ({light["change"]})')
    bounds = result.get("affected_bounds")
    if bounds:
        corners = [[round(v, 3) for v in bounds[key]] for key in ("min", "max")]
        lines.append(f"Affected area in metres, from {corners[0]} to {corners[1]}.")
    for item in result.get("changed_entities", ()):
        description = {"surface": "surface changed", "lightmap_scale": "lightmap scale changed"}.get(
            item.get("reason"), item["change"])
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
        self._summary = None
        self._showing_job = False
        root = document.create_vstack("native-bake-lighting")
        root.stable_id = "editor.bake-lighting"
        root.preferred_size = Size(630.0, 500.0)
        root.set_layout_padding(METRICS.dialog_insets)
        root.set_layout_spacing(METRICS.dialog_spacing)
        root.add_fixed_child(document.create_label(
            "Enable Bake Static Lighting on static Mesh Renderers. Save edits with Ctrl+S.",
        ), METRICS.section_row)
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
        self.lightmap_density = document.create_spin_box(0.0)
        self.lightmap_density.set_range(0.0, 4096.0)
        self.lightmap_density.step = 1.0
        self.lightmap_density.decimals = 2
        for key, label, control in (
            ("quality", "Quality", self.quality),
            ("spacing", "Grid step (m)", self.spacing),
            ("bounces", "Bounces", self.bounces),
            ("lightmap-density", "Lightmap (texels/m)", self.lightmap_density),
        ):
            row = document.create_hstack(f"lighting-{key}")
            row.set_layout_spacing(METRICS.spacing)
            row.add_fixed_child(document.create_label(label), 168.0)
            control.widget.stable_id = f"editor.bake-lighting.{key}"
            row.add_stretch_child(control.widget)
            root.add_fixed_child(row, METRICS.field_row)
        for text in (
            "Choose 0 bounces for sky visibility or 1–4 for Surface Bake on Vulkan.",
            "Add LightProbeVolume for denser probes in a room. Use 1–4 bounces.",
            "Mixed lights bake indirect light. Baked lights also bake direct light.",
            "Lightmap Scale multiplies texels/m per mesh. Zero uses probes only.",
        ):
            root.add_fixed_child(document.create_label(text), METRICS.section_row)
        self.probes = document.create_label("", "lighting-probes")
        self.lightmaps = document.create_label("", "lighting-lightmaps")
        self.lights = document.create_label("", "lighting-sources")
        root.add_fixed_child(self.probes, METRICS.section_row)
        root.add_fixed_child(self.lightmaps, METRICS.section_row)
        root.add_fixed_child(self.lights, METRICS.section_row)
        self.report = document.create_text_area()
        self.report.widget.enabled = False
        root.add_stretch_child(self.report.widget)
        self.dialog = document.create_dialog("Bake Lighting")
        self.dialog.set_content(root)
        weak_self = weakref.ref(self)

        def density_changed(value: float) -> None:
            owner = weak_self()
            if owner is not None and value > 0 and round(owner.bounces.value) == 0:
                owner.bounces.value = 2

        def bounces_changed(value: float) -> None:
            owner = weak_self()
            if owner is not None and round(value) == 0:
                owner.lightmap_density.value = 0

        def finished(value) -> None:
            owner = weak_self()
            if owner is not None and value.action_id in {"bake", "rebuild", "check"}:
                owner.controller.start(
                    quality=_QUALITIES[owner.quality.selected_index],
                    spacing=owner.spacing.value,
                    bounces=round(owner.bounces.value),
                    lightmap_density=owner.lightmap_density.value,
                    check=value.action_id == "check",
                    force=value.action_id == "rebuild",
                )

        self.lightmap_density.connect_changed(density_changed)
        self.bounces.connect_changed(bounces_changed)
        self.dialog.connect_finished(finished)
        self.controller.changed.connect(self._updated)

    def show(self) -> bool:
        if self.dialog.open:
            return False
        self._showing_job = self.controller.running
        self._refresh(self.controller.message)
        shown = self.dialog.show(self.viewport())
        if shown:
            self.request_render()
        return shown

    def _refresh_report(self, message: str) -> None:
        target = self.controller.target()
        key = (target.path, target.artifact_stamp()) if target is not None else None
        if key is None or self._settings_key != key:
            self._summary = baked_summary(target.path) if target is not None else None
            settings = self._summary["settings"] if self._summary else None
            self.quality.selected_index = _QUALITIES.index(settings["quality"]) if settings else 0
            self.spacing.value = settings["spacing"] if settings else 1.0
            self.bounces.value = settings.get("bounces", 0) if settings else 0
            self.lightmap_density.value = settings.get("lightmap_density", 0) if settings else 0
            self._settings_key = key
        lightmap = self._summary.get("lightmap") if self._summary else None
        if lightmap:
            status = "Active" if self.controller.active_lightmaps else "Inactive"
            self.lightmaps.text = f"{status}   {_lightmap_text(lightmap)}"
        else:
            self.lightmaps.text = "No saved lightmaps."
        if self._summary is None:
            self.probes.text = "No saved probes."
            self.lights.text = "Use Check to estimate the grid and count the lights."
        else:
            mode = self._summary["representation"]
            status = "Active" if self.controller.active_representation == mode else "Inactive"
            self.probes.text = f'{status}   {_REPRESENTATIONS[mode]}   {_grid_text(self._summary["grid"])}'
            self.lights.text = f'Saved light sources   {_light_text(self._summary["lights"])}'
        if self.controller.project_file is None or target is None:
            self.report.text = "Open a project and save an authoring scene before baking."
        else:
            self.report.text = _report(
                message or f"Check or bake {target.path.name}.", self.controller.result, self._summary,
            )

    def _updated(self, message: str) -> None:
        if self.dialog.open:
            # Native dialog actions are immutable while the overlay is open.
            if self._showing_job != self.controller.running:
                self.dialog.close()
                self.show()
            else:
                self._refresh_report(message)

    def _refresh(self, message: str) -> None:
        actions = []
        target = self.controller.target()
        ready = self.controller.project_file is not None and target is not None
        enabled = ready and not self.controller.running
        if enabled:
            actions.extend([
                DialogAction("check", "Check"),
                DialogAction("bake", "Bake", is_default=True),
                DialogAction("rebuild", "Rebuild"),
            ])
        self.dialog.actions = [*actions, DialogAction("close", "Close", is_cancel=True)]
        self.quality.widget.enabled = enabled
        self.spacing.widget.enabled = enabled
        self.bounces.widget.enabled = enabled
        self.lightmap_density.widget.enabled = enabled
        self._refresh_report(message)

    def close(self) -> None:
        self.controller.changed.disconnect(self._updated)
        if self.dialog.open:
            self.dialog.close()
        if self.document.is_alive(self.dialog.handle):
            self.document.destroy_widget_recursive(self.dialog.handle)
