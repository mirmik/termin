import os

from termin.editor_core import shader_runtime


def test_sdk_shader_cache_uses_platform_root_unless_overridden(monkeypatch, tmp_path):
    monkeypatch.delenv("TERMIN_SDK_SHADER_CACHE_ROOT", raising=False)
    monkeypatch.setenv("LOCALAPPDATA", str(tmp_path / "LocalAppData"))
    monkeypatch.setenv("XDG_CACHE_HOME", str(tmp_path / "xdg"))
    expected = "LocalAppData/Termin/Cache/sdk-shaders" if os.name == "nt" else "xdg/termin/sdk-shaders"
    assert shader_runtime._sdk_shader_cache_root() == tmp_path / expected

    monkeypatch.setenv("TERMIN_SDK_SHADER_CACHE_ROOT", str(tmp_path / "override"))
    assert shader_runtime._sdk_shader_cache_root() == tmp_path / "override"
