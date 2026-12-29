from unittest.mock import Mock

import pytest

from termin.base import MouseButton
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.gui_native import (
    DrawCommandType,
    DrawList,
    KeyCode,
    KeyEvent,
    KeyEventType,
    MessageBoxKind,
    PaintContext,
    PointerEvent,
    PointerEventType,
    Rect,
)


@pytest.fixture
def hooks():
    return Mock()


@pytest.fixture
def service(text_document, hooks):
    service = NativeDialogService(
        text_document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=hooks.render,
        register_color_picker=hooks.register,
        unregister_color_picker=hooks.unregister,
    )
    yield service
    assert service.active_count == 0
    assert text_document.live_widget_count == 0


def _active_dialog(service):
    dialog, = service._active.values()
    return dialog


def _key(key: KeyCode) -> KeyEvent:
    event = KeyEvent()
    event.type = KeyEventType.Down
    event.key = key
    return event


def _painted_text(document) -> list[str]:
    draw_list = DrawList()
    document.paint(PaintContext(draw_list))
    return [command.text for command in draw_list.commands if command.type == DrawCommandType.Text]


def _click(document, bounds, *, offset_y=None):
    event = PointerEvent()
    event.button = MouseButton.LEFT.value
    event.x = bounds.x + bounds.width * 0.5
    event.y = bounds.y + (bounds.height * 0.5 if offset_y is None else offset_y)
    event.type = PointerEventType.Down
    assert document.dispatch_pointer_event(event)
    event.type = PointerEventType.Up
    return document.dispatch_pointer_event(event)


def _scroll_to_end(document, bounds) -> None:
    event = PointerEvent()
    event.type = PointerEventType.Wheel
    event.wheel_y = -1000.0
    event.x = bounds.x + bounds.width * 0.5
    event.y = bounds.y + bounds.height * 0.5
    assert document.dispatch_pointer_event(event)


def test_native_dialog_service_delivers_input_and_releases_dialog(document, service, hooks):
    values = []
    service.show_input("Rename", "Name", "entity", values.append)
    assert service.active_count == 1
    hooks.render.assert_called()
    hooks.render.reset_mock()
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == ["entity"]
    hooks.render.assert_called()


def test_native_dialog_service_shows_and_releases_warning(document, service):
    closed = Mock()
    service.show_warning("CPU Vulkan Renderer", "Vulkan is using the CPU", on_close=closed)
    assert _active_dialog(service).kind == MessageBoxKind.Warning
    closed.assert_not_called()
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    closed.assert_called_once_with()


def test_native_dialog_service_maps_choice_cancel_to_none(document, service):
    values = []
    service.show_choice(
        "Delete", "Delete children?", ["Delete", "Cancel"], values.append, default="Delete", cancel="Cancel",
    )
    assert document.dispatch_key_event(_key(KeyCode.Escape))
    assert values == [None]


def test_native_dialog_service_scrolls_review_details_and_delivers_explicit_choice(document, service):
    values = []
    message = "Review the changes before continuing."
    lines = [f"Field {index}  12345678-1234-1234-1234-{index:012d}" for index in range(100)]
    service.show_review(
        title="Review Changes",
        message=message,
        details="\n".join(lines),
        choices=["Record Fields", "Discard All", "Cancel"],
        on_result=values.append,
        cancel="Cancel",
    )
    dialog = _active_dialog(service)
    content, record, discard, cancel = dialog.widget.children
    text = _painted_text(document)
    assert message in text
    assert lines[0] in text
    assert lines[-1] not in text
    bounds = content.children[1].bounds
    for button in (record, discard, cancel):
        assert bounds.y + bounds.height <= button.bounds.y
        assert button.bounds.y + button.bounds.height <= 480.0
    _scroll_to_end(document, bounds)
    text = _painted_text(document)
    assert message in text
    assert lines[-1] in text
    assert lines[0] not in text
    assert values == []

    _click(document, discard.bounds)
    assert values == ["Discard All"]


@pytest.mark.parametrize("key", [KeyCode.Escape, KeyCode.Enter])
def test_native_dialog_service_review_cancels_from_keyboard(document, service, key):
    values = []
    service.show_review(
        title="Review Changes",
        message="Discard changes?",
        details="One changed field",
        choices=["Discard All", "Cancel"],
        on_result=values.append,
        cancel="Cancel",
    )
    assert document.dispatch_key_event(_key(key))
    assert values == [None]


