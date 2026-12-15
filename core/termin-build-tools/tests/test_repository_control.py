from __future__ import annotations

import json
import os
import signal
import threading
import time
from io import StringIO
from pathlib import Path

import pytest

from termin_build import process_smoke, pytest_orchestration, repository_control
from termin_build.managed_process import ManagedProcessCleanupError, process_group_exists


PROCESS_TREE_FIXTURE = (
    Path(__file__).with_name("fixtures") / "process_tree_fixture.py"
)
PROCESS_TIMEOUT_FIXTURE = (
    Path(__file__).with_name("fixtures") / "process_timeout_fixture.py"
)


def _write_json(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")


def _repository(tmp_path: Path) -> Path:
    package = tmp_path / "alpha"
    package.mkdir()
    (package / "pyproject.toml").write_text("[project]\nname='alpha'\n", encoding="utf-8")
    tests = package / "tests"
    tests.mkdir()

    _write_json(
        tmp_path / "build-system" / "packages.json",
        {
            "schema": 1,
            "packages": [{"path": "alpha", "distribution": "alpha-dist"}],
        },
    )
    _write_json(
        tmp_path / "build-system" / "modules.json",
        {
            "schema": 1,
            "python_package_manifest": "build-system/packages.json",
            "modules": [],
        },
    )
    _write_json(
        tmp_path / "build-system" / "test-suites.json",
        {
            "schema": 1,
            "python_test_inventory": {
                "patterns": ["test_*.py", "*_test.py"],
                "exclude_roots": ["build", "termin-app/install"],
                "exclude_directory_names": ["__pycache__"],
            },
            "native_test_inventory": {
                "patterns": ["test_*", "tests_*", "*_test.*"],
                "extensions": [".c", ".cc", ".cpp", ".cxx"],
                "exclude_roots": ["build", "termin-app/install"],
                "exclude_directory_names": ["__pycache__"],
            },
            "suite_defaults": {
                "pytest": {
                    "profiles": ["pr"],
                    "platforms": ["linux"],
                }
            },
            "profiles": [
                {
                    "id": "pr",
                    "description": "PR tests",
                    "pytest_mark_expression": "not full",
                }
            ],
            "suites": [
                {
                    "id": "alpha-python",
                    "module": "alpha",
                    "executor": "pytest",
                    "roots": ["alpha/tests"],
                }
            ],
        },
    )
    _write_json(
        tmp_path / "build-system" / "docs-publication.json",
        {
            "schema": 1,
            "inventory": {
                "exclude_roots": ["build"],
                "exclude_directory_names": [".git", "__pycache__"],
            },
            "public_sites": [],
            "internal_roots": [],
        },
    )
    _write_json(
        tmp_path / "build-system" / "repository-policies.json",
        {
            "schema": 1,
            "source_size": {
                "threshold": 2000,
                "extensions": [".py", ".cpp"],
                "exclude_roots": ["build", "termin-app/install"],
            },
        },
    )
    return tmp_path


def _add_process_smoke_suite(
    repo: Path,
    *,
    profile: str,
    platform: str,
    root: str,
    capability: str,
) -> Path:
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["profiles"].append({"id": profile, "description": "Process smoke"})
    data["suite_defaults"]["process-smoke"] = {
        "profiles": [profile],
        "platforms": [platform],
        "required_capabilities": [capability],
    }
    data["suites"].append(
        {
            "id": "alpha-process-smoke",
            "module": "alpha",
            "executor": "process-smoke",
            "roots": [root],
            "reason": "Exercises the process boundary.",
        }
    )
    _write_json(manifest, data)
    command = repo / root
    command.parent.mkdir(parents=True, exist_ok=True)
    command.write_text("exit 0\n", encoding="utf-8")
    command.chmod(0o755)
    return command


def _add_ctest_suite(repo: Path) -> None:
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suite_defaults"]["ctest"] = {
        "profiles": ["pr"],
        "platforms": ["linux"],
    }
    data["suites"].append(
        {
            "id": "alpha-native",
            "module": "alpha",
            "executor": "ctest",
            "roots": ["alpha/tests"],
        }
    )
    _write_json(manifest, data)


def _add_pytest_suite(repo: Path, suite_id: str, root: str) -> None:
    suite_root = repo / root
    suite_root.mkdir(parents=True)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suites"].append(
        {
            "id": suite_id,
            "module": "alpha",
            "executor": "pytest",
            "roots": [root],
        }
    )
    _write_json(manifest, data)


def test_catalog_joins_python_packages_to_test_suites(tmp_path: Path) -> None:
    repo = _repository(tmp_path)

    catalog = repository_control.load_catalog(repo)

    assert catalog.modules == (
        repository_control.ModuleEntry(
            id="alpha",
            path="alpha",
            kinds=("python",),
            python_distribution="alpha-dist",
        ),
    )
    assert catalog.documentation.sites == ()
    assert catalog.profiles[0].pytest_mark_expression == "not full"
    assert repository_control.validate_catalog(repo, catalog) == []
    assert "required_capabilities" not in repository_control.build_plan(
        catalog, "pr", "linux"
    )["suites"][0]


@pytest.mark.parametrize("field", ["environment", "capabilities"])
@pytest.mark.parametrize("location", ["defaults", "suite"])
def test_catalog_rejects_removed_suite_planning_fields(
    tmp_path: Path, field: str, location: str
) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    target = (
        data["suite_defaults"]["pytest"]
        if location == "defaults"
        else data["suites"][0]
    )
    target[field] = [] if field == "capabilities" else "legacy-environment"
    _write_json(manifest, data)

    with pytest.raises(
        repository_control.ManifestError,
        match=rf"unknown field: {field}",
    ):
        repository_control.load_catalog(repo)


