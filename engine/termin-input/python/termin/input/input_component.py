from termin.scene import PythonComponent
from termin.input._input_native import (
    INPUT_SOURCE_EDITOR,
    INPUT_SOURCE_RUNTIME,
    get_input_source_mask,
    get_input_priority,
    install_input_vtable,
    input_capability_id,
    set_input_source_mask,
    set_input_priority,
)


class InputComponent(PythonComponent):
    """Component capable of handling input events."""

    component_category = "Input"
    is_input_handler: bool = True
    default_input_priority: int = 0
    default_input_source_mask: int = INPUT_SOURCE_RUNTIME

    def __init__(
        self,
        enabled: bool = True,
        active_in_editor: bool = False,
        input_source_mask: int | None = None,
    ):
        super().__init__(enabled=enabled)
        self.active_in_editor = active_in_editor
        install_input_vtable(self._tc.c_ptr_int())
        self.input_priority = type(self).default_input_priority
        if input_source_mask is None:
            self.input_source_mask = type(self).default_input_source_mask
        else:
            self.input_source_mask = input_source_mask

    def __init_subclass__(cls, **kwargs):
        cls.component_capabilities = tuple(
            dict.fromkeys((*cls.component_capabilities, input_capability_id()))
        )
        super().__init_subclass__(**kwargs)

    @property
    def input_priority(self) -> int:
        return get_input_priority(self._tc.c_ptr_int())

    @input_priority.setter
    def input_priority(self, value: int):
        set_input_priority(self._tc.c_ptr_int(), int(value))

    @property
    def input_source_mask(self) -> int:
        return get_input_source_mask(self._tc.c_ptr_int())

    @input_source_mask.setter
    def input_source_mask(self, value: int):
        set_input_source_mask(self._tc.c_ptr_int(), int(value))

    def on_mouse_button(self, event):
        pass

    def on_pointer(self, event):
        pass

    def on_mouse_move(self, event):
        pass

    def on_scroll(self, event):
        pass

    def on_key(self, event):
        pass

    def on_text(self, event):
        """Receive committed Unicode text. Set event.handled to consume it."""

    def on_focus_lost(self, event):
        """Release held input for event.viewport. All eligible handlers are notified."""


__all__ = ["INPUT_SOURCE_EDITOR", "INPUT_SOURCE_RUNTIME", "InputComponent"]
