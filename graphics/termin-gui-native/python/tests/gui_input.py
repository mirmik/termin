"""Dispatch fresh native events so modifiers and click counts cannot carry over."""

from termin.gui_native import KeyEvent, KeyEventType, PointerEvent


def key_down(document, key, *, modifiers=0):
    event = KeyEvent()
    event.type = KeyEventType.Down
    event.key = key
    event.modifiers = int(modifiers)
    return document.dispatch_key_event(event)


def pointer(document, kind, x, y, *, button=0, modifiers=0, click_count=0):
    event = PointerEvent()
    event.type = kind
    event.x, event.y = x, y
    event.button = button
    event.modifiers = int(modifiers)
    event.click_count = click_count
    return document.dispatch_pointer_event(event)
