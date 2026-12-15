"""Native scene properties, layers and shadow settings dialogs."""

from __future__ import annotations

from dataclasses import dataclass, field
import logging
from typing import Callable
import weakref

from termin.editor_core.entity_inspector_model import SceneOverrideAction, SceneOverrideQuery
from termin.editor_core.scene_settings_model import (
    SHADOW_METHODS,
    SKYBOX_TYPES,
    EntityClassificationController,
    EntityClassificationSnapshot,
    ScenePropertiesController,
    ScenePropertiesSnapshot,
    ShadowSettingsController,
    ShadowSettingsSnapshot,
)
from termin.gui_native import DialogAction, TcDocument, Rect, Size, SrgbColor, TextOverflow, WidgetRef

from .dialog_service import NativeDialogService
from .metrics import EDITOR_UI_METRICS


_logger = logging.getLogger(__name__)


def _ref(document: TcDocument, reference) -> WidgetRef:
    return reference if isinstance(reference, WidgetRef) else document.ref(reference.handle)


def _row(document: TcDocument, label: str, control) -> WidgetRef:
    row = document.create_hstack(f"scene-settings-{label.lower().replace(' ', '-')}")
    row.set_layout_spacing(EDITOR_UI_METRICS.spacing)
    row.add_fixed_child(document.create_label(label), EDITOR_UI_METRICS.form_label)
    row.add_stretch_child(_ref(document, control))
    return row


def _set_combo_items(combo, items) -> None:
    combo.clear()
    for item in items:
        combo.add_item(str(item))


@dataclass
class NativeEntityClassificationDialog:
    document: TcDocument
    controller: EntityClassificationController
    dialog: object
    layers: tuple[object, ...]
    flags: tuple[object, ...]
    layer_scroll: object
    flag_scroll: object
    viewport: Callable[[], Rect]
    request_render: Callable[[], None]
    on_saved: Callable[[EntityClassificationSnapshot], None] | None = None
    _closed: bool = False

    def show(self) -> bool:
        if self._closed:
            raise RuntimeError("native entity classification dialog is closed")
        if self.dialog.open:
            return False
        snapshot = self.controller.load()
        for editor, name in zip(self.layers, snapshot.layers, strict=True):
            editor.text = name
        for editor, name in zip(self.flags, snapshot.flags, strict=True):
            editor.text = name
        shown = self.dialog.show(self.viewport())
        if shown:
            self.request_render()
        return shown

    def save(self) -> EntityClassificationSnapshot:
        snapshot = self.controller.save(
            EntityClassificationSnapshot(
                tuple(editor.text for editor in self.layers),
                tuple(editor.text for editor in self.flags),
            )
        )
        if self.on_saved is not None:
            self.on_saved(snapshot)
        self.request_render()
        return snapshot

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        if self.dialog.open:
            self.dialog.close()
        if self.document.is_alive(self.dialog.handle):
            self.document.destroy_widget_recursive(self.dialog.handle)


@dataclass
class NativeShadowSettingsDialog:
    document: TcDocument
    controller: ShadowSettingsController
    dialog: object
    method: object
    softness: object
    bias: object
    viewport: Callable[[], Rect]
    request_render: Callable[[], None]
    _updating: bool = False
    _closed: bool = False

    def show(self) -> bool:
        if self._closed:
            raise RuntimeError("native shadow settings dialog is closed")
        if self.dialog.open:
            return False
        self.apply_snapshot(self.controller.load())
        shown = self.dialog.show(self.viewport())
        if shown:
            self.request_render()
        return shown

    def apply_snapshot(self, snapshot: ShadowSettingsSnapshot) -> None:
        self._updating = True
        try:
            self.method.selected_index = snapshot.method
            self.softness.value = snapshot.softness
            self.bias.value = snapshot.bias
        finally:
            self._updating = False

    def apply_controls(self) -> None:
        if self._updating:
            return
        snapshot = self.controller.apply(
            ShadowSettingsSnapshot(self.method.selected_index, self.softness.value, self.bias.value)
        )
        self.apply_snapshot(snapshot)
        self.request_render()

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        if self.dialog.open:
            self.dialog.close()
        if self.document.is_alive(self.dialog.handle):
            self.document.destroy_widget_recursive(self.dialog.handle)


