"""Exercise the installed CMake component without creating an SDL window."""

import os
from pathlib import Path
import subprocess


def test_installed_display_exposes_window_only_when_requested(tmp_path):
    sdk = Path(os.environ["TERMIN_SDK"]).resolve()
    (tmp_path / "CMakeLists.txt").write_text(
        """\
cmake_minimum_required(VERSION 3.20)
project(display_consumer LANGUAGES CXX)
find_package(termin_display CONFIG REQUIRED)
if(TARGET termin_display::window)
    message(FATAL_ERROR "The base package imported the optional window target")
endif()

if(termin_display_HAS_SDL)
    find_package(termin_display CONFIG REQUIRED COMPONENTS window)
    if(NOT termin_display_window_FOUND OR NOT TARGET termin_display::window)
        message(FATAL_ERROR "The requested window component is missing")
    endif()
    add_executable(consumer main.cpp)
    target_link_libraries(consumer PRIVATE termin_display::window)
else()
    find_package(termin_display CONFIG QUIET COMPONENTS window)
    if(termin_display_FOUND OR TARGET termin_display::window)
        message(FATAL_ERROR "A package without SDL accepted the window component")
    endif()
endif()
""",
        encoding="utf-8",
    )
    (tmp_path / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
    subprocess.run(
        [
            "cmake", "-S", ".", "-B", "build",
            f"-DCMAKE_PREFIX_PATH={sdk}",
            f"-Dtermin_display_DIR={sdk / 'lib/cmake/termin_display'}",
            "-DCMAKE_BUILD_TYPE=Release",
        ],
        cwd=tmp_path,
        check=True,
    )
    subprocess.run(
        ["cmake", "--build", "build", "--config", "Release"],
        cwd=tmp_path,
        check=True,
    )