def test_catalog_rejects_unknown_module_and_profile(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suites"][0]["module"] = "missing"
    data["suites"][0]["profiles"] = ["nightly"]
    _write_json(manifest, data)

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert "alpha-python: unknown module: missing" in errors
    assert "alpha-python: unknown profile: nightly" in errors


def test_catalog_rejects_duplicate_module_identity(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.MODULE_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["modules"] = [
        {"id": "alpha", "path": "other-alpha", "kinds": ["cmake"]}
    ]
    (repo / "other-alpha").mkdir()
    _write_json(manifest, data)

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == ["duplicate module id: alpha"]


def test_catalog_rejects_paths_outside_repository(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suites"][0]["roots"] = ["../external-tests"]
    _write_json(manifest, data)

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == [
        "alpha-python: test root must be repository-relative: ../external-tests"
    ]


def test_catalog_rejects_orphan_python_test(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    orphan = repo / "unowned" / "tests" / "test_orphan.py"
    orphan.parent.mkdir(parents=True)
    orphan.write_text("def test_orphan(): pass\n", encoding="utf-8")

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == ["orphan Python test: unowned/tests/test_orphan.py"]


def test_catalog_rejects_orphan_documentation_root(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    docs = repo / "alpha" / "docs"
    docs.mkdir()
    (docs / "index.md").write_text("# Alpha\n", encoding="utf-8")

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == ["orphan documentation root: alpha/docs"]


def test_docs_plan_uses_module_identity_and_publication_path(
    tmp_path: Path, capsys
) -> None:
    repo = _repository(tmp_path)
    docs = repo / "alpha" / "docs"
    docs.mkdir()
    (docs / "index.md").write_text("# Alpha\n", encoding="utf-8")
    config = repo / "alpha" / "mkdocs.yml"
    config.write_text("site_name: Alpha\n", encoding="utf-8")
    manifest = repo / repository_control.DOCS_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["public_sites"] = [
        {
            "module": "alpha",
            "root": "alpha/docs",
            "config": "alpha/mkdocs.yml",
            "site_path": "alpha",
        }
    ]
    _write_json(manifest, data)

    result = repository_control._cmd_docs_plan(repo, json_output=False)

    assert result == 0
    assert capsys.readouterr().out == "alpha\talpha/mkdocs.yml\talpha\n"


def test_catalog_rejects_multiple_python_test_owners(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    test_file = repo / "alpha" / "tests" / "test_alpha.py"
    test_file.write_text("def test_alpha(): pass\n", encoding="utf-8")
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suites"].append(
        {
            "id": "alpha-specific",
            "module": "alpha",
            "executor": "pytest",
            "roots": ["alpha/tests/test_alpha.py"],
        }
    )
    _write_json(manifest, data)

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == [
        "Python test has multiple suite owners: alpha/tests/test_alpha.py: "
        "alpha-python, alpha-specific"
    ]


def test_test_discovery_ignores_generated_build_and_install_trees(
    tmp_path: Path,
) -> None:
    repo = _repository(tmp_path)
    ignored_python_tests = (
        repo / "build" / "tests" / "test_generated.py",
        repo
        / "termin-app"
        / "install"
        / "lib"
        / "python3.10"
        / "site-packages"
        / "numpy"
        / "tests"
        / "test_generated.py",
    )
    for ignored in ignored_python_tests:
        ignored.parent.mkdir(parents=True, exist_ok=True)
        ignored.write_text("def test_generated(): pass\n", encoding="utf-8")
    ignored_native = repo / "termin-app" / "install" / "tests" / "test_generated.cpp"
    ignored_native.parent.mkdir(parents=True)
    ignored_native.write_text("int main() { return 0; }\n", encoding="utf-8")

    catalog = repository_control.load_catalog(repo)

    assert repository_control.discover_python_tests(
        repo, catalog.python_test_inventory
    ) == ()
    assert repository_control.discover_native_tests(
        repo, catalog.native_test_inventory
    ) == ()


@pytest.mark.parametrize("sdk_prefix", ["sdk", "sdk-core", "sdk-graphics"])
def test_test_discovery_ignores_stale_sdk_product_trees(
    tmp_path: Path, sdk_prefix: str
) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    production = json.loads(
        (Path(__file__).resolve().parents[3] / repository_control.TEST_MANIFEST)
        .read_text(encoding="utf-8")
    )
    for inventory in ("python_test_inventory", "native_test_inventory"):
        data[inventory]["exclude_roots"] = production[inventory]["exclude_roots"]
    _write_json(manifest, data)

    dependency_tests = (
        repo / sdk_prefix / "lib" / "python3.14t" / "site-packages"
        / "dependency" / "tests"
    )
    dependency_tests.mkdir(parents=True)
    (dependency_tests / "test_dependency.py").write_text(
        "def test_dependency(): pass\n", encoding="utf-8"
    )
    (dependency_tests / "test_dependency.cpp").write_text(
        "int main() { return 0; }\n", encoding="utf-8"
    )
    owned = repo / "alpha" / "tests"
    (owned / "test_owned.py").write_text(
        "def test_owned(): pass\n", encoding="utf-8"
    )
    (owned / "test_owned.cpp").write_text(
        "int main() { return 0; }\n", encoding="utf-8"
    )

    catalog = repository_control.load_catalog(repo)
    assert repository_control.discover_python_tests(
        repo, catalog.python_test_inventory
    ) == ("alpha/tests/test_owned.py",)
    assert repository_control.discover_native_tests(
        repo, catalog.native_test_inventory
    ) == ("alpha/tests/test_owned.cpp",)
    assert repository_control.validate_catalog(repo, catalog) == [
        "orphan native test: alpha/tests/test_owned.cpp"
    ]


def test_catalog_rejects_orphan_native_test(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    source = repo / "alpha" / "tests" / "test_native.cpp"
    source.write_text("int main() { return 0; }\n", encoding="utf-8")

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == ["orphan native test: alpha/tests/test_native.cpp"]


def test_ctest_inventory_requires_standard_labels_and_registered_module(
    tmp_path: Path,
) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suite_defaults"]["ctest"] = {
        "profiles": ["pr"],
        "platforms": ["linux"],
    }
    data["suites"].append(
        {
            "id": "alpha-native",
            "module": "alpha",
            "executor": "ctest",
            "roots": ["alpha/tests"],
        }
    )
    _write_json(manifest, data)
    catalog = repository_control.load_catalog(repo)

    errors = repository_control.validate_ctest_inventory(
        catalog,
        {"tests": [{"name": "alpha_test", "properties": []}]},
    )

    assert errors == [
        "CTest test alpha_test: expected one termin:module label",
        "CTest test alpha_test: expected one termin:tier label",
        "CTest test alpha_test: missing termin:capability label",
        "CTest test alpha_test: expected one termin:build-target label",
        "alpha-native: no configured CTest registration for module alpha",
    ]


def test_ctest_prepare_run_validates_and_selects_one_snapshot(tmp_path, monkeypatch, capsys):
    repo = _repository(tmp_path)
    _add_ctest_suite(repo)
    build = repo / "build"
    build.mkdir()
    (build / "CMakeCache.txt").write_text("TERMIN_SDK_PROFILE:STRING=full\n")
    _write_json(build / "compile_commands.json", [])
    selection = build / "selection.json"
    labels = ["termin:module:alpha", "termin:tier:automatic", "termin:capability:host",
              "termin:build-target:alpha_test"]
    payload = {"tests": [{"name": "alpha.test", "properties": [{"name": "LABELS", "value": labels}]}]}
    calls = []

    def discover(directory, config):
        calls.append((directory, config))
        return payload

    monkeypatch.setattr(repository_control, "_discover_ctest", discover)
    monkeypatch.setattr(repository_control, "resolve_ctest_build_aggregate", lambda *_: "alpha_all")
    args = ["--repo-root", str(repo), "ctest-plan", "--build-dir", str(build),
            "--profile", "pr", "--platform", "linux", "--capability", "host",
            "--prepare-run", str(selection)]
    assert repository_control.main(args) == 0
    assert calls == [(build, None)]
    assert capsys.readouterr().out.splitlines() == ["alpha_all", r"^(alpha\.test)$"]
    assert json.loads(selection.read_text())["selected"][0]["name"] == "alpha.test"
    labels.remove("termin:tier:automatic")
    assert repository_control.main(args) == 1
    assert "expected one termin:tier label" in capsys.readouterr().err


def test_ctest_discovery_command_supports_multi_config_generators(tmp_path: Path) -> None:
    assert repository_control._ctest_discovery_command(tmp_path, None) == [
        "ctest",
        "--test-dir",
        str(tmp_path),
        "--show-only=json-v1",
    ]
    assert repository_control._ctest_discovery_command(tmp_path, "Release") == [
        "ctest",
        "--test-dir",
        str(tmp_path),
        "-C",
        "Release",
        "--show-only=json-v1",
    ]


def test_configured_native_sources_fall_back_to_cmake_file_api(tmp_path: Path) -> None:
    reply = tmp_path / ".cmake" / "api" / "v1" / "reply"
    reply.mkdir(parents=True)
    source_root = tmp_path / "source"
    _write_json(
        reply / "index-1.json",
        {"reply": {"codemodel-v2": {"jsonFile": "codemodel.json"}}},
    )
    _write_json(
        reply / "codemodel.json",
        {
            "paths": {"source": str(source_root)},
            "configurations": [
                {"name": "Release", "targets": [{"jsonFile": "target.json"}]}
            ],
        },
    )
    _write_json(
        reply / "target.json",
        {"sources": [{"path": "alpha/tests/test_native.cpp"}]},
    )

    assert repository_control._load_configured_native_sources(tmp_path) == [
        {"file": str(source_root / "alpha/tests/test_native.cpp")}
    ]


def test_ctest_build_targets_are_resolved_from_cmake_file_api(
    tmp_path: Path,
) -> None:
    reply = tmp_path / ".cmake" / "api" / "v1" / "reply"
    reply.mkdir(parents=True)
    _write_json(
        reply / "index-1.json",
        {"reply": {"codemodel-v2": {"jsonFile": "codemodel.json"}}},
    )
    _write_json(
        reply / "codemodel.json",
        {
            "configurations": [
                {
                    "name": "Release",
                    "targets": [{"jsonFile": "target.json"}],
                }
            ],
        },
    )
    _write_json(
        reply / "target.json",
        {
            "name": "shared_test_target",
            "type": "EXECUTABLE",
            "artifacts": [{"path": "bin/Release/shared_test_name.exe"}],
        },
    )
    ctest_payload = {
        "tests": [
            {
                "name": "first_registration",
                "properties": [
                    {
                        "name": "LABELS",
                        "value": [
                            "termin:build-target:shared_test_target",
                        ],
                    }
                ],
            },
            {
                "name": "second_registration",
                "properties": [
                    {
                        "name": "LABELS",
                        "value": [
                            "termin:build-target:shared_test_target",
                        ],
                    }
                ],
            },
        ]
    }
    execution_plan = {
        "selected": [
            {"name": "first_registration"},
            {"name": "second_registration"},
        ]
    }

    assert repository_control.resolve_ctest_build_targets(
        tmp_path, ctest_payload, execution_plan, "Release"
    ) == ("shared_test_target",)

    aggregate_manifest = tmp_path / "ctest-build-aggregates.txt"
    aggregate_manifest.write_text(
        "schema=1\ntermin_selected_tests\tshared_test_target\n",
        encoding="utf-8",
    )
    assert repository_control.resolve_ctest_build_aggregate(
        tmp_path, ctest_payload, execution_plan, "Release"
    ) == "termin_selected_tests"

    aggregate_manifest.write_text(
        "schema=1\n"
        "termin_native_tests\tshared_test_target\n"
        "termin_native_tests_with_window\tshared_test_target\n",
        encoding="utf-8",
    )
    execution_plan["capabilities"] = ["host"]
    assert repository_control.resolve_ctest_build_aggregate(
        tmp_path, ctest_payload, execution_plan, "Release"
    ) == "termin_native_tests"
    execution_plan["capabilities"] = ["host", "window"]
    assert repository_control.resolve_ctest_build_aggregate(
        tmp_path, ctest_payload, execution_plan, "Release"
    ) == "termin_native_tests_with_window"

    aggregate_manifest.write_text(
        "schema=1\n"
        "termin_selected_tests\tshared_test_target\n"
        "termin_selected_tests\tunselected_test_target\n",
        encoding="utf-8",
    )
    with pytest.raises(repository_control.ManifestError, match="exactly matches"):
        repository_control.resolve_ctest_build_aggregate(
            tmp_path, ctest_payload, execution_plan, "Release"
        )


def test_ctest_plan_reports_capability_exclusion_reason(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suite_defaults"]["ctest"] = {
        "profiles": ["pr"],
        "platforms": ["linux"],
    }
    data["suites"].append(
        {
            "id": "alpha-native",
            "module": "alpha",
            "executor": "ctest",
            "roots": ["alpha/tests"],
        }
    )
    _write_json(manifest, data)
    catalog = repository_control.load_catalog(repo)
    ctest_payload = {
        "tests": [
            {
                "name": "alpha_vulkan_test",
                "properties": [
                    {
                        "name": "LABELS",
                        "value": [
                            "termin:module:alpha",
                            "termin:tier:pr",
                            "termin:capability:host",
                            "termin:capability:vulkan",
                        ],
                    }
                ],
            }
        ]
    }

    plan = repository_control.build_ctest_execution_plan(
        catalog, ctest_payload, "pr", "linux", ("host",)
    )

    assert plan["selected"] == []
    assert plan["skipped"] == [
        {
            "name": "alpha_vulkan_test",
            "suite_id": "alpha-native",
            "module": "alpha",
            "capabilities": ["host", "vulkan"],
            "reason": "missing capabilities: vulkan",
        }
    ]


def test_native_compile_inventory_rejects_source_outside_cmake_graph(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    source = repo / "alpha" / "tests" / "test_native.cpp"
    source.write_text("int main() { return 0; }\n", encoding="utf-8")
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suite_defaults"]["ctest"] = {
        "profiles": ["pr"],
        "platforms": ["linux"],
    }
    data["suites"].append(
        {"id": "alpha-native", "module": "alpha", "executor": "ctest", "roots": ["alpha/tests"]}
    )
    _write_json(manifest, data)
    catalog = repository_control.load_catalog(repo)

    errors = repository_control.validate_native_compile_inventory(
        repo, catalog, [], "pr", ()
    )

    assert errors == [
        "native test source is absent from configured CMake graph: alpha/tests/test_native.cpp"
    ]


def test_plan_filters_by_profile_and_platform(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    catalog = repository_control.load_catalog(repo)

    linux_plan = repository_control.build_plan(catalog, "pr", "linux")
    windows_plan = repository_control.build_plan(catalog, "pr", "windows")

    assert [suite["id"] for suite in linux_plan["suites"]] == ["alpha-python"]
    assert windows_plan["suites"] == []
    assert windows_plan["inapplicable"] == [
        {
            "id": "alpha-python",
            "module": "alpha",
            "executor": "pytest",
            "reason": "platform 'windows' is not in declared platforms: linux",
        }
    ]


def test_cli_emits_stable_json_plan(tmp_path: Path, capsys) -> None:
    repo = _repository(tmp_path)

    result = repository_control.main(
        ["--repo-root", str(repo), "plan", "pr", "--platform", "linux", "--json"]
    )

    assert result == 0
    output = json.loads(capsys.readouterr().out)
    assert output["schema"] == 2
    assert output["kind"] == "termin-test-expected"
    assert output["profile"] == "pr"
    assert output["platform"] == "linux"
    assert len(output["fingerprint"]) == 64
    assert [suite["id"] for suite in output["suites"]] == ["alpha-python"]
    assert output["inapplicable"] == []


def test_plan_reports_profile_and_platform_exclusions(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["profiles"].append(
        {
            "id": "nightly",
            "description": "Nightly tests",
            "pytest_mark_expression": None,
        }
    )
    data["suites"][0]["profiles"] = ["nightly"]
    _write_json(manifest, data)

    plan = repository_control.build_plan(
        repository_control.load_catalog(repo), "pr", "windows"
    )

    assert plan["suites"] == []
    assert plan["inapplicable"][0]["reason"] == (
        "profile 'pr' is not in declared profiles: nightly; "
        "platform 'windows' is not in declared platforms: linux"
    )


def test_native_source_exclusion_requires_reason(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    source = repo / "alpha" / "tests" / "test_native.cpp"
    source.write_text("int main() { return 0; }\n", encoding="utf-8")
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["native_test_inventory"]["source_classifications"] = [
        {
            "path": "alpha/tests/test_native.cpp",
            "profiles": ["pr"],
            "capabilities": ["window"],
            "reason": "",
        }
    ]
    _write_json(manifest, data)

    with pytest.raises(
        repository_control.ManifestError,
        match="source_classifications\\[0\\]: reason must be a non-empty string",
    ):
        repository_control.load_catalog(repo)


def test_cli_logs_manifest_errors(tmp_path: Path, capsys) -> None:
    repo = _repository(tmp_path)
    (repo / "alpha" / "tests").rmdir()

    result = repository_control.main(["--repo-root", str(repo), "check"])

    assert result == 1
    assert (
        "ERROR: alpha-python: test root does not exist: alpha/tests"
        in capsys.readouterr().err
    )


def test_check_profile_enforces_source_size_policy(tmp_path: Path, capsys) -> None:
    repo = _repository(tmp_path)
    policy_path = repo / "build-system" / "repository-policies.json"
    policy = json.loads(policy_path.read_text(encoding="utf-8"))
    policy["source_size"]["threshold"] = 3
    _write_json(policy_path, policy)
    (repo / "alpha" / "oversized.py").write_text("one\ntwo\nthree\n", encoding="utf-8")

    result = repository_control.main(["--repo-root", str(repo), "check"])

    assert result == 1
    assert "source-size policy violation: alpha/oversized.py: 3 lines" in (
        capsys.readouterr().err
    )


def test_check_ignores_sources_in_generated_install_tree(
    tmp_path: Path, capsys
) -> None:
    repo = _repository(tmp_path)
    policy_path = repo / "build-system" / "repository-policies.json"
    policy = json.loads(policy_path.read_text(encoding="utf-8"))
    policy["source_size"]["threshold"] = 3
    _write_json(policy_path, policy)
    generated = (
        repo
        / "termin-app"
        / "install"
        / "lib"
        / "python3.10"
        / "site-packages"
        / "vendor"
        / "oversized.py"
    )
    generated.parent.mkdir(parents=True)
    generated.write_text("one\ntwo\nthree\n", encoding="utf-8")

    result = repository_control.main(["--repo-root", str(repo), "check"])

    assert result == 0
    assert capsys.readouterr().err == ""


def test_run_executes_manifest_pytest_suites(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    calls = []

    class FakeProcess:
        stdout = StringIO("1 passed\n")

        def wait(self) -> int:
            return 0

    def fake_popen(command, *, cwd, env, stdout, stderr, text, bufsize):
        calls.append((command, cwd, env, stdout, stderr, text, bufsize))
        return FakeProcess()

    monkeypatch.setattr(repository_control.subprocess, "Popen", fake_popen)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "pr",
            "--platform",
            "linux",
            "--python",
            "/test/python",
        ]
    )

    assert result == 0
    assert len(calls) == 1
    command, cwd, environment, stdout, stderr, text, bufsize = calls[0]
    assert command[:7] == [
        "/test/python",
        "-m",
        "pytest",
        "-m",
        "not full",
        "alpha/tests",
        "--basetemp",
    ]
    assert cwd == repo
    assert environment["TMPDIR"].startswith(str(repo / "build" / "pt"))
    assert stdout is repository_control.subprocess.PIPE
    assert stderr is repository_control.subprocess.STDOUT
    assert text is True
    assert bufsize == 1
    assert "Pytest suites: 1" in capsys.readouterr().out


def test_run_selected_pytest_isolates_targets_by_manifest_suite(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    first_test = repo / "alpha" / "tests" / "test_first.py"
    first_test.write_text("def test_first(): pass\n", encoding="utf-8")
    _add_pytest_suite(repo, "beta-python", "alpha/beta-tests")
    second_test = repo / "alpha" / "beta-tests" / "test_second.py"
    second_test.write_text("def test_second(): pass\n", encoding="utf-8")
    calls = []

    def fake_run(command, repo_root, environment, *, stream_output):
        calls.append((command, repo_root, environment, stream_output))
        return 0, "1 passed\n"

    monkeypatch.setattr(pytest_orchestration, "run_pytest_command", fake_run)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run-selected-pytest",
            "--python",
            "/test/python",
            "--python-arg=--test-overlay",
            "--mark-expression",
            "not full",
            "--",
            "alpha/tests/test_first.py::test_first",
            "alpha/beta-tests/test_second.py",
        ]
    )

    assert result == 0
    assert len(calls) == 2
    first_command, first_repo, first_environment, first_stream = calls[0]
    second_command, second_repo, second_environment, second_stream = calls[1]
    assert first_command[:7] == [
        "/test/python",
        "--test-overlay",
        "-m",
        "pytest",
        "-m",
        "not full",
        "alpha/tests/test_first.py::test_first",
    ]
    assert second_command[:7] == [
        "/test/python",
        "--test-overlay",
        "-m",
        "pytest",
        "-m",
        "not full",
        "alpha/beta-tests/test_second.py",
    ]
    assert first_repo == second_repo == repo
    assert first_stream is second_stream is True
    assert first_environment["TMPDIR"] != second_environment["TMPDIR"]
    assert "Selected pytest suites: 2" in capsys.readouterr().out


def test_selected_pytest_parallel_workers_preserve_failures(tmp_path: Path, monkeypatch, capsys):
    repo = _repository(tmp_path)
    _add_pytest_suite(repo, "beta-python", "alpha/beta-tests")
    barrier = threading.Barrier(2, timeout=5)

    def fake_run(command, repo_root, environment, *, stream_output):
        assert not stream_output
        barrier.wait()
        return (1, "failed") if "alpha/beta-tests" in command else (0, "passed")

    monkeypatch.setattr(pytest_orchestration, "run_pytest_command", fake_run)
    args = ["--repo-root", str(repo), "run-selected-pytest", "--pytest-jobs"]
    assert repository_control.main([*args, "2", "--", "alpha"]) == 1
    assert "  - beta-python" in capsys.readouterr().err
    assert repository_control.main([*args, "0", "--", "alpha"]) == 1
    assert "pytest jobs must be greater than zero" in capsys.readouterr().err


def test_run_selected_pytest_rejects_unowned_target(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    calls = []
    monkeypatch.setattr(
        pytest_orchestration,
        "run_pytest_command",
        lambda *args, **kwargs: calls.append((args, kwargs)),
    )

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run-selected-pytest",
            "outside/tests/test_unknown.py",
        ]
    )

    assert result == 1
    assert calls == []
    assert "selected pytest target has no suite owner" in capsys.readouterr().err


def test_run_skips_capability_suite_and_ignores_its_roots_in_parent_suite(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    headless_test = repo / "alpha" / "tests" / "test_headless.py"
    window_test = repo / "alpha" / "tests" / "test_window.py"
    headless_test.write_text("def test_headless(): pass\n", encoding="utf-8")
    window_test.write_text("def test_window(): pass\n", encoding="utf-8")
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suites"][0]["excluded_roots"] = ["alpha/tests/test_window.py"]
    data["suites"].append(
        {
            "id": "alpha-window-python",
            "module": "alpha",
            "executor": "pytest",
            "roots": ["alpha/tests/test_window.py"],
            "required_capabilities": ["window"],
        }
    )
    _write_json(manifest, data)
    calls = []

    class FakeProcess:
        stdout = StringIO("1 passed\n")

        def wait(self) -> int:
            return 0

    def fake_popen(command, **_kwargs):
        calls.append(command)
        return FakeProcess()

    monkeypatch.setattr(repository_control.subprocess, "Popen", fake_popen)

    result = repository_control.main(
        ["--repo-root", str(repo), "run", "pr", "--platform", "linux"]
    )

    assert result == 0
    assert len(calls) == 1
    assert calls[0][5:9] == [
        "alpha/tests",
        "--ignore",
        "alpha/tests/test_window.py",
        "--basetemp",
    ]
    assert (
        "Pytest suite skipped: alpha-window-python: missing capabilities: window"
        in capsys.readouterr().out
    )

    calls.clear()
    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "pr",
            "--platform",
            "linux",
            "--capability",
            "window",
        ]
    )

    assert result == 0
    assert len(calls) == 2


def test_run_accumulates_suite_failures(tmp_path: Path, monkeypatch, capsys) -> None:
    repo = _repository(tmp_path)

    class FakeProcess:
        stdout = StringIO("pytest failed\n")

        def wait(self) -> int:
            return 3

    def fake_popen(command, *, cwd, env, stdout, stderr, text, bufsize):
        return FakeProcess()

    monkeypatch.setattr(repository_control.subprocess, "Popen", fake_popen)

    result = repository_control.main(
        ["--repo-root", str(repo), "run", "pr", "--platform", "linux"]
    )

    assert result == 1
    assert "  - alpha-python" in capsys.readouterr().err


def test_run_executes_pytest_suites_concurrently_with_isolated_output(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    _add_pytest_suite(repo, "beta-python", "alpha/beta-tests")
    barrier = threading.Barrier(2)
    state_lock = threading.Lock()
    active = 0
    maximum_active = 0

    def fake_run(command, repo_root, environment, *, stream_output):
        nonlocal active, maximum_active
        assert repo_root == repo
        assert stream_output is False
        with state_lock:
            active += 1
            maximum_active = max(maximum_active, active)
        barrier.wait(timeout=2)
        suite_root = next(
            argument for argument in command if argument.endswith(("tests", "beta-tests"))
        )
        with state_lock:
            active -= 1
        return 3, f"{suite_root}: first\n{suite_root}: second\n"

    monkeypatch.setattr(pytest_orchestration, "run_pytest_command", fake_run)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "pr",
            "--platform",
            "linux",
            "--pytest-jobs",
            "2",
        ]
    )

    captured = capsys.readouterr()
    output = captured.out
    assert result == 1
    assert maximum_active == 2
    assert "Pytest workers: 2" in output
    assert "alpha/tests: first\nalpha/tests: second\n" in output
    assert "alpha/beta-tests: first\nalpha/beta-tests: second\n" in output
    assert captured.err.index("  - alpha-python") < captured.err.index(
        "  - beta-python"
    )


def test_run_schedules_new_then_longest_historical_pytest_suites_first(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    _add_pytest_suite(repo, "beta-python", "alpha/beta-tests")
    _add_pytest_suite(repo, "new-python", "alpha/new-tests")
    duration_cache = repo / "build" / "pytest-cache" / "suite-durations.json"
    _write_json(
        duration_cache,
        {
            "schema": 1,
            "profiles": {
                "pr/linux/full": {
                    "alpha-python": 1.0,
                    "beta-python": 20.0,
                }
            },
        },
    )
    executed_roots = []

    def fake_run(command, repo_root, environment, *, stream_output):
        assert repo_root == repo
        assert stream_output is True
        executed_roots.append(
            next(
                argument
                for argument in command
                if argument.endswith(("tests", "beta-tests"))
            )
        )
        return 0, "passed\n"

    monkeypatch.setattr(pytest_orchestration, "run_pytest_command", fake_run)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "pr",
            "--platform",
            "linux",
            "--pytest-jobs",
            "1",
        ]
    )

    assert result == 0
    assert executed_roots == ["alpha/new-tests", "alpha/beta-tests", "alpha/tests"]
    assert "Pytest timing history: 2/3 suites" in capsys.readouterr().out


def test_run_logs_and_replaces_invalid_pytest_duration_cache(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    duration_cache = repo / "build" / "pytest-cache" / "suite-durations.json"
    duration_cache.parent.mkdir(parents=True)
    duration_cache.write_text("{invalid", encoding="utf-8")

    monkeypatch.setattr(
        pytest_orchestration,
        "run_pytest_command",
        lambda command, repo_root, environment, *, stream_output: (0, "passed\n"),
    )

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "pr",
            "--platform",
            "linux",
        ]
    )

    captured = capsys.readouterr()
    assert result == 0
    assert "ignoring invalid pytest duration cache" in captured.err
    cache = json.loads(duration_cache.read_text(encoding="utf-8"))
    assert cache["schema"] == 1
    assert cache["profiles"]["pr/linux/full"]["alpha-python"] >= 0


def test_run_rejects_non_positive_pytest_jobs(tmp_path: Path, capsys) -> None:
    repo = _repository(tmp_path)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "pr",
            "--platform",
            "linux",
            "--pytest-jobs",
            "0",
        ]
    )

    assert result == 1
    assert "pytest jobs must be greater than zero" in capsys.readouterr().err


