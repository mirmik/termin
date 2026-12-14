from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess

import pytest


REPO_ROOT = Path(__file__).resolve().parents[3]
IGNORED_DIRECTORIES = {
    ".git",
    ".pytest_cache",
    "__pycache__",
    "_site",
    "build",
    "sdk",
    "sdk-core",
    "sdk-graphics",
    "termin-thirdparty",
}


def _repository_files(
    suffixes: set[str],
    names: set[str] | None = None,
) -> list[Path]:
    exact_names = names or set()
    files: list[Path] = []
    for directory, child_directories, filenames in os.walk(REPO_ROOT):
        child_directories[:] = [
            name for name in child_directories
            if name not in IGNORED_DIRECTORIES and not name.startswith(".termin-docs-build-")
        ]
        root = Path(directory)
        files.extend(
            root / filename
            for filename in filenames
            if Path(filename).suffix in suffixes or filename in exact_names
        )
    return files


def _balanced_calls(source: str, function_name: str) -> list[str]:
    calls: list[str] = []
    start_pattern = re.compile(rf"\b{re.escape(function_name)}\s*\(")
    for match in start_pattern.finditer(source):
        depth = 1
        cursor = match.end()
        while cursor < len(source) and depth:
            character = source[cursor]
            if character == "(":
                depth += 1
            elif character == ")":
                depth -= 1
            cursor += 1
        if depth:
            raise AssertionError(f"unterminated {function_name} call")
        calls.append(source[match.end() : cursor - 1])
    return calls


def test_every_nanobind_entry_point_uses_the_canonical_shared_profile() -> None:
    entry_points: dict[str, Path] = {}
    embedded_modules: dict[str, Path] = {}
    for path in _repository_files({".cc", ".cpp", ".cxx", ".h", ".hpp"}):
        source = path.read_text(encoding="utf-8", errors="replace")
        for name in re.findall(
            r"\bNB_MODULE\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)",
            source,
        ):
            assert name not in entry_points, f"duplicate NB_MODULE {name}"
            entry_points[name] = path
        for arguments in _balanced_calls(source, "PyImport_AppendInittab"):
            registration = re.fullmatch(
                r'\s*"([A-Za-z_][A-Za-z0-9_]*)"\s*,\s*&?PyInit_([A-Za-z_][A-Za-z0-9_]*)\s*',
                arguments,
            )
            if registration is None:
                continue
            name, initializer = registration.groups()
            assert name == initializer, f"{path}: embedded module {name} uses PyInit_{initializer}"
            assert name not in embedded_modules, f"duplicate embedded module registration {name}"
            embedded_modules[name] = path

    module_targets: dict[str, Path] = {}
    for path in _repository_files({".cmake"}, {"CMakeLists.txt"}):
        source = path.read_text(encoding="utf-8", errors="replace")
        for arguments in _balanced_calls(source, "nanobind_add_module"):
            fields = arguments.split()
            if (
                not fields
                or fields[0] == "name"
                or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", fields[0])
            ):
                continue
            name = fields[0]
            assert name not in module_targets, f"duplicate nanobind target {name}"
            assert "NB_SHARED" in fields, f"{path}: {name} bypasses NB_SHARED"
            assert "NB_STATIC" not in fields, f"{path}: {name} requests NB_STATIC"
            module_targets[name] = path

    assert entry_points
    declared_modules = module_targets.keys() | embedded_modules.keys()
    assert entry_points.keys() == declared_modules, (
        f"entry points without canonical targets or embedded registrations: "
        f"{sorted(entry_points.keys() - declared_modules)}; "
        f"targets or embedded registrations without entry points: "
        f"{sorted(declared_modules - entry_points.keys())}"
    )


