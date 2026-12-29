from __future__ import annotations

import json
import subprocess
from dataclasses import replace
from pathlib import Path

import pytest

from termin_build import repository_control
from termin_build.sdk_test_context import load_configured_test_python_bindings


REPO = Path(__file__).resolve().parents[3]
NATIVE = {"inspect_test", "engine_test"}
PYTHON = {"inspect_python", "engine_python"}


@pytest.fixture(scope="module")
def catalog():
    original = repository_control.load_catalog(REPO)
    suites = tuple(
        suite for suite in original.suites
        if suite.executor == "ctest" and suite.module in {"termin-inspect", "termin-engine"}
    )
    assert len(suites) == 2
    return replace(original, suites=suites)


@pytest.fixture(scope="module")
def graphs(tmp_path_factory, catalog):
    source = tmp_path_factory.mktemp("ctest")
    (source / "probe.cpp").touch()
    (source / "inspect").mkdir()
    (source / "inspect/CMakeLists.txt").write_text(
        """probe(inspect_test)
if(TERMIN_BUILD_PYTHON)
    probe(inspect_python python-bindings)
endif()
termin_label_tests_in_directory(termin-inspect)
""", encoding="utf-8",
    )
    (source / "CMakeLists.txt").write_text(
        """cmake_minimum_required(VERSION 3.19)
project(test_metadata LANGUAGES CXX)
enable_testing()
include("${TEST_METADATA}")
set(TGFX2_ENABLE_VULKAN OFF)

function(probe name)
    add_executable(${name} "${CMAKE_SOURCE_DIR}/probe.cpp")
    add_test(NAME ${name} COMMAND ${name})
    foreach(capability IN LISTS ARGN)
        termin_add_test_labels(${name} "termin:capability:${capability}")
    endforeach()
endfunction()

add_subdirectory(inspect)
add_library(support MODULE probe.cpp)
probe(engine_test)
probe(window_test window)
probe(vulkan_test vulkan)
if(TERMIN_BUILD_PYTHON)
    probe(engine_python python-bindings)
    probe(python_window python-bindings window)
endif()
termin_label_tests_in_directory(termin-engine)

set(manifest "${CMAKE_BINARY_DIR}/ctest-build-aggregates.txt")
file(WRITE "${manifest}" "schema=1\\n")
foreach(suffix IN ITEMS "" "_with_window")
    string(TOUPPER "${suffix}" upper)
    get_property(targets GLOBAL PROPERTY TERMIN_NATIVE_TEST_TARGETS${upper})
    foreach(target IN LISTS targets)
        file(APPEND "${manifest}" "termin_native_tests${suffix}\\t${target}\\n")
    endforeach()
endforeach()
""", encoding="utf-8",
    )
    configured = {}
    for enabled in (False, True):
        build = source / ("with-python" if enabled else "native")
        query = build / ".cmake/api/v1/query"
        query.mkdir(parents=True)
        (query / "codemodel-v2").touch()
        subprocess.run([
            "cmake", "-S", str(source), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
            f"-DTEST_METADATA={(REPO / 'cmake/TerminTestMetadata.cmake').as_posix()}",
            f"-DTERMIN_BUILD_PYTHON:BOOL={'ON' if enabled else 'OFF'}",
        ], check=True)
        assert load_configured_test_python_bindings(build) is enabled
        payload = repository_control._discover_ctest(build, "Release")
        assert repository_control.validate_ctest_inventory(catalog, payload) == []
        configured[enabled] = build, payload
    return configured


@pytest.mark.parametrize("python_enabled", [False, True], ids=["native", "with-python"])
@pytest.mark.parametrize("window_enabled", [False, True], ids=["headless", "with-window"])
def test_configured_python_tests_participate_in_selection_aggregate_and_report(
    tmp_path: Path, catalog, graphs, monkeypatch, python_enabled: bool, window_enabled: bool
) -> None:
    build, payload = graphs[python_enabled]
    capabilities = ["host"]
    expected = NATIVE.copy()
    if python_enabled:
        capabilities.append("python-bindings")
        expected.update(PYTHON)
    if window_enabled:
        capabilities.append("window")
        expected.add("window_test")
        if python_enabled:
            expected.add("python_window")

    selection = repository_control.build_ctest_execution_plan(
        catalog, payload, "pr", "linux", capabilities, "full"
    )
    assert {entry["name"] for entry in selection["selected"]} == expected
    assert "vulkan_test" in {entry["name"] for entry in selection["skipped"]}
    assert repository_control.resolve_ctest_build_aggregate(
        build, payload, selection, "Release"
    ) == ("termin_native_tests_with_window" if window_enabled else "termin_native_tests")

    selection_path = tmp_path / "selection.json"
    junit = tmp_path / "ctest.xml"
    output = tmp_path / "execution.json"
    selection_path.write_text(json.dumps(selection), encoding="utf-8")
    junit.write_text(
        "<testsuites><testsuite>"
        + "".join(f'<testcase name="{name}" />' for name in sorted(expected))
        + "</testsuite></testsuites>", encoding="utf-8",
    )
    monkeypatch.setattr(repository_control, "_load_valid_catalog", lambda _root: catalog)
    assert repository_control._cmd_report_ctest(tmp_path, selection_path, junit, output) == 0
    report = json.loads(output.read_text(encoding="utf-8"))
    assert report["failed"] == []
    assert {suite["id"] for suite in report["executed"]} == {suite.id for suite in catalog.suites}
    assert {entry["name"] for entry in report["details"]["registrations"]["executed"]} == expected
    assert report["sdk_profile"] == "full"


def test_omitting_configured_python_capability_cannot_match_native_aggregate(catalog, graphs) -> None:
    build, payload = graphs[True]
    selection = repository_control.build_ctest_execution_plan(
        catalog, payload, "pr", "linux", ["host"], "full"
    )
    skipped = {entry["name"]: entry["reason"] for entry in selection["skipped"]}
    for name in PYTHON:
        assert skipped[name] == "missing capabilities: python-bindings"
    with pytest.raises(repository_control.ManifestError, match="exactly matches"):
        repository_control.resolve_ctest_build_aggregate(build, payload, selection, "Release")


def test_python_native_source_inventory_requires_sources_only_when_configured(tmp_path: Path, catalog) -> None:
    compiled = []
    for suite in catalog.suites:
        source = tmp_path / suite.roots[0] / "test_native.cpp"
        source.parent.mkdir(parents=True, exist_ok=True)
        source.touch()
        compiled.append({"file": str(source)})
    python_sources = (
        "core/termin-inspect/tests/test_python_inspect.cpp",
        "engine/termin-engine/tests/test_python_world_controller.cpp",
    )
    for relative in python_sources:
        (tmp_path / relative).touch()

    def errors(*capabilities):
        return repository_control.validate_native_compile_inventory(
            tmp_path, catalog, compiled, "pr", capabilities, "full"
        )

    assert errors("host") == []
    missing = errors("host", "python-bindings")
    assert len(missing) == len(python_sources)
    assert all(any(relative in error for error in missing) for relative in python_sources)
    compiled.extend({"file": str(tmp_path / relative)} for relative in python_sources)
    assert errors("host", "python-bindings") == []
