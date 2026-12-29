from unittest.mock import Mock, sentinel

import pytest

from termin.editor_core.inspector_model import InspectorModel
from termin.editor_native.project_extensions import NativeProjectEditorContext
from termin.editor_native.tool_inspector import build_native_tool_inspector
from termin.gui_native import CommandData, CommandModel, KeyCode, Rect


@pytest.fixture
def project(document, extension_context, scene):
    selection = InspectorModel(None)
    tools = build_native_tool_inspector(document)
    return NativeProjectEditorContext(
        document=document, menu_bar=document.create_menu_bar(), dialog_service=None,
        viewport=lambda: Rect(0, 0, 1280, 720), request_render=extension_context.request_render,
        request_stop_play=lambda: False, extension_context=extension_context,
        get_scene=lambda: scene, get_selected_entity=lambda: selection.target,
        select_scene_object=selection.show_entity,
        register_tool_inspector=tools.register, unregister_tool_inspector=tools.unregister,
        show_tool_inspector=lambda key, label: tools.set_target(key, label=label),
    )


def test_project_menu_routes_shortcut_only_to_its_owner(project):
    other, selected = Mock(), Mock()
    first = CommandModel()
    first.append(CommandData("first", "First", shortcut="F11"))
    project.add_project_menu("first", "First", first, other)
    model = CommandModel()
    action = model.append(CommandData("action", "Action", shortcut="F12"))
    project.request_render.reset_mock()
    index = project.add_project_menu("project.tools", "Tools", model, selected)
    project.request_render.assert_called_once_with()
    assert project.menu_bar.entries[index].stable_id == "project.tools"
    assert project.menu_bar.dispatch_shortcut(KeyCode.F12.value, 0)
    other.assert_not_called()
    selected.assert_called_once()
    command_id, command = selected.call_args.args
    assert (command_id, command.stable_id) == (action, "action")
    with pytest.raises(ValueError, match="already registered"):
        project.add_project_menu("project.tools", "Duplicate", model, selected)


def test_project_tool_replaces_its_interceptor_and_keeps_independent_listeners(project, extension_context):
    independent, previous = Mock(return_value=False), Mock(return_value=True)
    project.add_viewport_click_interceptor(independent)
    project.set_viewport_click_interceptor(previous)
    project.set_viewport_click_interceptor(lambda _: True)
    project.add_viewport_overlay_drawer(project.request_viewport_update)
    project.begin_viewport_tool()
    assert extension_context.active_viewport_tools == 1
    assert extension_context.dispatch_viewport_click(sentinel.click)
    assert extension_context.draw_viewport_overlays()
    extension_context.request_render.assert_called_once_with()

    project.end_viewport_tool()
    project.set_viewport_click_interceptor(None)
    assert not extension_context.dispatch_viewport_click(sentinel.click)
    independent.assert_called_once_with(sentinel.click)
    previous.assert_not_called()
    assert extension_context.active_viewport_tools == 0


def test_project_tool_inspects_selected_entity(project):
    target = project.scene.create_entity("Terrain")
    project.select_entity(target)
    assert project.selected_entity == target
    panel = project.document.create_vstack("terrain-panel")
    project.register_tool_inspector_panel("terrain", panel)
    project.show_tool_inspector_panel("terrain", target.name)
    assert panel.parent is not None
    project.request_render.assert_called_once_with()
    assert project.unregister_tool_inspector_panel("terrain") is panel
    assert panel.parent is None
    project.select_entity(None)
    assert project.selected_entity is None