@pytest.mark.parametrize("registration,expected_error", [
    ('PyImport_AppendInittab("_embedded", PyInit__embedded);', None),
    ("", "without canonical targets or embedded registrations"),
    ('PyImport_AppendInittab("_embedded", PyInit__other);', "uses PyInit__other"),
    ('PyImport_AppendInittab("_other", PyInit__other);', "without canonical targets or embedded registrations"),
])
def test_embedded_entrypoint_requires_explicit_matching_registration(
    tmp_path: Path, monkeypatch, registration: str, expected_error: str | None
) -> None:
    monkeypatch.setitem(globals(), "REPO_ROOT", tmp_path)
    graphics = tmp_path / "graphics" / "probe"
    graphics.mkdir(parents=True)
    (graphics / "probe.cpp").write_text(
        "NB_MODULE(_extension, module) {}\nNB_MODULE(_embedded, module) {}\n"
        + registration + "\n", encoding="utf-8",
    )
    (graphics / "CMakeLists.txt").write_text(
        "nanobind_add_module(_extension NB_SHARED probe.cpp)\n", encoding="utf-8"
    )
    for generated in ("sdk", "sdk-core", "sdk-graphics", "_site", ".termin-docs-build-fixture"):
        directory = tmp_path / generated
        directory.mkdir()
        (directory / "generated.cpp").write_text("NB_MODULE(_ignored, module) {}\n")
    if expected_error:
        with pytest.raises(AssertionError, match=expected_error):
            test_every_nanobind_entry_point_uses_the_canonical_shared_profile()
    else:
        test_every_nanobind_entry_point_uses_the_canonical_shared_profile()


def test_cmake_consumers_do_not_link_bare_nanobind_runtime() -> None:
    bypasses = []
    for path in _repository_files({".cmake"}, {"CMakeLists.txt"}):
        if path.is_relative_to(REPO_ROOT / "core" / "termin-nanobind-sdk" / "cmake"):
            continue
        source = path.read_text(encoding="utf-8", errors="replace")
        if re.search(r"(?m)^\s+nanobind\s*$", source):
            bypasses.append(path.relative_to(REPO_ROOT).as_posix())
    assert not bypasses, f"bare nanobind runtime links bypass the SDK profile: {bypasses}"


