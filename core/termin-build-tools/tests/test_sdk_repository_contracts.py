import re
from pathlib import Path
from unittest.mock import Mock

import pytest
from setuptools import Distribution
from setuptools.config.pyprojecttoml import apply_configuration

from termin_build import (
    artifact_manifest,
    sdk,
    sdk_product_inputs,
    sdk_runtime_metadata,
)
from termin_build.package_manifest import PackageEntry, load_manifest
from termin_build.setup_helpers import native_extensions_for_source


REPO_ROOT = Path(__file__).resolve().parents[3]


@pytest.mark.parametrize("profile", ["core", "graphics", "full"])
def test_repository_profiles_build_core_from_checkout(tmp_path, monkeypatch, profile):
    monkeypatch.setenv("TERMIN_SDK_PROFILE", profile)
    monkeypatch.setenv(sdk_product_inputs.CORE_SDK_ENV, str(tmp_path / "missing-core"))
    monkeypatch.setenv(sdk_product_inputs.CORE_BUILD_ID_ENV, "stale-build-id")

    packages = sdk_product_inputs._source_built_sdk_packages(
        REPO_ROOT,
        expected_python_abi=artifact_manifest.PythonAbiIdentity.current(),
    )
    core_paths = sdk.load_sdk_profiles(REPO_ROOT).profile("core").python_package_paths
    assert core_paths <= {package.path for package in packages}


def test_installed_core_environment_is_used_for_external_core_profile(tmp_path, monkeypatch):
    external_core = tmp_path / "external-core"
    abi = artifact_manifest.PythonAbiIdentity.current()
    loader = Mock()
    monkeypatch.setenv(sdk_product_inputs.CORE_SDK_ENV, str(external_core))
    monkeypatch.setenv(sdk_product_inputs.CORE_BUILD_ID_ENV, "build-1")
    monkeypatch.setattr(sdk_product_inputs, "load_installed_sdk_input", loader)

    result = sdk_product_inputs._installed_core_input(
        tmp_path, expected_python_abi=abi,
        packages=[PackageEntry("core/termin-base", "termin-base", (), (), source="installed-core")],
    )

    loader.assert_called_once_with(
        external_core, expected_product="core", expected_build_id="build-1", expected_python_abi=abi,
    )
    assert result is loader.return_value


def test_build_tools_package_config_excludes_generated_build_tree():
    distribution = Distribution()

    apply_configuration(distribution, REPO_ROOT / "core" / "termin-build-tools" / "pyproject.toml")

    assert distribution.packages == ["termin_build"]


def test_native_extensions_for_source_reads_manifest():
    base = next(entry for entry in load_manifest(REPO_ROOT) if entry.path == "core/termin-base")
    extensions = native_extensions_for_source(REPO_ROOT / base.path)
    assert [ext.name for ext in extensions] == [ext.extension for ext in base.native_extensions]


def test_core_and_full_bundle_the_same_runtime_packages():
    profiles = sdk.load_sdk_profiles(REPO_ROOT)

    def packages(profile):
        return set(sdk_runtime_metadata._load_runtime_lock(REPO_ROOT, profiles.profile(profile).runtime_lock))

    assert packages("core") == packages("full") == {
        "colorama", "exceptiongroup", "glfw", "iniconfig", "numpy", "packaging",
        "pluggy", "pygments", "pytest", "pyyaml", "tomli", "typing-extensions", "watchdog",
    }


def test_repo_installs_umbrella_termin_cmake_package():
    root_cmake = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    package_config = (REPO_ROOT / "cmake" / "terminConfig.cmake.in").read_text(encoding="utf-8")

    assert "cmake/terminConfig.cmake.in" in root_cmake
    assert "DESTINATION lib/cmake/termin" in root_cmake
    assert "find_dependency(termin_base CONFIG REQUIRED)" in package_config
    assert "add_library(termin::termin INTERFACE IMPORTED)" in package_config
    assert "INTERFACE_LINK_LIBRARIES tcbase::termin_base" in package_config


def test_native_test_configuration_does_not_mutate_render_product_target():
    render_cmake = (REPO_ROOT / "engine/termin-render/CMakeLists.txt").read_text(encoding="utf-8")
    test_guard = re.search(
        r"if\(\s*TERMIN_BUILD_TESTS\b[^)]*\)",
        render_cmake,
    )
    assert test_guard is not None
    test_configuration = render_cmake[test_guard.start() :]
    product_target_mutation = re.compile(
        r"(?:target_(?:compile_definitions|compile_options|include_directories|"
        r"link_libraries|precompile_headers|sources)|set_target_properties)"
        r"\(\s*termin_render(?:\s|\))"
    )

    assert product_target_mutation.search(test_configuration) is None


def test_openxr_package_declares_all_public_target_dependencies():
    root = REPO_ROOT / "platform/termin-openxr"
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    config = (root / "cmake/termin_openxrConfig.cmake.in").read_text(encoding="utf-8")

    packages = {
        target: name
        for name, target in re.findall(r"termin_require_package\(\s*(\w+)\s+([\w:]+)\s*\)", cmake)
    }
    public = re.search(r"target_link_libraries\(\s*termin_openxr\s+PUBLIC\s+([^)]+)", cmake)
    assert public
    targets = re.findall(r"\w+::\w+", public[1])
    assert targets
    exported = set(re.findall(r"find_dependency\(\s*(\w+)\s+CONFIG\s+REQUIRED\s*\)", config))
    assert {packages[target] for target in targets} <= exported
