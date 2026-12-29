from unittest.mock import Mock, call

import pytest

from termin.display import Display
from termin.editor_core.viewport_list_model import ViewportListController
from termin.render_framework import render_target_new


def test_viewport_list_hierarchy_and_selection_survive_new_wrappers(viewport_display, scene, request):
    display = viewport_display
    viewport, = display.viewports
    root = scene.create_entity("Root")
    scene.create_entity("Child").transform.set_parent(root.transform)
    viewport.internal_entities = root
    xr = render_target_new("Headset")
    request.addfinalizer(xr.free)
    xr.kind = "xr_stereo"
    controller = ViewportListController()
    controller.set_displays([display])
    window, targets = controller.set_render_targets([viewport.render_target, xr]).roots
    view, = window.children
    entity, = view.children
    assert (window.label, view.label) == ("Editor", "Game (Main)")
    assert (entity.label, entity.children[0].label) == ("Root", "Child")
    assert [node.label for node in targets.children] == ["Main", "Headset [XR Stereo]"]

    selected = Mock()
    controller.viewport_selected.connect(selected)
    controller.select(view.stable_id)
    selected.assert_called_once_with(view.value)
    assert controller.selected_display() is display
    controller.set_display_name(display, "Preview")

    replacement = Display.from_handle(*display.handle)
    snapshot = controller.set_displays([replacement])
    assert snapshot.selected_id == view.stable_id
    assert controller.selected_display() is replacement
    assert snapshot.find(view.stable_id).value is not view.value
    assert snapshot.roots[0].label == "Preview"


def test_viewport_list_actions_rename_and_stale_selection_reconciliation(viewport_display):
    display = viewport_display
    viewport, = display.viewports
    target = viewport.render_target
    controller = ViewportListController()
    controller.set_displays([display])
    window, targets = controller.set_render_targets([target]).roots
    view, = window.children
    target_id = targets.children[0].stable_id
    events = Mock()
    controller.viewport_add_requested.connect(events.add_view)
    controller.viewport_remove_requested.connect(events.remove_view)
    controller.render_target_remove_requested.connect(events.remove_target)
    controller.render_target_add_requested.connect(events.add_target)

    controller.select(window.stable_id)
    controller.request_add_viewport()
    controller.request_remove(view.stable_id)
    controller.request_remove(target_id)
    controller.request_add_render_target("xr_stereo")
    assert events.mock_calls == [
        call.add_view(display), call.remove_view(view.value),
        call.remove_target(target), call.add_target("xr_stereo"),
    ]

    controller.rename(view.stable_id, " Renamed ")
    controller.rename(target_id, " NewTarget ")
    assert (viewport.name, target.name) == ("Renamed", "NewTarget")
    with pytest.raises(ValueError, match="name cannot be empty"):
        controller.rename(target_id, "   ")

    controller.select(view.stable_id)
    display.remove_viewport(viewport)
    viewport.destroy()
    assert controller.refresh().selected_id is None