@dataclass
class NativeScenePropertiesDialog:
    document: TcDocument
    controller: ScenePropertiesController
    dialog_service: NativeDialogService
    dialog: object
    fixed_update_frequency: object
    time_scale: object
    background: object
    ambient: object
    intensity: object
    skybox_type: object
    skybox_color: object
    skybox_top: object
    skybox_horizon: object
    skybox_bottom: object
    skybox_top_exponent: object
    skybox_bottom_exponent: object
    pipelines: object
    remove_pipeline: object
    debug_geometry_rows: WidgetRef
    viewport: Callable[[], Rect]
    request_render: Callable[[], None]
    time_overrides: dict[str, tuple[object, object]]
    _override_query: SceneOverrideQuery | None = None
    _override_action: SceneOverrideAction | None = None
    debug_geometry_checkboxes: dict[str, object] = field(default_factory=dict)
    snapshot: ScenePropertiesSnapshot | None = None
    _updating: bool = False
    _closed: bool = False

    def set_scene_override_handlers(
        self, query: SceneOverrideQuery | None, action: SceneOverrideAction | None,
    ) -> None:
        self._override_query = query
        self._override_action = action
        self.refresh()

    def refresh(self) -> None:
        if not self._closed and self.dialog.open:
            self.apply_snapshot(self.controller.load())

    def _refresh_time_overrides(self) -> None:
        for key, (label, button) in self.time_overrides.items():
            state = self._override_query("", None, key) if self._override_query is not None else None
            label.visible = button.widget.visible = state is not None
            if state is None:
                continue
            local, value, source = state
            base = f"{1.0 / float(value):.6g} Hz" if key == "fixed_timestep" else f"{float(value):.6g}"
            label.text = f"{'• ' if local else ''}Base {base} · {source}"
            label.set_color(
                SrgbColor(0.50, 0.80, 1.0, 1.0) if local else SrgbColor(0.77, 0.79, 0.84, 1.0)
            )
            button.set_text("Reset" if local else "Pin")

    def _toggle_time_override(self, key: str) -> None:
        if self._updating or self._override_query is None or self._override_action is None:
            return
        state = self._override_query("", None, key)
        if state is not None:
            self._override_action("", None, key, state[0])
            self.refresh()

    def show(self) -> bool:
        if self._closed:
            raise RuntimeError("native scene properties dialog is closed")
        if self.dialog.open:
            return False
        self.apply_snapshot(self.controller.load())
        shown = self.dialog.show(self.viewport())
        if shown:
            self.request_render()
        return shown

    def apply_snapshot(self, snapshot: ScenePropertiesSnapshot) -> None:
        self.snapshot = snapshot
        self._updating = True
        try:
            self.fixed_update_frequency.value = snapshot.fixed_update_frequency
            self.time_scale.value = snapshot.time_scale
            self._refresh_time_overrides()
            self.background.set_text(_color_text(snapshot.background_color))
            self.ambient.set_text(_color_text(snapshot.ambient_color))
            self.intensity.value = snapshot.ambient_intensity
            _set_combo_items(self.skybox_type, (item.title() for item in SKYBOX_TYPES))
            self.skybox_type.selected_index = SKYBOX_TYPES.index(snapshot.skybox_type)
            self.skybox_color.set_text(_color_text(snapshot.skybox_color))
            self.skybox_top.set_text(_color_text(snapshot.skybox_top_color))
            self.skybox_horizon.set_text(_color_text(snapshot.skybox_horizon_color))
            self.skybox_bottom.set_text(_color_text(snapshot.skybox_bottom_color))
            self.skybox_top_exponent.value = snapshot.skybox_top_exponent
            self.skybox_bottom_exponent.value = snapshot.skybox_bottom_exponent
            _set_combo_items(self.pipelines, (
                f"{item.name} ({item.uuid[:8]}...)" if item.valid else item.name
                for item in snapshot.pipelines
            ))
            self.pipelines.selected_index = 0 if snapshot.pipelines else -1
            self.remove_pipeline.widget.enabled = bool(snapshot.pipelines)
            self._rebuild_debug_geometry(snapshot)
        finally:
            self._updating = False
        self.request_render()

    def _rebuild_debug_geometry(self, snapshot: ScenePropertiesSnapshot) -> None:
        self.debug_geometry_checkboxes.clear()
        for child in tuple(self.debug_geometry_rows.children):
            if not self.document.destroy_widget_recursive(child.handle):
                _logger.error(
                    "Failed to destroy debug geometry settings row: %s",
                    child.debug_name,
                )
        for item in snapshot.debug_geometry:
            row = self.document.create_hstack(
                f"debug-geometry-{item.stable_id.replace('.', '-')}"
            )
            row.set_layout_spacing(EDITOR_UI_METRICS.spacing)
            row.add_stretch_child(self.document.create_label(item.label))
            checkbox = self.document.create_checkbox(item.enabled)
            row.add_fixed_child(_ref(self.document, checkbox), 28.0)
            stable_id = item.stable_id
            checkbox.connect_changed(
                lambda enabled, selected=stable_id: self._set_debug_geometry(
                    selected, enabled
                )
            )
            self.debug_geometry_checkboxes[stable_id] = checkbox
            self.debug_geometry_rows.add_fixed_child(
                row, EDITOR_UI_METRICS.field_row
            )

    def _set_debug_geometry(self, stable_id: str, enabled: bool) -> None:
        if self._updating:
            return
        self.snapshot = self.controller.set_debug_geometry_enabled(
            stable_id, enabled
        )
        self.request_render()

    def pick_color(self, field: str) -> None:
        if self.snapshot is None:
            return
        colors = {
            "background": self.snapshot.background_color,
            "ambient": self.snapshot.ambient_color + (1.0,),
            "skybox": self.snapshot.skybox_color + (1.0,),
            "skybox_top": self.snapshot.skybox_top_color + (1.0,),
            "skybox_horizon": self.snapshot.skybox_horizon_color + (1.0,),
            "skybox_bottom": self.snapshot.skybox_bottom_color + (1.0,),
        }
        initial = colors[field]
        weak_self = weakref.ref(self)

        def selected(value) -> None:
            owner = weak_self()
            if owner is None or value is None:
                return
            if field == "background":
                snapshot = owner.controller.set_background_color(value)
            elif field == "ambient":
                snapshot = owner.controller.set_ambient_color(value)
            elif field == "skybox":
                snapshot = owner.controller.set_skybox_color(value)
            elif field == "skybox_top":
                snapshot = owner.controller.set_skybox_top_color(value)
            elif field == "skybox_horizon":
                snapshot = owner.controller.set_skybox_horizon_color(value)
            else:
                snapshot = owner.controller.set_skybox_bottom_color(value)
            owner.apply_snapshot(snapshot)

        self.dialog_service.show_color(initial, selected, show_alpha=False)

    def set_intensity(self, value: float) -> None:
        if not self._updating:
            self.apply_snapshot(self.controller.set_ambient_intensity(value))

    def set_fixed_update_frequency(self, value: float) -> None:
        if not self._updating:
            self.apply_snapshot(self.controller.set_fixed_update_frequency(value))

    def set_time_scale(self, value: float) -> None:
        if not self._updating:
            self.apply_snapshot(self.controller.set_time_scale(value))

    def set_skybox_type(self, index: int) -> None:
        if not self._updating and 0 <= index < len(SKYBOX_TYPES):
            self.apply_snapshot(self.controller.set_skybox_type(SKYBOX_TYPES[index]))

    def set_skybox_top_exponent(self, value: float) -> None:
        if not self._updating:
            self.apply_snapshot(self.controller.set_skybox_top_exponent(value))

    def set_skybox_bottom_exponent(self, value: float) -> None:
        if not self._updating:
            self.apply_snapshot(self.controller.set_skybox_bottom_exponent(value))

    def remove_selected_pipeline(self) -> None:
        if self.snapshot is None:
            return
        index = self.pipelines.selected_index
        if 0 <= index < len(self.snapshot.pipelines):
            self.apply_snapshot(self.controller.remove_pipeline(index))

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        if self.dialog.open:
            self.dialog.close()
        if self.document.is_alive(self.dialog.handle):
            self.document.destroy_widget_recursive(self.dialog.handle)