def test_run_fails_when_pytest_emits_nanobind_shutdown_diagnostic(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)

    class FakeProcess:
        stdout = StringIO(
            "1 passed\n"
            "nanobind: leaked 1 instances!\n"
            " - leaked instance 0x1234\n"
        )

        def wait(self) -> int:
            return 0

    def fake_popen(command, *, cwd, env, stdout, stderr, text, bufsize):
        return FakeProcess()

    monkeypatch.setattr(repository_control.subprocess, "Popen", fake_popen)

    result = repository_control.main(
        ["--repo-root", str(repo), "run", "pr", "--platform", "linux"]
    )

    captured = capsys.readouterr()
    assert result == 1
    assert "nanobind shutdown leak diagnostics" in captured.err
    assert "nanobind: leaked 1 instances!" in captured.err
    assert "  - alpha-python" in captured.err


def test_run_executes_manifest_process_smoke(tmp_path: Path, monkeypatch) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["profiles"].append(
        {
            "id": "editor-smoke",
            "description": "Editor process smoke",
        }
    )
    data["suite_defaults"]["process-smoke"] = {
        "profiles": ["editor-smoke"],
        "platforms": ["linux"],
        "required_capabilities": ["editor"],
    }
    data["suites"].append(
        {
            "id": "alpha-editor-smoke",
            "module": "alpha",
            "executor": "process-smoke",
            "roots": ["scripts/smoke"],
            "reason": "Exercises the editor process boundary.",
        }
    )
    _write_json(manifest, data)
    command = repo / "scripts" / "smoke"
    command.parent.mkdir()
    command.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    command.chmod(0o755)
    report_path = repo / "build" / "process-execution.json"
    calls = []

    def fake_run(
        args,
        *,
        cwd,
        env,
        check,
        stdout,
        stderr,
        text,
        timeout,
        terminate_timeout_seconds=None,
    ):
        calls.append(
            (args, cwd, check, env, timeout, terminate_timeout_seconds)
        )
        return type("Result", (), {"returncode": 0, "stdout": "ok\n"})()

    monkeypatch.setattr(process_smoke.subprocess, "run", fake_run)
    monkeypatch.setattr(process_smoke, "run_managed_process", fake_run)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "editor-smoke",
            "--platform",
            "linux",
            "--capability",
            "editor",
            "--report-output",
            str(report_path),
        ]
    )

    assert result == 0
    assert calls[0][:3] == ([str(command)], repo, False)
    assert calls[0][4] == 900.0
    assert calls[0][5] == process_smoke.PROCESS_SMOKE_TERMINATE_TIMEOUT_SECONDS
    report = json.loads(report_path.read_text(encoding="utf-8"))
    assert report["kind"] == "termin-test-execution"
    assert report["executor"] == "process-smoke"
    assert report["selected"] == [{"id": "alpha-editor-smoke"}]
    assert report["executed"] == [{"id": "alpha-editor-smoke"}]