@pytest.mark.parametrize(
    ("free_threaded", "expects_definition"),
    (("0", False), ("1", True)),
)
def test_profile_derives_module_contract_from_runtime_abi(
    tmp_path: Path,
    free_threaded: str,
    expects_definition: bool,
) -> None:
    cmake = shutil.which("cmake")
    if cmake is None:
        pytest.skip("cmake is unavailable")

    source_dir = tmp_path / "source"
    build_dir = tmp_path / "build"
    source_dir.mkdir()
    (source_dir / "probe.cpp").write_text("int probe = 0;\n", encoding="utf-8")
    profile_path = REPO_ROOT / "core/termin-nanobind-sdk/cmake/TerminNanobindProfile.cmake"
    (source_dir / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.16)\n"
        "project(termin_nanobind_profile_unit LANGUAGES CXX)\n"
        "add_library(Python::Module INTERFACE IMPORTED)\n"
        "add_library(abi_runtime INTERFACE)\n"
        "set_target_properties(abi_runtime PROPERTIES "
        f"TERMIN_NANOBIND_FREE_THREADED {free_threaded})\n"
        "set(TERMIN_NANOBIND_RUNTIME_TARGET abi_runtime)\n"
        "function(nanobind_compile_options target_name)\nendfunction()\n"
        "function(nanobind_link_options target_name)\nendfunction()\n"
        "function(nanobind_extension target_name)\nendfunction()\n"
        "function(nanobind_disable_stack_protector target_name)\nendfunction()\n"
        "function(nanobind_opt_size target_name)\nendfunction()\n"
        "function(nanobind_strip target_name)\nendfunction()\n"
        "function(nanobind_lto target_name)\nendfunction()\n"
        "function(nanobind_set_visibility target_name)\nendfunction()\n"
        f'include("{profile_path.as_posix()}")\n'
        "nanobind_add_module(_probe NB_SHARED probe.cpp)\n"
        "get_target_property(profile_links _probe LINK_LIBRARIES)\n"
        "get_target_property(profile_definitions _probe COMPILE_DEFINITIONS)\n"
        "get_target_property(profile_abi _probe TERMIN_NANOBIND_FREE_THREADED)\n"
        'file(WRITE "${CMAKE_BINARY_DIR}/profile.txt" '
        '"${profile_links}\\n${profile_definitions}\\n${profile_abi}\\n")\n',
        encoding="utf-8",
    )

    result = subprocess.run(
        [cmake, "-S", str(source_dir), "-B", str(build_dir)],
        check=False,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    assert result.returncode == 0, result.stdout
    links, definitions, profile_abi = (build_dir / "profile.txt").read_text(
        encoding="utf-8"
    ).splitlines()
    assert "Python::Module" in links
    assert "abi_runtime" in links
    assert ("NB_FREE_THREADED" in definitions) is expects_definition
    assert profile_abi == free_threaded


def test_installed_cmake_package_applies_interpreter_abi_profile(
    tmp_path: Path,
) -> None:
    cmake = shutil.which("cmake")
    if cmake is None:
        pytest.skip("cmake is unavailable")
    sdk_root = Path(os.environ["TERMIN_SDK"])
    build_python_candidates = (
        REPO_ROOT / "build/python-runtime/build-env/bin/python",
        REPO_ROOT / "build/python-runtime/build-env/Scripts/python.exe",
    )
    build_python = next(
        (path for path in build_python_candidates if path.is_file()),
        None,
    )
    if build_python is None:
        pytest.skip("pinned SDK Python build environment is unavailable")
    python_development_hints: list[str] = []
    if os.name == "nt":
        base_prefix_result = subprocess.run(
            [
                str(build_python),
                "-c",
                (
                    "import sys, sysconfig; "
                    "print(sys.base_prefix); "
                    "print(sysconfig.get_config_var('LDLIBRARY'))"
                ),
            ],
            check=True,
            text=True,
            stdout=subprocess.PIPE,
        )
        python_home_text, runtime_library_name = (
            base_prefix_result.stdout.splitlines()
        )
        python_home = Path(python_home_text)
        import_library = python_home / "libs" / Path(runtime_library_name).with_suffix(
            ".lib"
        )
        assert import_library.is_file(), f"Python import library is missing: {import_library}"
        python_development_hints = [
            f"-DPython_INCLUDE_DIR={python_home / 'Include'}",
            f"-DPython_LIBRARY={import_library}",
        ]
    source_dir = tmp_path / "source"
    build_dir = tmp_path / "build"
    source_dir.mkdir()
    (source_dir / "probe.cpp").write_text(
        "#include <nanobind/nanobind.h>\n"
        "NB_MODULE(_profile_probe, module) { (void) module; }\n",
        encoding="utf-8",
    )
    (source_dir / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.16)\n"
        "project(termin_nanobind_profile_probe LANGUAGES CXX)\n"
        "find_package(Python COMPONENTS Interpreter Development REQUIRED)\n"
        "find_package(nanobind CONFIG REQUIRED)\n"
        "nanobind_add_module(_profile_probe NB_SHARED probe.cpp)\n"
        "get_target_property(profile_links _profile_probe LINK_LIBRARIES)\n"
        "get_target_property(profile_definitions _profile_probe COMPILE_DEFINITIONS)\n"
        'file(WRITE "${CMAKE_BINARY_DIR}/profile.txt" '
        '"${profile_links}\\n${profile_definitions}\\n")\n',
        encoding="utf-8",
    )

    result = subprocess.run(
        [
            cmake,
            "-S",
            str(source_dir),
            "-B",
            str(build_dir),
            f"-DCMAKE_PREFIX_PATH={sdk_root}",
            f"-DPython_EXECUTABLE={build_python}",
            *python_development_hints,
        ],
        check=False,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    assert result.returncode == 0, result.stdout
    build_result = subprocess.run(
        [cmake, "--build", str(build_dir), "--config", "Release"],
        check=False,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    assert build_result.returncode == 0, build_result.stdout
    profile = (build_dir / "profile.txt").read_text(encoding="utf-8")
    assert "nanobind::nanobind-ft" in profile
    assert "Python::Module" in profile
    assert "NB_FREE_THREADED" in profile


def test_installed_runtime_target_does_not_require_python_development(
    tmp_path: Path,
) -> None:
    cmake = shutil.which("cmake")
    if cmake is None:
        pytest.skip("cmake is unavailable")
    sdk_root = Path(os.environ["TERMIN_SDK"])
    source_dir = tmp_path / "source"
    build_dir = tmp_path / "build"
    source_dir.mkdir()
    (source_dir / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.16)\n"
        "project(termin_nanobind_runtime_probe LANGUAGES CXX)\n"
        "find_package(nanobind CONFIG REQUIRED)\n"
        "if(NOT TARGET nanobind::nanobind-ft)\n"
        '  message(FATAL_ERROR "canonical runtime target is missing")\n'
        "endif()\n"
        "if(COMMAND nanobind_add_module)\n"
        '  message(FATAL_ERROR "binding helpers require an explicit Python package")\n'
        "endif()\n",
        encoding="utf-8",
    )

    result = subprocess.run(
        [
            cmake,
            "-S",
            str(source_dir),
            "-B",
            str(build_dir),
            f"-DCMAKE_PREFIX_PATH={sdk_root}",
        ],
        check=False,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    assert result.returncode == 0, result.stdout