def _color_text(value) -> str:
    return ", ".join(f"{float(component):.2f}" for component in value[:3])


def _build_classification_name_column(document, title: str, kind: str):
    column = document.create_vstack(f"entity-classification-{kind}")
    column.set_layout_spacing(EDITOR_UI_METRICS.compact_spacing)
    column.add_fixed_child(document.create_label(title), EDITOR_UI_METRICS.section_row)

    name_list = document.create_vstack(f"entity-classification-{kind}-list")
    name_list.set_layout_spacing(EDITOR_UI_METRICS.compact_spacing)
    editors = []
    for index in range(64):
        row = document.create_hstack(f"entity-classification-{kind}-row-{index}")
        row.set_layout_spacing(EDITOR_UI_METRICS.spacing)
        index_label = document.create_label(
            str(index), f"entity-classification-{kind}-index-{index}"
        )
        editor = document.create_text_input()
        editor.placeholder = "Unnamed"
        row.add_fixed_child(index_label, 32.0)
        row.add_stretch_child(editor.widget)
        name_list.add_fixed_child(row, EDITOR_UI_METRICS.compact_row)
        editors.append(editor)

    content_height = (
        64 * EDITOR_UI_METRICS.compact_row
        + 63 * EDITOR_UI_METRICS.compact_spacing
    )
    name_list.preferred_size = Size(320.0, content_height)
    scroll = document.create_scroll_area(f"entity-classification-{kind}-scroll")
    scroll.set_scroll_axes(False, True)
    scroll.set_content(name_list)
    column.add_stretch_child(scroll.widget)
    return column, tuple(editors), scroll


