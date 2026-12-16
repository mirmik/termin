from __future__ import annotations
from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy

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
    ModifierFlag,
    PaintContext,
    PointerEvent,
    PointerEventType,
    Rect,
)


def _key(key: KeyCode) -> KeyEvent:
    event = KeyEvent()
    event.type = KeyEventType.Down
    event.key = key
    return event


def _painted_text(document) -> list[str]:
    draw_list = DrawList()
    document.paint(PaintContext(draw_list))
    return [command.text for command in draw_list.commands if command.type == DrawCommandType.Text]


def _click(document, bounds, *, offset_y=None, modifiers=0) -> None:
    event = PointerEvent()
    event.button = MouseButton.LEFT.value
    event.modifiers = modifiers
    event.x = bounds.x + bounds.width * 0.5
    event.y = bounds.y + (bounds.height * 0.5 if offset_y is None else offset_y)
    event.type = PointerEventType.Down
    assert document.dispatch_pointer_event(event)
    event.type = PointerEventType.Up
    document.dispatch_pointer_event(event)


def _scroll_to_end(document, bounds) -> None:
    event = PointerEvent()
    event.type = PointerEventType.Wheel
    event.wheel_y = -1000.0
    event.x = bounds.x + bounds.width * 0.5
    event.y = bounds.y + bounds.height * 0.5
    assert document.dispatch_pointer_event(event)


def test_native_dialog_service_delivers_input_and_releases_dialog() -> None:
    document = tc_ui_document_create()
    renders: list[bool] = []
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: renders.append(True),
    )
    values: list[str | None] = []

    service.show_input("Rename", "Name", "entity", values.append)
    assert service.active_count == 1
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == ["entity"]
    assert service.active_count == 0
    assert document.live_widget_count == 0
    assert len(renders) == 2
    tc_ui_document_destroy(document)


def test_native_dialog_service_shows_and_releases_warning() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )

    service.show_warning("CPU Vulkan Renderer", "Vulkan is using the CPU")

    dialog = next(iter(service._active.values()))
    assert dialog.kind == MessageBoxKind.Warning
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert service.active_count == 0
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_dialog_service_maps_choice_cancel_to_none() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    values: list[str | None] = []

    service.show_choice(
        "Delete",
        "Delete children?",
        ["Delete", "Cancel"],
        values.append,
        default="Delete",
        cancel="Cancel",
    )
    assert document.dispatch_key_event(_key(KeyCode.Escape))
    assert values == [None]
    assert service.active_count == 0
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_dialog_service_scrolls_review_details_and_delivers_explicit_choice() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    values: list[str | None] = []
    message = "Review the changes before continuing."
    lines = [f"Field {index}  12345678-1234-1234-1234-{index:012d}" for index in range(100)]

    try:
        service.show_review(
            title="Review Changes",
            message=message,
            details="\n".join(lines),
            choices=["Record Fields", "Discard All", "Cancel"],
            on_result=values.append,
            cancel="Cancel",
        )
        dialog = next(iter(service._active.values()))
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
        assert service.active_count == 0
        assert document.live_widget_count == 0
    finally:
        tc_ui_document_destroy(document)


@pytest.mark.parametrize("key", [KeyCode.Escape, KeyCode.Enter])
def test_native_dialog_service_review_cancels_from_keyboard(key: KeyCode) -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    values: list[str | None] = []
    try:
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
        assert service.active_count == 0
        assert document.live_widget_count == 0
    finally:
        tc_ui_document_destroy(document)


def test_native_dialog_service_scrolls_list_and_previews_full_row_before_confirmation() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    results = []
    rows = [f"Field {index}\nUUID {index:012d}" for index in range(100)]
    rows[-1] += "\n" + "directory/" * 250 + "\nReason at the end"
    try:
        service.show_list_choice(
            title="Unapplied Changes",
            message="Select a change to inspect.",
            items=rows,
            confirm="Inspect",
            on_result=results.append,
        )
        dialog = next(iter(service._active.values()))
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
        assert service.active_count == 0
        assert document.live_widget_count == 0
    finally:
        tc_ui_document_destroy(document)


@pytest.mark.parametrize("action", ["escape", "cancel", "close", "confirm"])
def test_native_dialog_service_list_choice_requires_explicit_confirmation(action: str) -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 800.0, 600.0),
        request_render=lambda: None,
    )
    results = []
    try:
        service.show_list_choice(
            title="Select target",
            message="Select an entity.",
            items=["Lamp", "Lamp"],
            confirm="Rebind",
            on_result=results.append,
        )
        dialog = next(iter(service._active.values()))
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
        assert service.active_count == 0
        assert document.live_widget_count == 0
    finally:
        tc_ui_document_destroy(document)


