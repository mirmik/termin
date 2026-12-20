# termin.input - input handling
from termin_nanobind.runtime import preload_sdk_libs

preload_sdk_libs("termin_input")

from termin.input._input_native import (
    INPUT_SOURCE_EDITOR,
    INPUT_SOURCE_RUNTIME,
    XrHand,
    XrInput,
    XrRigInputState,
    xr_hand_from_string,
    xr_hand_to_string,
)
from termin.input.input_component import InputComponent

_DISPLAY_EVENT_EXPORTS = {
    "InputFocusEvent",
    "KeyEvent",
    "MouseButtonEvent",
    "MouseMoveEvent",
    "PointerEvent",
    "ScrollEvent",
    "TextEvent",
}


def __getattr__(name: str):
    if name in _DISPLAY_EVENT_EXPORTS:
        from termin.display import _display_native

        value = _display_native.__dict__[name]
        globals()[name] = value
        return value
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


__all__ = [
    "InputComponent",
    "InputFocusEvent",
    "INPUT_SOURCE_EDITOR",
    "INPUT_SOURCE_RUNTIME",
    "KeyEvent",
    "MouseButtonEvent",
    "MouseMoveEvent",
    "PointerEvent",
    "ScrollEvent",
    "TextEvent",
    "XrHand",
    "XrInput",
    "XrRigInputState",
    "xr_hand_from_string",
    "xr_hand_to_string",
]