def build_native_entity_classification_dialog(
    document,
    controller,
    *,
    viewport,
    request_render,
    on_saved=None,
):
    root = document.create_hstack("native-entity-classification")
    root.stable_id = "editor.entity-classification"
    root.preferred_size = Size(760.0, 560.0)
    root.set_layout_padding(EDITOR_UI_METRICS.dialog_insets)
    root.set_layout_spacing(EDITOR_UI_METRICS.dialog_spacing)
    layer_column, layer_editors, layer_scroll = _build_classification_name_column(
        document, "Layers (0-63)", "layers"
    )
    flag_column, flag_editors, flag_scroll = _build_classification_name_column(
        document, "Flags (0-63)", "flags"
    )
    root.add_stretch_child(layer_column)
    root.add_stretch_child(flag_column)
    dialog = document.create_dialog("Project Entity Layers & Flags")
    dialog.actions = [
        DialogAction("ok", "OK", is_default=True),
        DialogAction("cancel", "Cancel", is_cancel=True),
    ]
    dialog.set_content(root)
    result = NativeEntityClassificationDialog(
        document,
        controller,
        dialog,
        layer_editors,
        flag_editors,
        layer_scroll,
        flag_scroll,
        viewport,
        request_render,
        on_saved,
    )
    weak_result = weakref.ref(result)

    def finished(value) -> None:
        owner = weak_result()
        if owner is not None and value.action_id == "ok":
            owner.save()

    dialog.connect_finished(finished)
    return result


def build_native_shadow_settings_dialog(document, controller, *, viewport, request_render):
    root = document.create_vstack("native-shadow-settings")
    root.stable_id = "editor.shadow-settings"
    root.preferred_size = Size(440.0, 260.0)
    root.set_layout_padding(EDITOR_UI_METRICS.dialog_insets)
    root.set_layout_spacing(EDITOR_UI_METRICS.dialog_spacing)
    method = document.create_combo_box()
    _set_combo_items(method, SHADOW_METHODS)
    root.add_fixed_child(_row(document, "Method", method), EDITOR_UI_METRICS.field_row)
    softness = document.create_spin_box()
    softness.set_range(0.0, 10.0)
    softness.step = 0.1
    softness.decimals = 2
    root.add_fixed_child(_row(document, "Softness", softness), EDITOR_UI_METRICS.field_row)
    bias = document.create_spin_box()
    bias.set_range(0.0, 0.05)
    bias.step = 0.0001
    bias.decimals = 5
    root.add_fixed_child(_row(document, "Receiver Bias", bias), EDITOR_UI_METRICS.field_row)
    dialog = document.create_dialog("Shadow Settings")
    dialog.actions = [DialogAction("close", "Close", is_default=True, is_cancel=True)]
    dialog.set_content(root)
    result = NativeShadowSettingsDialog(
        document, controller, dialog, method, softness, bias, viewport, request_render
    )
    weak_result = weakref.ref(result)
    method.connect_changed(
        lambda _index, _text: weak_result().apply_controls() if weak_result() is not None else None
    )
    softness.connect_changed(
        lambda _value: weak_result().apply_controls() if weak_result() is not None else None
    )
    bias.connect_changed(
        lambda _value: weak_result().apply_controls() if weak_result() is not None else None
    )
    return result


