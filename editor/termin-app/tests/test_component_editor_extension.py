from types import SimpleNamespace
from unittest.mock import Mock, call

import pytest

from termin.editor_core.component_editor_extension import (
    ComponentEditorExtensionRegistry,
    ComponentEditorExtensionSession,
    ComponentExtensionPresentation,
)
from termin.editor_native.component_extensions import NativeComponentExtensionProjectorRegistry


@pytest.fixture
def session():
    events = Mock()
    registry = ComponentEditorExtensionRegistry()
    registry.register("First", lambda: events.first)
    registry.register("Second", lambda: events.second)
    events.project.side_effect = lambda extension, name: ComponentExtensionPresentation(close=extension.close)
    return ComponentEditorExtensionSession(
        editor=lambda: "editor", presenter=events.project, present=events.present,
        clear_presentation=events.clear, registry=registry,
    ), events


def test_component_extension_session_replaces_and_clears_exactly_once(session):
    extensions, events = session
    extensions.select_component("entity", "ref", "First")
    assert extensions.active_type_name == "First"
    extensions.select_component("entity", "ref", "Second")
    assert extensions.active_type_name == "Second"
    extensions.clear()
    assert extensions.active_type_name == ""
    assert events.mock_calls == [
        call.clear(),
        call.first.attach("editor", "entity", "ref"), call.project(events.first, "First"),
        call.present("First", ComponentExtensionPresentation(close=events.first.close)),
        call.first.detach(), call.clear(), call.first.close(),
        call.second.attach("editor", "entity", "ref"), call.project(events.second, "Second"),
        call.present("Second", ComponentExtensionPresentation(close=events.second.close)),
        call.second.detach(), call.clear(), call.second.close(),
    ]


def test_component_extension_session_detaches_and_clears_failed_projection(session):
    extensions, events = session
    events.project.side_effect = RuntimeError("projection failed")
    with pytest.raises(RuntimeError, match="projection failed"):
        extensions.select_component("entity", "ref", "First")
    assert extensions.active_type_name == ""
    assert events.mock_calls == [
        call.clear(), call.first.attach("editor", "entity", "ref"), call.project(events.first, "First"),
        call.first.detach(), call.clear(),
    ]


def test_component_extension_session_clears_presentation_when_detach_fails(session):
    extensions, events = session
    extensions.select_component("entity", "ref", "First")
    events.first.detach.side_effect = RuntimeError("detach failed")
    with pytest.raises(RuntimeError, match="detach failed"):
        extensions.clear()
    assert extensions.active_type_name == ""
    assert events.mock_calls[-3:] == [call.first.detach(), call.clear(), call.first.close()]


def test_native_component_extension_projector_registry_owns_frontend_boundary(document):
    registry = NativeComponentExtensionProjectorRegistry(document)
    project = Mock(return_value=ComponentExtensionPresentation(right_panel=document.create_vstack("panel")))
    registry.register("Native", project)
    extension = object()
    assert registry.project(extension, "Native") is project.return_value
    project.assert_called_once_with(extension, document)
    with pytest.raises(KeyError, match="Missing"):
        registry.project(extension, "Missing")


def _pointer(phase, button=0):
    return SimpleNamespace(phase=phase, button=button)


def test_native_component_extension_context_dispatches_latest_handler_first(extension_context):
    context = extension_context
    handlers = Mock()
    handlers.first.return_value = True
    handlers.second.return_value = False
    for handler in (handlers.first, handlers.second):
        context.add_viewport_click_interceptor(handler)
        context.add_viewport_pointer_handler(handler)
    event = _pointer("down")
    assert context.dispatch_viewport_click(event)
    assert context.dispatch_viewport_pointer(event)
    assert handlers.mock_calls == [call.second(event), call.first(event)] * 2


def test_native_component_extension_context_retains_pointer_owner_until_terminal_event(extension_context):
    context = extension_context
    owner = Mock(side_effect=lambda event: event.phase == "down")
    late = Mock(return_value=False)
    context.add_viewport_pointer_handler(owner)
    context.add_viewport_pointer_handler(late)
    down, move, wrong_up, up = _pointer("down"), _pointer("move", -1), _pointer("up", 1), _pointer("up")
    assert context.dispatch_viewport_pointer(down)
    late.return_value = True
    for event in (move, wrong_up, up):
        assert context.dispatch_viewport_pointer(event)
    assert owner.call_args_list == [call(down), call(move), call(wrong_up), call(up)]
    late.assert_called_once_with(down)

    cancel = _pointer("cancel")
    assert context.dispatch_viewport_pointer(down)
    assert context.dispatch_viewport_pointer(cancel)
    assert late.call_args_list == [call(down), call(down), call(cancel)]
    assert not context.dispatch_viewport_pointer(cancel)


def test_native_component_extension_context_retains_provisional_owner_after_down_failure(extension_context):
    owner = Mock(side_effect=[RuntimeError("expected down failure"), True])
    extension_context.add_viewport_pointer_handler(owner)
    down, cancel = _pointer("down"), _pointer("cancel")
    with pytest.raises(RuntimeError, match="expected down failure"):
        extension_context.dispatch_viewport_pointer(down)
    assert extension_context.dispatch_viewport_pointer(cancel)
    assert not extension_context.dispatch_viewport_pointer(cancel)
    assert owner.call_args_list == [call(down), call(cancel)]
