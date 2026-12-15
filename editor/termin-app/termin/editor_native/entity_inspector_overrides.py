"""Comparison with the immediate base of the open scene."""

from __future__ import annotations

from dataclasses import dataclass
import logging
import math
import weakref

from termin.editor_core.entity_inspector_model import EntityInspectorController, SceneOverrideField
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.geombase import Quat
from termin.gui_native import SrgbColor, TcDocument, TextOverflow


_logger = logging.getLogger(__name__)


def _value_text(value: object) -> str:
    if value is None:
        return "None"
    if isinstance(value, float):
        return f"{value:.6g}"
    if isinstance(value, (list, tuple)):
        return ", ".join(_value_text(item) for item in value)
    if isinstance(value, str):
        return value or '""'
    return str(value)


def _base_text(item: SceneOverrideField) -> str:
    value = item.base_value
    if item.component_type is None and item.field == "transform.rotation":
        try:
            angles = Quat(*value).to_euler()
            return ", ".join(f"{math.degrees(angle):.3f}" for angle in angles)
        except (TypeError, ValueError) as error:
            _logger.error("Invalid base rotation for %s: %s", item.entity_uuid, error)
            return "Invalid rotation"
    return _value_text(value)


@dataclass(frozen=True)
class _FieldWidgets:
    label: object
    value: object
    button: object


class SceneOverridePanel:
    """Keep the controls alive while pinning, resetting or dragging a field."""

    def __init__(self, document: TcDocument, controller: EntityInspectorController, section: str):
        self.root = document.create_vstack(f"native-inspector-{section}-overrides")
        self.root.stable_id = f"editor.inspector.overrides.{section}"
        self.root.set_layout_spacing(EDITOR_UI_METRICS.compact_spacing)
        self.root.visible = False
        self.widgets: dict[str, _FieldWidgets] = {}
        self._document = document
        self._controller = controller
        self._items: dict[str, SceneOverrideField] = {}

    def apply(self, rows: tuple[SceneOverrideField, ...]) -> None:
        def layout(items):
            return [(item.entity_uuid, item.component_type, item.field, item.base_source) for item in items]

        if layout(rows) != layout(self._items.values()):
            self._rebuild(rows)
        self._items = {item.field: item for item in rows}
        self.root.visible = bool(rows)
        for item in rows:
            widgets = self.widgets[item.field]
            widgets.label.text = ("• " if item.local else "") + item.label
            widgets.label.set_color(
                SrgbColor(0.50, 0.80, 1.0, 1.0) if item.local else SrgbColor(0.77, 0.79, 0.84, 1.0)
            )
            widgets.value.text = _base_text(item)
            widgets.button.set_text("Reset" if item.local else "Pin")

    def _rebuild(self, rows: tuple[SceneOverrideField, ...]) -> None:
        for child in tuple(self.root.children):
            if not self._document.destroy_widget_recursive(child.handle):
                raise RuntimeError("failed to remove scene override controls")
        self.widgets.clear()
        source = None
        owner = weakref.ref(self)
        for item in rows:
            if item.base_source != source:
                source = item.base_source
                title = self._document.create_label(f"Base · {source}", "native-inspector-base-source")
                title.set_font_size(13.0)
                title.set_overflow(TextOverflow.Ellipsis)
                self.root.add_fixed_child(title, EDITOR_UI_METRICS.compact_status_row)
            row = self._document.create_hstack("native-inspector-override")
            row.set_layout_spacing(EDITOR_UI_METRICS.spacing)
            label = self._document.create_label("", "native-inspector-override-name")
            label.set_overflow(TextOverflow.Ellipsis)
            value = self._document.create_label("", "native-inspector-override-base")
            value.set_overflow(TextOverflow.Ellipsis)
            button = self._document.create_button("", "native-inspector-override-action")
            button.widget.stable_id = f"{self.root.stable_id}.{item.field}"

            def activate(key=item.field):
                panel = owner()
                if panel is not None:
                    panel._controller.toggle_scene_override(panel._items[key])

            button.connect_clicked(activate)
            row.add_fixed_child(label, EDITOR_UI_METRICS.inspector_label)
            row.add_stretch_child(value)
            row.add_fixed_child(button.widget, 58.0)
            self.root.add_fixed_child(row, EDITOR_UI_METRICS.compact_row)
            self.widgets[item.field] = _FieldWidgets(label, value, button)
