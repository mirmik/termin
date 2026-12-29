import gc
import weakref
from unittest.mock import Mock

import pytest

from termin.editor_core.navigation_settings_model import NavigationSettingsController
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.navigation_settings_dialogs import (
    build_native_agent_types_dialog,
    build_native_navmesh_areas_dialog,
)
from termin.gui_native import Rect
from termin.navmesh.settings import NavigationSettingsManager


@pytest.fixture
def navigation(text_document, tmp_path):
    manager = NavigationSettingsManager()
    manager.set_project_path(tmp_path)
    render = Mock()
    ui = {"viewport": lambda: Rect(0, 0, 1000, 700), "request_render": render}
    service = NativeDialogService(text_document, **ui)

    def build(builder):
        return builder(text_document, NavigationSettingsController(manager), dialog_service=service, **ui)

    yield build
    render.assert_called()
    assert text_document.live_widget_count == 0


def test_native_agent_types_dialog_stages_cancel_saves_and_releases(navigation):
    dialog = navigation(build_native_agent_types_dialog)
    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].bounds.height == root.children[1].bounds.height == EDITOR_UI_METRICS.field_row
    assert root.children[0].children[0].bounds.width == EDITOR_UI_METRICS.form_label
    dialog.add()
    assert dialog.dialog.activate("cancel")
    assert dialog.show()
    assert len(dialog.controller.snapshot.agents) == 1
    dialog.add()
    dialog.name.text = "Scout"
    assert dialog.dialog.activate("ok")
    assert dialog.show()
    first, second = dialog.controller.snapshot.agents
    assert second.name == "Scout" and first.name != second.name
    dialog.close()
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None


def test_native_navmesh_areas_dialog_saves_and_reopens(navigation):
    dialog = navigation(build_native_navmesh_areas_dialog)
    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    assert root.children[0].bounds.height == EDITOR_UI_METRICS.section_row
    names = dialog.names.text.split("\n")
    names[7] = "Jump"
    dialog.names.text = "\n".join(names)
    assert dialog.dialog.activate("ok")
    assert dialog.show()
    assert dialog.names.text.split("\n") == names
    dialog.close()
