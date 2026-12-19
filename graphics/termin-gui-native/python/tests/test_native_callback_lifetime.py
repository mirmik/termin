import ctypes
import gc
import os
import subprocess
import sys

from termin import gui_native as gui
from termin.gui_native import _gui_native


class Handle(ctypes.Structure):
    _fields_ = [("index", ctypes.c_uint32), ("generation", ctypes.c_uint32)]


def _destroy_from_native_code():
    # CDLL detaches the calling thread from Python, as the C++ Player loop does.
    library = ctypes.CDLL("termin_gui_native.dll" if os.name == "nt" else _gui_native.__file__)
    destroy = library.tc_ui_document_destroy_widget
    destroy.argtypes = (Handle, Handle)
    destroy.restype = ctypes.c_bool
    events = []

    class Callback:
        def __call__(self):
            events.append("clicked")

        def __del__(self):
            events.append("released")

    document = gui.tc_ui_document_create()
    try:
        document.debug_name = "native-callback-lifetime"
        document_handle = next(
            info["handle"] for info in gui.tc_ui_document_registry_get_all_info() if info["name"] == document.debug_name
        )
        button = document.create_button("Play")
        button.connect_clicked(Callback())
        key = gui.KeyEvent()
        key.type = gui.KeyEventType.Down
        key.key = gui.KeyCode.Enter
        assert button.widget.dispatch_key_event(key) == gui.EventResult.Handled
        assert events == ["clicked"]

        assert destroy(Handle(*document_handle), Handle(button.handle.index, button.handle.generation))
        gc.collect()
        assert events == ["clicked", "released"]
    finally:
        gui.tc_ui_document_destroy(document)


def test_native_widget_teardown_releases_python_callback():
    # Keep a regression in the native destructor from taking down the entire suite.
    subprocess.run([sys.executable, __file__], check=True, timeout=30)


if __name__ == "__main__":
    _destroy_from_native_code()