def test_native_dialog_service_scrolls_list_and_previews_full_row_before_confirmation(document, service):
    results = []
    rows = [f"Field {index}\nUUID {index:012d}" for index in range(100)]
    rows[-1] += "\n" + "directory/" * 250 + "\nReason at the end"
    service.show_list_choice(
        title="Unapplied Changes",
        message="Select a change to inspect.",
        items=rows,
        confirm="Inspect",
        on_result=results.append,
    )
    dialog = _active_dialog(service)
    content, confirm, cancel = dialog.widget.children
    _, listing, preview = content.children
    assert not confirm.enabled
    assert listing.bounds.height > 0
    assert listing.bounds.y + listing.bounds.height <= preview.bounds.y
    assert preview.bounds.y + preview.bounds.height <= confirm.bounds.y
    assert cancel.bounds.y + cancel.bounds.height <= 480.0
    text = _painted_text(document)
    assert "Field 0" in text and "Field 99" not in text
    _scroll_to_end(document, listing.bounds)
    text = _painted_text(document)
    assert "Field 99" in text and "Field 0" not in text
    _click(document, listing.bounds, offset_y=listing.bounds.height - 12.0)
    assert confirm.enabled and results == []
    assert "Reason at the end" not in _painted_text(document)
    _scroll_to_end(document, preview.bounds)
    assert "Reason at the end" in _painted_text(document)
    _click(document, confirm.bounds)
    assert results == [99]


@pytest.mark.parametrize("action", ["escape", "cancel", "close", "confirm"])
def test_native_dialog_service_list_choice_requires_explicit_confirmation(document, service, action):
    results = []
    service.show_list_choice(
        title="Select target",
        message="Select an entity.",
        items=["Lamp", "Lamp"],
        confirm="Rebind",
        on_result=results.append,
    )
    dialog = _active_dialog(service)
    content, confirm, cancel = dialog.widget.children
    _click(document, content.children[1].bounds, offset_y=12.0)
    assert document.dispatch_key_event(_key(KeyCode.Down))
    assert results == []
    if action == "escape":
        assert document.dispatch_key_event(_key(KeyCode.Escape))
    elif action == "close":
        assert dialog.close()
    elif action == "cancel":
        _click(document, cancel.bounds)
    else:
        _click(document, confirm.bounds)
    assert results == ([1] if action == "confirm" else [None])


@pytest.mark.parametrize("accept", ["enter", "click"])
def test_color_picker_lifetime_and_result(document, service, hooks, accept):
    values = []
    color = (0.1, 0.2, 0.3, 0.4)
    service.show_color(color, values.append)
    dialog = _active_dialog(service)
    hooks.register.assert_called_once()
    picker = hooks.register.call_args.args[0]
    assert picker.handle.valid
    hooks.unregister.assert_not_called()

    if accept == "enter":
        assert document.dispatch_key_event(_key(KeyCode.Enter))
    else:
        assert _click(document, dialog.widget.children[-2].bounds)
    assert values == [pytest.approx(color)]
    hooks.unregister.assert_called_once_with(picker)


def test_native_dialog_service_layer_mask_roundtrip_and_lifetime(document, service, click_widget):
    values = []
    mask = (1 << 63) | 0b101
    service.show_layer_mask(mask, tuple(f"Layer {index}" for index in range(64)), values.append)
    content = _active_dialog(service).widget.children[0]
    assert content.children[0].bounds.height == EDITOR_UI_METRICS.field_row
    rows = content.children[1].children[0].children
    assert len(rows) == 64
    assert rows[0].bounds.height == EDITOR_UI_METRICS.compact_row
    click_widget(rows[1].children[0])
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == [mask | 0b010]


def test_native_dialog_service_save_file_delivers_path_and_releases_dialog(document, service, tmp_path):
    values = []
    service.show_save_file(
        "Save Pipeline", str(tmp_path), "Pipeline | *.pipeline", values.append, default_name="main.pipeline",
    )
    assert _active_dialog(service).title == "Save Pipeline"
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == [str(tmp_path / "main.pipeline")]