def test_windows_process_smoke_requires_a_supported_runner(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    _add_process_smoke_suite(
        repo,
        profile="windows-smoke",
        platform="windows",
        root="scripts/posix-smoke",
        capability="d3d11",
    )

    errors = repository_control.validate_catalog(
        repo, repository_control.load_catalog(repo)
    )

    assert errors == [
        "alpha-process-smoke: Windows process-smoke root has no supported runner: "
        "scripts/posix-smoke"
    ]


@pytest.mark.parametrize("suffix", [".bat", ".cmd", ".ps1"])
def test_windows_process_smoke_runner_rejects_non_windows_platform(
    tmp_path: Path, suffix: str,
) -> None:
    repo = _repository(tmp_path)
    _add_process_smoke_suite(
        repo, profile="linux-smoke", platform="linux",
        root=f"scripts/windows-smoke{suffix}", capability="host",
    )
    errors = repository_control.validate_catalog(repo, repository_control.load_catalog(repo))
    assert errors == [
        "alpha-process-smoke: Windows process-smoke root is declared for "
        f"a non-Windows platform: scripts/windows-smoke{suffix}"
    ]


def test_pytest_excluded_root_outside_suite_reports_validation_error(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    (repo / "outside").mkdir()
    manifest = repo / repository_control.TEST_MANIFEST
    data = json.loads(manifest.read_text(encoding="utf-8"))
    data["suites"][0]["excluded_roots"] = ["outside"]
    _write_json(manifest, data)
    errors = repository_control.validate_catalog(repo, repository_control.load_catalog(repo))
    assert errors == ["alpha-python: excluded test root is outside suite roots: outside"]


def test_windows_process_smoke_executes_from_canonical_plan(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _repository(tmp_path)
    command = _add_process_smoke_suite(
        repo,
        profile="windows-smoke",
        platform="windows",
        root="scripts/smoke.ps1",
        capability="d3d11",
    )
    catalog = repository_control.load_catalog(repo)
    expected = repository_control.build_plan(catalog, "windows-smoke", "windows")
    plan_path = repo / "build" / "windows-plan.json"
    report_path = repo / "build" / "process-execution.json"
    log_dir = repo / "build" / "process-logs"
    _write_json(plan_path, expected)
    calls = []

    monkeypatch.setattr(process_smoke.shutil, "which", lambda name: "pwsh.exe")

    def fake_managed_run(args, **kwargs):
        calls.append((args, kwargs))
        return type("Result", (), {"returncode": 0, "stdout": "windows ok\n"})()

    def reject_direct_run(*_args, **_kwargs):
        raise AssertionError("Windows process smoke bypassed managed ownership")

    monkeypatch.setattr(process_smoke.subprocess, "run", reject_direct_run)
    monkeypatch.setattr(process_smoke, "run_managed_process", fake_managed_run)

    result = repository_control.main(
        [
            "--repo-root",
            str(repo),
            "run",
            "windows-smoke",
            "--platform",
            "windows",
            "--executor",
            "process-smoke",
            "--capability",
            "d3d11",
            "--configuration",
            "Debug",
            "--process-timeout",
            "12",
            "--process-log-dir",
            str(log_dir),
            "--report-output",
            str(report_path),
        ]
    )

    assert result == 0
    assert calls[0][0] == ["pwsh.exe", "-NoProfile", "-File", str(command)]
    assert calls[0][1]["env"]["TERMIN_TEST_CONFIGURATION"] == "Debug"
    assert calls[0][1]["timeout"] == 12.0
    assert calls[0][1]["terminate_timeout_seconds"] == (
        process_smoke.PROCESS_SMOKE_TERMINATE_TIMEOUT_SECONDS
    )
    report = json.loads(report_path.read_text(encoding="utf-8"))
    assert report["executed"] == [{"id": "alpha-process-smoke"}]
    assert report["details"]["logs"] == {
        "alpha-process-smoke": "build/process-logs/alpha-process-smoke.log"
    }
    assert repository_control._cmd_verify_suite_execution(
        plan_path, report_path, "process-smoke"
    ) == 0
    capsys.readouterr()


def test_process_smoke_missing_capability_is_an_explicit_skip(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    _add_process_smoke_suite(
        repo,
        profile="windows-smoke",
        platform="windows",
        root="scripts/smoke.ps1",
        capability="d3d11",
    )
    catalog = repository_control.load_catalog(repo)

    result = repository_control.run_process_smoke_plan(
        repo, catalog, "windows-smoke", "windows"
    )

    assert result.exit_code == 0
    assert result.executed == ()
    assert result.skipped == {
        "alpha-process-smoke": "missing capabilities: d3d11"
    }


def test_process_smoke_timeout_fails_and_retains_log(
    tmp_path: Path,
) -> None:
    repo = _repository(tmp_path)
    platform = "windows" if os.name == "nt" else "linux"
    command = _add_process_smoke_suite(
        repo,
        profile="editor-smoke",
        platform=platform,
        root="scripts/smoke.py",
        capability="editor",
    )
    catalog = repository_control.load_catalog(repo)
    command.write_bytes(PROCESS_TIMEOUT_FIXTURE.read_bytes())
    command.chmod(0o755)

    result = repository_control.run_process_smoke_plan(
        repo,
        catalog,
        "editor-smoke",
        platform,
        capabilities=("editor",),
        timeout_seconds=1.0,
    )

    assert result.exit_code == 1
    assert "timed out after 1s" in result.failed["alpha-process-smoke"]
    log_path = repo / result.logs["alpha-process-smoke"]
    assert "PROCESS_TIMEOUT_READY" in log_path.read_text(encoding="utf-8")


def test_process_smoke_cleanup_failure_is_reported_and_retained(
    tmp_path: Path,
    monkeypatch,
) -> None:
    repo = _repository(tmp_path)
    platform = "windows" if os.name == "nt" else "linux"
    _add_process_smoke_suite(
        repo,
        profile="editor-smoke",
        platform=platform,
        root="scripts/smoke.py",
        capability="editor",
    )
    catalog = repository_control.load_catalog(repo)

    def fail_cleanup(*_args, **_kwargs):
        raise ManagedProcessCleanupError("owned descendant survived")

    monkeypatch.setattr(process_smoke, "run_managed_process", fail_cleanup)

    result = repository_control.run_process_smoke_plan(
        repo,
        catalog,
        "editor-smoke",
        platform,
        capabilities=("editor",),
    )

    assert result.exit_code == 1
    assert "managed process cleanup failed" in result.failed["alpha-process-smoke"]
    log_path = repo / result.logs["alpha-process-smoke"]
    assert "owned descendant survived" in log_path.read_text(encoding="utf-8")


@pytest.mark.skipif(
    os.name != "posix",
    reason="process-smoke process-group cleanup currently requires POSIX",
)
def test_process_smoke_timeout_cleans_posix_process_group(
    tmp_path: Path, monkeypatch
) -> None:
    repo = _repository(tmp_path)
    command = _add_process_smoke_suite(
        repo,
        profile="editor-smoke",
        platform="linux",
        root="scripts/smoke.py",
        capability="editor",
    )
    catalog = repository_control.load_catalog(repo)
    command.write_bytes(PROCESS_TREE_FIXTURE.read_bytes())
    command.chmod(0o755)
    state_path = tmp_path / "central-process-smoke-tree.json"
    monkeypatch.setenv("TERMIN_PROCESS_TREE_STATE", str(state_path))

    state = None
    try:
        result = repository_control.run_process_smoke_plan(
            repo,
            catalog,
            "editor-smoke",
            "linux",
            capabilities=("editor",),
            timeout_seconds=1.0,
        )
        state = json.loads(state_path.read_text(encoding="utf-8"))
    finally:
        if state_path.is_file():
            state = json.loads(state_path.read_text(encoding="utf-8"))
            process_group_id = int(state["process_group_id"])
            if process_group_exists(process_group_id):
                os.killpg(process_group_id, signal.SIGKILL)
                deadline = time.monotonic() + 5.0
                while (
                    process_group_exists(process_group_id)
                    and time.monotonic() < deadline
                ):
                    time.sleep(0.02)

    assert result.exit_code == 1
    assert "timed out after 1s" in result.failed["alpha-process-smoke"]
    assert state is not None
    assert not process_group_exists(int(state["process_group_id"]))


def test_ctest_report_records_selected_executed_and_skipped(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    _add_ctest_suite(repo)
    selection = repo / "selection.json"
    junit = repo / "ctest.xml"
    output = repo / "execution.json"
    _write_json(
        selection,
        {
            "schema": 2,
            "profile": "pr",
            "platform": "linux",
            "sdk_profile": "full",
            "configuration": "Release",
            "capabilities": ["host"],
            "selected": [
                {
                    "name": "passes",
                    "suite_id": "alpha-native",
                    "module": "alpha",
                    "capabilities": ["host"],
                },
                {
                    "name": "runtime_skip",
                    "suite_id": "alpha-native",
                    "module": "alpha",
                    "capabilities": ["host"],
                },
            ],
            "skipped": [
                {
                    "name": "missing_capability",
                    "suite_id": "alpha-native",
                    "module": "alpha",
                    "reason": "missing capabilities: vulkan",
                }
            ],
        },
    )
    junit.write_text(
        "<testsuites><testsuite>"
        '<testcase name="passes" />'
        '<testcase name="runtime_skip"><skipped /></testcase>'
        "</testsuite></testsuites>",
        encoding="utf-8",
    )

    result = repository_control._cmd_report_ctest(repo, selection, junit, output)

    assert result == 0
    report = json.loads(output.read_text(encoding="utf-8"))
    assert report["kind"] == "termin-test-execution"
    assert report["executor"] == "ctest"
    assert report["selected"] == [{"id": "alpha-native"}]
    assert report["executed"] == [{"id": "alpha-native"}]
    assert report["skipped"] == []
    assert [
        entry["name"] for entry in report["details"]["registrations"]["skipped"]
    ] == [
        "missing_capability",
        "runtime_skip",
    ]
    assert report["failed"] == []
    assert report["details"]["configuration"] == "Release"


def test_verify_suite_execution_requires_exact_executor_coverage(
    tmp_path: Path, capsys
) -> None:
    plan = tmp_path / "plan.json"
    manifest = tmp_path / "process.json"
    expected = repository_control.build_expected_manifest(
        "sdk-installed",
        "linux",
        [
            {
                "id": "installed-smoke",
                "executor": "process-smoke",
                "module": "alpha",
            },
            {"id": "alpha-python", "executor": "pytest", "module": "alpha"},
        ],
        [],
    )
    execution = repository_control.build_execution_manifest(
        expected,
        "process-smoke",
        selected=["installed-smoke"],
        executed=["installed-smoke"],
        skipped={},
        failed={},
    )
    _write_json(plan, expected)
    _write_json(manifest, execution)

    result = repository_control._cmd_verify_suite_execution(
        plan, manifest, "process-smoke"
    )

    assert result == 0
    assert json.loads(capsys.readouterr().out)["success"] is True

    payload = json.loads(manifest.read_text(encoding="utf-8"))
    payload["executed"] = []
    _write_json(manifest, payload)

    result = repository_control._cmd_verify_suite_execution(
        plan, manifest, "process-smoke"
    )

    assert result == 1
    assert json.loads(capsys.readouterr().out)["missing"] == ["installed-smoke"]


def _sdk_profile_repository(tmp_path: Path) -> Path:
    repo = _repository(tmp_path)
    _add_ctest_suite(repo)
    module_manifest = repo / repository_control.MODULE_MANIFEST
    modules = json.loads(module_manifest.read_text())
    test_manifest = repo / repository_control.TEST_MANIFEST
    tests = json.loads(test_manifest.read_text())
    for suite in tests["suites"]:
        suite["sdk_profiles"] = ["full", "graphics", "core"]
    for module, sdk_profiles in (
        ("beta", ["full", "graphics"]), ("gamma", ["full"])
    ):
        # Deliberately use domain-neutral paths: eligibility belongs to metadata.
        (repo / module / "tests").mkdir(parents=True)
        modules["modules"].append({
            "id": module, "path": module, "kinds": ["native-library"],
        })
        for executor in ("pytest", "ctest"):
            tests["suites"].append({
                "id": f"{module}-{executor}", "module": module,
                "executor": executor, "roots": [f"{module}/tests"],
                "profiles": ["pr"], "platforms": ["linux"],
                "sdk_profiles": sdk_profiles,
            })
    for module in ("alpha", "beta", "gamma"):
        (repo / module / "tests" / f"test_{module}.cpp").write_text(
            "int main() { return 0; }\n", encoding="utf-8"
        )
    _write_json(module_manifest, modules)
    _write_json(test_manifest, tests)
    return repo


@pytest.mark.parametrize("sdk_profile,modules", [
    ("full", {"alpha", "beta", "gamma"}),
    ("graphics", {"alpha", "beta"}), ("core", {"alpha"}),
])
def test_sdk_scope_filters_suites_and_keeps_missing_native_coverage_strict(
    tmp_path: Path, sdk_profile: str, modules: set[str]
) -> None:
    repo = _sdk_profile_repository(tmp_path)
    catalog = repository_control.load_catalog(repo)
    assert repository_control.validate_catalog(repo, catalog) == []
    plan = repository_control.build_plan(catalog, "pr", "linux", sdk_profile)
    assert plan["sdk_profile"] == sdk_profile
    assert {suite["module"] for suite in plan["suites"]} == modules
    assert all("SDK profile" in suite["reason"] for suite in plan["inapplicable"])

    compiled = [{"file": str(repo / module / "tests" / f"test_{module}.cpp")}
                for module in modules]
    assert repository_control.validate_native_compile_inventory(
        repo, catalog, compiled, "pr", ("host",), sdk_profile
    ) == []
    errors = repository_control.validate_native_compile_inventory(
        repo, catalog, [], "pr", ("host",), sdk_profile
    )
    assert len(errors) == len(modules)
    assert any("alpha/tests/test_alpha.cpp" in error for error in errors)

    payload = {"tests": [{
        "name": f"{module}_test", "properties": [{
            "name": "LABELS", "value": [
                f"termin:module:{module}", "termin:tier:pr",
                "termin:capability:host", f"termin:build-target:{module}_test",
            ],
        }],
    } for module in modules]}
    assert repository_control.validate_ctest_inventory(catalog, payload, sdk_profile) == []
    errors = repository_control.validate_ctest_inventory(catalog, {"tests": []}, sdk_profile)
    assert len(errors) == len(modules)
    selection = repository_control.build_ctest_execution_plan(
        catalog, payload, "pr", "linux", ("host",), sdk_profile
    )
    assert selection["sdk_profile"] == sdk_profile
    assert {test["module"] for test in selection["selected"]} == modules


def test_sdk_scope_rejects_unsupported_explicit_pytest_targets(tmp_path: Path) -> None:
    repo = _sdk_profile_repository(tmp_path)
    catalog = repository_control.load_catalog(repo)
    selected = repository_control._selected_pytest_suites(
        repo, catalog, ("alpha/tests/test_alpha.py::test_case",), "core"
    )
    assert [suite.id for suite in selected] == ["alpha-python"]
    for targets in (("beta/tests",), (str(repo),)):
        with pytest.raises(repository_control.ManifestError, match="unsupported by SDK profile"):
            repository_control._selected_pytest_suites(repo, catalog, targets, "core")


def test_sdk_scope_run_omits_unsupported_suites_and_reports_product_identity(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _sdk_profile_repository(tmp_path)
    calls = []

    def fake_run(command, repo_root, environment, *, stream_output):
        calls.append(command)
        return 0, "passed\n"

    monkeypatch.setattr(pytest_orchestration, "run_pytest_command", fake_run)
    report = repo / "execution.json"
    assert repository_control.main([
        "--repo-root", str(repo), "run", "pr", "--platform", "linux",
        "--sdk-profile", "core", "--executor", "pytest", "--report-output", str(report),
    ]) == 0
    assert len(calls) == 1
    assert "alpha/tests" in calls[0]
    execution = json.loads(report.read_text())
    assert execution["sdk_profile"] == "core"
    assert execution["executed"] == [{"id": "alpha-python"}]
    capsys.readouterr()


def test_sdk_scope_ctest_commands_require_configured_product_identity(
    tmp_path: Path, monkeypatch, capsys
) -> None:
    repo = _sdk_profile_repository(tmp_path)
    build = repo / "build"
    build.mkdir()
    cache = build / "CMakeCache.txt"
    cache.write_text("TERMIN_SDK_PROFILE:STRING=core\n")
    calls = []

    def fake_discovery(command, **kwargs):
        calls.append(command)
        return type("Result", (), {"returncode": 0, "stdout": '{"tests": []}'})()

    monkeypatch.setattr(repository_control.subprocess, "run", fake_discovery)
    arguments = ["--repo-root", str(repo), "ctest-plan", "--build-dir", str(build),
                 "--profile", "pr", "--platform", "linux", "--json"]
    assert repository_control.main(arguments) == 0
    assert json.loads(capsys.readouterr().out)["sdk_profile"] == "core"
    calls.clear()
    assert repository_control.main([*arguments, "--sdk-profile", "full"]) == 1
    assert "does not match configured CMake SDK profile" in capsys.readouterr().err
    assert calls == []
    cache.unlink()
    assert repository_control.main(arguments) == 1
    assert "ERROR:" in capsys.readouterr().err
    assert calls == []


def test_sdk_scope_manifest_rejects_unknown_product(tmp_path: Path) -> None:
    repo = _repository(tmp_path)
    manifest = repo / repository_control.TEST_MANIFEST
    tests = json.loads(manifest.read_text())
    tests["suites"][0]["sdk_profiles"] = ["typo"]
    _write_json(manifest, tests)
    assert repository_control.validate_catalog(repo, repository_control.load_catalog(repo)) == [
        "alpha-python: unsupported SDK profile: typo"
    ]


def test_graphics_showcase_contract_has_one_graphics_eligible_suite_owner() -> None:
    repo = Path(__file__).resolve().parents[3]
    catalog = repository_control.load_catalog(repo)
    owners = repository_control._TestOwners(catalog.suites, "pytest").owners(
        Path("examples/graphics-showcase/tests/test_contract.py")
    )
    assert owners == ["graphics-showcase-tests"]
    for sdk_profile in ("full", "graphics", "core"):
        plan = repository_control.build_plan(catalog, "pr", "linux", sdk_profile)
        applicable = {suite["id"] for suite in plan["suites"]}
        assert (owners[0] in applicable) == (sdk_profile != "core")
        assert "termin-build-tools-tests" in applicable


@pytest.mark.parametrize("source,suite_id,profiles", [
    ("graphics/termin-glb/tests/test_glb_loader.py",
     "termin-glb-full-integration-tests", {"full"}),
    ("graphics/termin-glb/tests/test_glb_native_backend.py",
     "termin-glb-full-integration-tests", {"full"}),
    ("graphics/termin-glb/tests/test_glb_native_reference_models.py",
     "termin-glb-full-integration-tests", {"full"}),
    ("graphics/termin-glb/tests/test_glb_portable_animation_tracks.py",
     "termin-glb-tests", {"full", "graphics"}),
    ("graphics/termin-glb/tests/test_portable_import_boundary.py",
     "termin-glb-tests", {"full", "graphics"}),
    ("graphics/termin-materials/tests/test_shader_parser.py",
     "termin-materials-tests", {"full", "graphics"}),
    ("graphics/termin-materials/tests/test_shader_parser_full_integration.py",
     "termin-materials-full-integration-tests", {"full"}),
])
def test_portable_graphics_and_full_integration_have_distinct_suite_owners(
    source: str, suite_id: str, profiles: set[str]
) -> None:
    repo = Path(__file__).resolve().parents[3]
    catalog = repository_control.load_catalog(repo)
    assert repository_control._TestOwners(catalog.suites, "pytest").owners(Path(source)) == [suite_id]
    for sdk_profile in ("full", "graphics", "core"):
        plan = repository_control.build_plan(catalog, "pr", "linux", sdk_profile)
        assert (suite_id in {suite["id"] for suite in plan["suites"]}) == (
            sdk_profile in profiles
        )