@pytest.mark.parametrize("confirm_selection", [False, True])
def test_native_dialog_multi_choice_previews_selection_and_waits_for_confirmation(confirm_selection):
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    results = []
    try:
        service.show_multi_choice(
            title="Transfer to Generator",
            message="Choose local changes to compare with a separately generated base. "
                    "Use Ctrl to toggle or Shift to select a range.",
            items=[f"Field {i}\nBase {i} to {i+1}" for i in range(25)],
            confirm="Choose Base...",
            on_result=results.append,
        )
        dialog = next(iter(service._active.values()))
        content, confirm, cancel = dialog.widget.children
        _, tools, listing, preview = content.children
        _, select_all, clear = tools.children
        assert not confirm.enabled
        assert listing.bounds.height > 90
        assert preview.bounds.y + preview.bounds.height <= confirm.bounds.y
        assert cancel.bounds.y + cancel.bounds.height <= 480.0
        _click(document, select_all.bounds)
        assert confirm.enabled and "25 selected" in _painted_text(document)
        _scroll_to_end(document, preview.bounds)
        assert "Base 24 to 25" in _painted_text(document)
        _click(document, clear.bounds)
        assert not confirm.enabled and "0 selected" in _painted_text(document)
        _click(document, listing.bounds, offset_y=10.0)
        _click(document, listing.bounds, offset_y=98.0, modifiers=int(ModifierFlag.Ctrl))
        assert "2 selected" in _painted_text(document)
        assert results == []
        if confirm_selection:
            _click(document, confirm.bounds)
            assert results == [(0, 2)]
        else:
            assert document.dispatch_key_event(_key(KeyCode.Escape))
            assert results == [None]
        assert service.active_count == 0
        assert document.live_widget_count == 0
    finally:
        tc_ui_document_destroy(document)


def test_native_dialog_service_delivers_color_and_releases_dialog() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    values: list[tuple[float, float, float, float] | None] = []

    service.show_color((0.1, 0.2, 0.3, 0.4), values.append)
    assert service.active_count == 1
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == [pytest.approx((0.1, 0.2, 0.3, 0.4))]
    assert service.active_count == 0
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_dialog_service_registers_and_releases_color_picker() -> None:
    document = tc_ui_document_create()
    registered = []
    released = []
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
        register_color_picker=registered.append,
        unregister_color_picker=released.append,
    )

    service.show_color((0.1, 0.2, 0.3, 0.4), lambda _value: None)
    assert len(registered) == 1
    assert registered[0].handle.valid
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert released == registered
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_dialog_service_delivers_color_from_default_button_click() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    values: list[tuple[float, float, float, float] | None] = []

    service.show_color((0.1, 0.2, 0.3, 0.4), values.append)
    dialog = next(iter(service._active.values()))
    default_button = dialog.widget.children[-2]
    bounds = default_button.bounds
    event = PointerEvent()
    event.button = MouseButton.LEFT.value
    event.x = bounds.x + bounds.width * 0.5
    event.y = bounds.y + bounds.height * 0.5
    event.type = PointerEventType.Down
    assert document.dispatch_pointer_event(event)
    event.type = PointerEventType.Up
    assert document.dispatch_pointer_event(event)

    assert values == [pytest.approx((0.1, 0.2, 0.3, 0.4))]
    assert service.active_count == 0
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_dialog_service_layer_mask_roundtrip_and_lifetime() -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 640.0, 480.0),
        request_render=lambda: None,
    )
    values: list[int | None] = []

    service.show_layer_mask(0b101, tuple(f"Layer {index}" for index in range(64)), values.append)
    assert service.active_count == 1
    dialog = next(iter(service._active.values()))
    content = dialog.widget.children[0]
    assert content.children[0].bounds.height == EDITOR_UI_METRICS.field_row
    layer_list = content.children[1].children[0]
    assert layer_list.children[0].bounds.height == EDITOR_UI_METRICS.compact_row
    assert document.live_widget_count > 100
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == [0b101]
    assert service.active_count == 0
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_dialog_service_save_file_delivers_path_and_releases_dialog(tmp_path) -> None:
    document = tc_ui_document_create()
    service = NativeDialogService(
        document,
        viewport=lambda: Rect(0.0, 0.0, 800.0, 600.0),
        request_render=lambda: None,
    )
    values: list[str | None] = []

    service.show_save_file(
        "Save Pipeline",
        str(tmp_path),
        "Pipeline | *.pipeline",
        values.append,
        default_name="main.pipeline",
    )
    assert service.active_count == 1
    dialog = next(iter(service._active.values()))
    assert dialog.title == "Save Pipeline"
    assert document.dispatch_key_event(_key(KeyCode.Enter))
    assert values == [str(tmp_path / "main.pipeline")]
    assert service.active_count == 0
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)
