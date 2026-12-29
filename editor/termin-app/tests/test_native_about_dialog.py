import pytest

from termin.editor_core.about_model import build_editor_about_info, build_software_renderer_warning
from termin.editor_native.about_dialog import build_native_about_dialog


def test_about_shows_active_backend_and_escapes_adapter_details(monkeypatch, open_dialog):
    monkeypatch.setenv("TERMIN_BACKEND", "vulkan<debug>")
    info = build_editor_about_info(
        backend_name="vulkan", adapter_name="llvmpipe<cpu>", adapter_driver="Mesa & LLVM", adapter_class="cpu",
    )
    dialog = open_dialog(build_native_about_dialog, info, close_action="ok")
    text = dialog.content_model.text
    assert info.version and f"Version: {info.version}" in text
    assert "TERMIN_BACKEND: vulkan<debug>" in text and "Active backend: vulkan" in text
    assert "Adapter: llvmpipe<cpu>" in text and "Driver: Mesa & LLVM" in text
    assert "Hardware class: cpu" in text

    warning = build_software_renderer_warning(info)
    assert "llvmpipe<cpu>" in warning and "Mesa & LLVM" in warning
    assert "kept Vulkan selected" in warning and "TERMIN_BACKEND" in warning


@pytest.mark.parametrize(("backend", "hardware"), [("vulkan", "integrated-gpu"), ("opengl", "cpu")])
def test_other_renderers_do_not_warn(backend, hardware):
    info = build_editor_about_info(backend_name=backend, adapter_class=hardware)
    assert build_software_renderer_warning(info) is None
