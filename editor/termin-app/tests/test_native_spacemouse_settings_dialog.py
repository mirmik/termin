import gc
import weakref
from unittest.mock import Mock

import pytest

from termin.editor_core.spacemouse_controller import SpaceMouseController
from termin.editor_core.spacemouse_settings_model import SpaceMouseSettingsController
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.spacemouse_settings_dialog import build_native_spacemouse_settings_dialog
from termin.gui_native import Constraints, PresentationMetrics, Rect, Size


@pytest.fixture(autouse=True)
def bundled_font(monkeypatch):
    monkeypatch.delenv("TERMIN_UI_FONT", raising=False)


def test_native_spacemouse_settings_apply_and_fit_on_reopen_at_each_density(text_document):
    render = Mock()
    spacemouse = SpaceMouseController()
    dialog = build_native_spacemouse_settings_dialog(
        text_document, SpaceMouseSettingsController(spacemouse),
        viewport=lambda: Rect(0, 0, 800, 680), request_render=render,
    )

    assert dialog.show()
    mode, horizon = dialog.dialog.widget.children[0].children[:2]
    assert mode.bounds.height == EDITOR_UI_METRICS.field_row
    assert horizon.bounds.height == EDITOR_UI_METRICS.compact_row
    assert mode.children[0].bounds.width == EDITOR_UI_METRICS.form_label
    dialog.mode.selected_index = 0
    dialog.deadzone.value = 25
    dialog.inversions[0].checked = True
    assert not spacemouse.fly_mode and spacemouse.invert_x
    assert spacemouse.deadzone == 25
    assert dialog.dialog.activate("close")

    for density in (1.0, 1.5, 2.0):
        text_document.presentation_metrics = PresentationMetrics(density, 1, Size(800 * density, 680 * density))
        assert dialog.show()
        assert dialog.mode.selected_index == 0 and dialog.inversions[0].checked
        assert dialog.deadzone.value == 25
        rows = [row for row in dialog.dialog.widget.children[0].children if row.children]
        assert len(rows) == 7 + len(dialog.inversions)
        for row in rows:
            label = row.children[0]
            assert label.measure(Constraints()).width <= label.bounds.width, (density, row.debug_name)
        assert dialog.dialog.close()

    dialog.close()
    assert text_document.live_widget_count == 0
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None
    render.assert_called()
