import json
import shutil
import subprocess
from pathlib import Path

import pytest

from termin_build.sdk_build_support import (
    _build_environment_python,
    _sdk_build_environment_root,
)


ROOT = Path(__file__).resolve().parents[3]


def test_reconfigure_sdk_target_graph_in_place(tmp_path: Path) -> None:
    python = _build_environment_python(_sdk_build_environment_root(ROOT))
    if not shutil.which("cmake") or not python.is_file():
        pytest.skip("Requires CMake and the SDK Python build environment")

    nanobind = subprocess.check_output(
        [str(python), "-I", "-m", "nanobind", "--cmake_dir"], text=True
    ).strip()
    # Query the generated targets, including on multi-config Windows generators.
    # A legacy cache entry can still be present while correctly shadowed.
    api = tmp_path / ".cmake" / "api" / "v1"
    (api / "query").mkdir(parents=True)
    (api / "query" / "codemodel-v2").touch()

    def configure(*options: str) -> set[str]:
        result = subprocess.run(
            ["cmake", "-S", str(ROOT), "-B", str(tmp_path), *options],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
            check=False,
        )
        assert result.returncode == 0, result.stdout
        model, = (api / "reply").glob("codemodel-v2-*.json")
        config = json.loads(model.read_bytes())["configurations"][0]
        return {target["name"] for target in config["targets"]}

    editor = (
        "-DTERMIN_SDK_PROFILE=full",
        "-DTERMIN_BUILD_PYTHON=ON",
        "-DTERMIN_BUILD_EDITOR_MINIMAL=ON",
        "-DTERMIN_BUILD_LAUNCHER=ON",
        "-DTERMIN_BUILD_TESTS=ON",
        "-DTERMIN_ENABLE_SDL=ON",
        "-DCMAKE_DISABLE_FIND_PACKAGE_Python=OFF",
    )
    bindings = {"_robotics_native", "_editor_native", "termin_editor", "termin_launcher"}
    windows = {"termin_gui_native_showcase", "termin_gui_native_window_adapter", "termin_profiler"}
    examples = {"termin_visual_scene_draggable_example", "termin_gui_native_showcase"}
    initial = configure(
        *editor,
        f"-DPython_EXECUTABLE={python}",
        f"-Dnanobind_DIR={nanobind}",
        "-DTERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS=OFF",
        "-DTERMIN_ENABLE_OPENGL=OFF",
        "-DTERMIN_ENABLE_VULKAN=OFF",
        "-DTERMIN_ENABLE_WEBGL2=OFF",
    )
    assert bindings | windows | examples <= initial

    native = configure(
        "-DTERMIN_BUILD_PYTHON=OFF",
        "-DTERMIN_BUILD_EDITOR_MINIMAL=OFF",
        "-DTERMIN_BUILD_LAUNCHER=OFF",
        "-DTERMIN_BUILD_TESTS=OFF",
        "-DTERMIN_ENABLE_SDL=OFF",
        "-DCMAKE_DISABLE_FIND_PACKAGE_Python=ON",
        # Simulate stale package options in a reused build directory.
        "-DTERMIN_GUI_NATIVE_BUILD_WINDOW_INTEGRATION:BOOL=ON",
        "-DTGFX2_ENABLE_OPENGL:BOOL=ON",
        "-DTGFX2_ENABLE_VULKAN:BOOL=ON",
        "-DTGFX2_ENABLE_WEBGL2:BOOL=ON",
    )
    assert {"termin_robotics", "termin_profiler_cli"} <= native
    assert not (bindings | windows) & native
    cache = (tmp_path / "CMakeCache.txt").read_text(encoding="utf-8").splitlines()
    for backend in ("OPENGL", "VULKAN", "WEBGL2"):
        assert f"TGFX2_ENABLE_{backend}:BOOL=OFF" in cache

    graphics = configure("-DTERMIN_SDK_PROFILE=graphics", "-DTERMIN_ENABLE_SDL=ON")
    assert "termin_gui_native_window_adapter" in graphics
    assert not examples & graphics

    restored = configure(*editor)
    assert bindings | windows | examples <= restored