def build_native_scene_properties_dialog(
    document,
    controller,
    *,
    dialog_service,
    viewport,
    request_render,
):
    root = document.create_vstack("native-scene-properties")
    root.stable_id = "editor.scene-properties"
    root.preferred_size = Size(600.0, 720.0)
    root.set_layout_padding(EDITOR_UI_METRICS.dialog_insets)
    root.set_layout_spacing(EDITOR_UI_METRICS.dialog_spacing)
    fixed_update_frequency = document.create_spin_box()
    fixed_update_frequency.set_range(0.1, 10000.0)
    fixed_update_frequency.step = 1.0
    fixed_update_frequency.decimals = 2
    time_scale = document.create_spin_box()
    time_scale.set_range(0.0, 100.0)
    time_scale.step = 0.05
    time_scale.decimals = 3
    background = document.create_button("Background")
    ambient = document.create_button("Ambient")
    intensity = document.create_spin_box()
    intensity.set_range(0.0, 10.0)
    intensity.step = 0.01
    intensity.decimals = 3
    skybox_type = document.create_combo_box()
    skybox_color = document.create_button("Skybox Color")
    skybox_top = document.create_button("Skybox Top")
    skybox_horizon = document.create_button("Skybox Horizon")
    skybox_bottom = document.create_button("Skybox Bottom")
    gradient_colors = document.create_hstack("skybox-gradient-colors")
    gradient_colors.set_layout_spacing(EDITOR_UI_METRICS.spacing)
    for short_label, color_button in (
        ("Z", skybox_top),
        ("H", skybox_horizon),
        ("N", skybox_bottom),
    ):
        gradient_colors.add_fixed_child(document.create_label(short_label), 14.0)
        gradient_colors.add_stretch_child(_ref(document, color_button))
    skybox_top_exponent = document.create_spin_box()
    skybox_top_exponent.set_range(0.1, 8.0)
    skybox_top_exponent.step = 0.1
    skybox_top_exponent.decimals = 2
    skybox_bottom_exponent = document.create_spin_box()
    skybox_bottom_exponent.set_range(0.1, 8.0)
    skybox_bottom_exponent.step = 0.1
    skybox_bottom_exponent.decimals = 2
    gradient_curves = document.create_hstack("skybox-gradient-curves")
    gradient_curves.set_layout_spacing(EDITOR_UI_METRICS.spacing)
    gradient_curves.add_fixed_child(document.create_label("Upper"), 44.0)
    gradient_curves.add_stretch_child(_ref(document, skybox_top_exponent))
    gradient_curves.add_fixed_child(document.create_label("Lower"), 44.0)
    gradient_curves.add_stretch_child(_ref(document, skybox_bottom_exponent))
    time_overrides = {}
    for key, title, control in (
        ("fixed_timestep", "Fixed Update, Hz", fixed_update_frequency),
        ("time_scale", "Simulation Time Scale", time_scale),
    ):
        row = _row(document, title, control)
        label = document.create_label("", f"scene-settings-{key}-base")
        label.set_overflow(TextOverflow.Ellipsis)
        button = document.create_button("", f"scene-settings-{key}-override")
        button.widget.stable_id = f"editor.scene-properties.overrides.{key}"
        label.visible = button.widget.visible = False
        row.add_fixed_child(label, 244.0)
        row.add_fixed_child(button.widget, 58.0)
        root.add_fixed_child(row, EDITOR_UI_METRICS.field_row)
        time_overrides[key] = (label, button)
    for label, control in (
        ("Background", background),
        ("Ambient", ambient),
        ("Ambient Intensity", intensity),
        ("Skybox Type", skybox_type),
        ("Skybox Color", skybox_color),
        ("Gradient Z / H / N", gradient_colors),
        ("Gradient Curves", gradient_curves),
    ):
        root.add_fixed_child(_row(document, label, control), EDITOR_UI_METRICS.field_row)
    root.add_fixed_child(document.create_label("Scene Pipelines"), EDITOR_UI_METRICS.section_row)
    pipelines = document.create_combo_box()
    root.add_fixed_child(_ref(document, pipelines), EDITOR_UI_METRICS.field_row)
    pipeline_row = document.create_hstack("scene-pipeline-actions")
    pipeline_row.set_layout_spacing(EDITOR_UI_METRICS.spacing)
    remove_pipeline = document.create_button("Remove")
    pipeline_row.add_fixed_child(_ref(document, remove_pipeline), 78.0)
    root.add_fixed_child(pipeline_row, EDITOR_UI_METRICS.field_row)
    root.add_fixed_child(
        document.create_label("Debug Geometry"), EDITOR_UI_METRICS.section_row
    )
    debug_geometry_rows = document.create_vstack("scene-debug-geometry-settings")
    debug_geometry_rows.set_layout_spacing(EDITOR_UI_METRICS.compact_spacing)
    root.add_stretch_child(debug_geometry_rows)
    dialog = document.create_dialog("Scene Properties")
    dialog.actions = [DialogAction("close", "Close", is_default=True, is_cancel=True)]
    dialog.set_content(root)
    result = NativeScenePropertiesDialog(
        document,
        controller,
        dialog_service,
        dialog,
        fixed_update_frequency,
        time_scale,
        background,
        ambient,
        intensity,
        skybox_type,
        skybox_color,
        skybox_top,
        skybox_horizon,
        skybox_bottom,
        skybox_top_exponent,
        skybox_bottom_exponent,
        pipelines,
        remove_pipeline,
        debug_geometry_rows,
        viewport,
        request_render,
        time_overrides,
    )
    weak_result = weakref.ref(result)

    def owner() -> NativeScenePropertiesDialog | None:
        return weak_result()

    for key, (_label, button) in time_overrides.items():
        button.connect_clicked(
            lambda selected=key: owner()._toggle_time_override(selected) if owner() is not None else None
        )

    for button, color_field in (
        (background, "background"),
        (ambient, "ambient"),
        (skybox_color, "skybox"),
        (skybox_top, "skybox_top"),
        (skybox_horizon, "skybox_horizon"),
        (skybox_bottom, "skybox_bottom"),
    ):
        button.connect_clicked(
            lambda selected=color_field: owner().pick_color(selected)
            if owner() is not None
            else None
        )
    intensity.connect_changed(
        lambda value: owner().set_intensity(value) if owner() is not None else None
    )
    fixed_update_frequency.connect_changed(
        lambda value: owner().set_fixed_update_frequency(value)
        if owner() is not None
        else None
    )
    time_scale.connect_changed(
        lambda value: owner().set_time_scale(value)
        if owner() is not None
        else None
    )
    skybox_type.connect_changed(
        lambda index, _text: owner().set_skybox_type(index) if owner() is not None else None
    )
    skybox_top_exponent.connect_changed(
        lambda value: owner().set_skybox_top_exponent(value)
        if owner() is not None
        else None
    )
    skybox_bottom_exponent.connect_changed(
        lambda value: owner().set_skybox_bottom_exponent(value)
        if owner() is not None
        else None
    )
    remove_pipeline.connect_clicked(
        lambda: owner().remove_selected_pipeline() if owner() is not None else None
    )
    return result


def connect_scene_settings_command(menu_bar, command_id: int, dialog) -> None:
    weak_dialog = weakref.ref(dialog)

    def activated(_menu_index: int, activated_id: int, _command) -> None:
        owner = weak_dialog()
        if activated_id == command_id and owner is not None:
            owner.show()

    menu_bar.connect_activated(activated)


__all__ = [
    "NativeEntityClassificationDialog",
    "NativeScenePropertiesDialog",
    "NativeShadowSettingsDialog",
    "build_native_entity_classification_dialog",
    "build_native_scene_properties_dialog",
    "build_native_shadow_settings_dialog",
    "connect_scene_settings_command",
]
