from __future__ import annotations

import json
import os
import signal
import subprocess
import threading
from contextlib import contextmanager
from io import StringIO
from pathlib import Path
from unittest.mock import Mock

import pytest

from termin_build import process_smoke, pytest_orchestration, repository_control
from termin_build.managed_process import ManagedProcessCleanupError, process_group_exists
from termin_build.source_size_policy import POLICY_MANIFEST


CHECKOUT = Path(__file__).resolve().parents[3]
RUN_PR = ("run", "pr", "--platform", "linux")


def _cli(repo: Path, *args: str) -> int:
    return repository_control.main(["--repo-root", str(repo), *args])


@contextmanager
def _edit_manifest(repo: Path, manifest: Path = repository_control.TEST_MANIFEST):
    path = repo / manifest
    data = json.loads(path.read_text(encoding="utf-8"))
    yield data
    _write_json(path, data)


@pytest.fixture
def pytest_runner(monkeypatch):
    runner = Mock(return_value=(0, "1 passed\n"))
    monkeypatch.setattr(pytest_orchestration, "run_pytest_command", runner)
    return runner


def _write_json(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")


@pytest.fixture(scope="module")
def checkout_catalog():
    return repository_control.load_catalog(CHECKOUT)


@pytest.fixture
def repo(tmp_path: Path) -> Path:
    package = tmp_path / "alpha"
    (package / "tests").mkdir(parents=True)
    (package / "pyproject.toml").write_text("[project]\nname='alpha'\n", encoding="utf-8")
    _write_json(tmp_path / "build-system/packages.json", {
        "schema": 1,
        "packages": [{"path": "alpha", "distribution": "alpha-dist"}],
    })
    _write_json(tmp_path / repository_control.MODULE_MANIFEST, {
        "schema": 1,
        "python_package_manifest": "build-system/packages.json",
        "modules": [],
    })
    _write_json(tmp_path / repository_control.TEST_MANIFEST, {
        "schema": 1,
        "python_test_inventory": {"patterns": ["test_*.py", "*_test.py"]},
        "native_test_inventory": {
            "patterns": ["test_*", "tests_*", "*_test.*"],
            "extensions": [".c", ".cc", ".cpp", ".cxx"],
        },
        "suite_defaults": {
            "pytest": {"profiles": ["pr"], "platforms": ["linux"]},
            "ctest": {"profiles": ["pr"], "platforms": ["linux"]},
        },
        "profiles": [
            {"id": "pr", "description": "PR tests", "pytest_mark_expression": "not full"}
        ],
        "suites": [
            {"id": "alpha-python", "module": "alpha", "executor": "pytest", "roots": ["alpha/tests"]}
        ],
    })
    _write_json(tmp_path / repository_control.DOCS_MANIFEST, {
        "schema": 1,
        "inventory": {"exclude_roots": ["build"]},
        "public_sites": [],
        "internal_roots": [],
    })
    _write_json(tmp_path / POLICY_MANIFEST, {
        "schema": 1,
        "source_size": {
            "threshold": 2000, "extensions": [".py", ".cpp"],
            "exclude_roots": ["build", "termin-app/install"],
        },
    })
    return tmp_path


def _catalog_errors(repo: Path) -> list[str]:
    return repository_control.validate_catalog(repo, repository_control.load_catalog(repo))


@pytest.fixture
def native_repo(repo: Path) -> Path:
    with _edit_manifest(repo) as data:
        data["suites"].append({
            "id": "alpha-native", "module": "alpha", "executor": "ctest", "roots": ["alpha/tests"]
        })
    return repo


def test_catalog_joins_python_packages_to_test_suites(repo: Path) -> None:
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
def test_catalog_rejects_removed_suite_planning_fields(repo: Path, field: str, location: str):
    with _edit_manifest(repo) as data:
        target = data["suite_defaults"]["pytest"] if location == "defaults" else data["suites"][0]
        target[field] = [] if field == "capabilities" else "legacy-environment"

    with pytest.raises(repository_control.ManifestError, match=rf"unknown field: {field}"):
        repository_control.load_catalog(repo)


@pytest.mark.parametrize(("changes", "errors"), [
    ({"module": "missing", "profiles": ["nightly"]}, ["unknown module: missing", "unknown profile: nightly"]),
    ({"roots": ["../external-tests"]}, ["test root must be repository-relative: ../external-tests"]),
    ({"excluded_roots": ["outside"]}, ["excluded test root is outside suite roots: outside"]),
    ({"sdk_profiles": ["typo"]}, ["unsupported SDK profile: typo"]),
])
def test_catalog_reports_invalid_suite_references(repo: Path, changes, errors):
    (repo / "outside").mkdir()
    with _edit_manifest(repo) as data:
        data["suites"][0].update(changes)

    assert _catalog_errors(repo) == [f"alpha-python: {error}" for error in errors]


def test_catalog_rejects_duplicate_module_identity(repo: Path) -> None:
    (repo / "other-alpha").mkdir()
    with _edit_manifest(repo, repository_control.MODULE_MANIFEST) as data:
        data["modules"].append({"id": "alpha", "path": "other-alpha", "kinds": ["cmake"]})

    assert _catalog_errors(repo) == ["duplicate module id: alpha"]


@pytest.mark.parametrize(("path", "error"), [
    ("unowned/tests/test_orphan.py", "orphan Python test: unowned/tests/test_orphan.py"),
    ("alpha/tests/test_native.cpp", "orphan native test: alpha/tests/test_native.cpp"),
    ("alpha/docs/index.md", "orphan documentation root: alpha/docs"),
])
def test_catalog_rejects_unowned_files(repo: Path, path: str, error: str):
    source = repo / path
    source.parent.mkdir(parents=True, exist_ok=True)
    source.touch()

    assert _catalog_errors(repo) == [error]


def test_docs_plan_uses_module_identity_and_publication_path(repo: Path, capsys) -> None:
    (repo / "alpha/docs").mkdir()
    (repo / "alpha/docs/index.md").write_text("# Alpha\n", encoding="utf-8")
    (repo / "alpha/mkdocs.yml").write_text("site_name: Alpha\n", encoding="utf-8")
    with _edit_manifest(repo, repository_control.DOCS_MANIFEST) as data:
        data["public_sites"].append({
            "module": "alpha", "root": "alpha/docs", "config": "alpha/mkdocs.yml", "site_path": "alpha",
        })

    assert _cli(repo, "docs-plan") == 0
    assert capsys.readouterr().out == "alpha\talpha/mkdocs.yml\talpha\n"


def test_catalog_rejects_multiple_python_test_owners(repo: Path) -> None:
    source = "alpha/tests/test_alpha.py"
    (repo / source).touch()
    with _edit_manifest(repo) as data:
        data["suites"].append({
            "id": "alpha-specific", "module": "alpha", "executor": "pytest", "roots": [source],
        })

    assert _catalog_errors(repo) == [
        f"Python test has multiple suite owners: {source}: alpha-python, alpha-specific"
    ]


def test_discovery_ignores_generated_trees(tmp_path: Path, checkout_catalog) -> None:
    for root in ("build", "sdk", "sdk-core", "sdk-graphics", "alpha/build", "alpha"):
        tests = tmp_path / root / "tests"
        tests.mkdir(parents=True)
        for filename in ("test_sample.py", "test_sample.cpp"):
            (tests / filename).touch()

    assert repository_control.discover_python_tests(
        tmp_path, checkout_catalog.python_test_inventory
    ) == ("alpha/tests/test_sample.py",)
    assert repository_control.discover_native_tests(
        tmp_path, checkout_catalog.native_test_inventory
    ) == ("alpha/tests/test_sample.cpp",)


def _registration(name: str, *capabilities: str, module="alpha", target=None) -> dict:
    labels = [
        f"termin:module:{module}", "termin:tier:pr", f"termin:build-target:{target or name}",
        "termin:capability:host", *(f"termin:capability:{cap}" for cap in capabilities),
    ]
    return {"name": name, "properties": [{"name": "LABELS", "value": labels}]}


def test_ctest_inventory_requires_standard_labels_and_registered_module(native_repo: Path):
    errors = repository_control.validate_ctest_inventory(
        repository_control.load_catalog(native_repo),
        {"tests": [{"name": "alpha_test", "properties": []}]},
    )

    assert errors == [
        "CTest test alpha_test: expected one termin:module label",
        "CTest test alpha_test: expected one termin:tier label",
        "CTest test alpha_test: missing termin:capability label",
        "CTest test alpha_test: expected one termin:build-target label",
        "alpha-native: no configured CTest registration for module alpha",
    ]


def test_ctest_prepare_run_validates_and_selects_one_snapshot(native_repo: Path, monkeypatch, capsys):
    build = native_repo / "build"
    _write_json(build / "compile_commands.json", [])
    (build / "CMakeCache.txt").write_text("TERMIN_SDK_PROFILE:STRING=full\n")
    selection = build / "selection.json"
    payload = {"tests": [_registration("alpha.test")]}
    result = subprocess.CompletedProcess([], 0, stdout=json.dumps(payload))
    discover = Mock(return_value=result)
    monkeypatch.setattr(subprocess, "run", discover)
    monkeypatch.setattr(repository_control, "resolve_ctest_build_aggregate", lambda *_: "alpha_all")
    args = [
        "ctest-plan", "--build-dir", str(build), "--profile", "pr", "--platform", "linux",
        "--capability", "host", "--prepare-run", str(selection),
    ]

    assert _cli(native_repo, *args) == 0
    assert discover.call_count == 1
    assert discover.call_args.args[0] == ["ctest", "--test-dir", str(build), "--show-only=json-v1"]
    assert capsys.readouterr().out.splitlines() == ["alpha_all", r"^(alpha\.test)$"]
    assert json.loads(selection.read_text())["selected"][0]["name"] == "alpha.test"

    payload["tests"][0]["properties"][0]["value"].remove("termin:tier:pr")
    result.stdout = json.dumps(payload)
    assert _cli(native_repo, *args) == 1
    assert "expected one termin:tier label" in capsys.readouterr().err


@pytest.fixture
def cmake_build(tmp_path: Path) -> Path:
    reply = tmp_path / ".cmake/api/v1/reply"
    _write_json(reply / "index-1.json", {"reply": {"codemodel-v2": {"jsonFile": "codemodel.json"}}})
    _write_json(reply / "codemodel.json", {
        "paths": {"source": str(tmp_path / "source")},
        "configurations": [{"name": "Release", "targets": [{"jsonFile": "target.json"}]}],
    })
    _write_json(reply / "target.json", {
        "name": "shared_test_target", "type": "EXECUTABLE",
        "artifacts": [{"path": "bin/Release/shared_test_name.exe"}],
        "sources": [{"path": "alpha/tests/test_native.cpp"}],
    })
    return tmp_path


def test_configured_native_sources_fall_back_to_cmake_file_api(cmake_build: Path) -> None:
    assert repository_control._load_configured_native_sources(cmake_build) == [
        {"file": str(cmake_build / "source/alpha/tests/test_native.cpp")}
    ]


def test_ctest_build_targets_are_resolved_from_cmake_file_api(cmake_build: Path) -> None:
    names = ("first_registration", "second_registration")
    payload = {"tests": [_registration(name, target="shared_test_target") for name in names]}
    plan = {"selected": [{"name": name} for name in names]}
    assert repository_control.resolve_ctest_build_targets(
        cmake_build, payload, plan, "Release"
    ) == ("shared_test_target",)

    manifest = cmake_build / "ctest-build-aggregates.txt"

    def resolve(*capabilities):
        plan["capabilities"] = list(capabilities)
        return repository_control.resolve_ctest_build_aggregate(cmake_build, payload, plan, "Release")

    manifest.write_text("schema=1\ntermin_selected_tests\tshared_test_target\n")
    assert resolve() == "termin_selected_tests"

    manifest.write_text(
        "schema=1\n"
        "termin_native_tests\tshared_test_target\n"
        "termin_native_tests_with_window\tshared_test_target\n"
    )
    assert resolve("host") == "termin_native_tests"
    assert resolve("host", "window") == "termin_native_tests_with_window"

    manifest.write_text(
        "schema=1\n"
        "termin_selected_tests\tshared_test_target\n"
        "termin_selected_tests\tunselected_test_target\n"
    )
    with pytest.raises(repository_control.ManifestError, match="exactly matches"):
        resolve("host", "window")


def test_ctest_report_distinguishes_planner_and_runtime_skips(native_repo: Path) -> None:
    selection = native_repo / "selection.json"
    junit = native_repo / "ctest.xml"
    output = native_repo / "execution.json"
    payload = {"tests": [
        _registration("passes"), _registration("runtime_skip"), _registration("missing_capability", "vulkan"),
    ]}
    plan = repository_control.build_ctest_execution_plan(
        repository_control.load_catalog(native_repo), payload, "pr", "linux", ("host",)
    )
    assert plan["skipped"] == [{
        "name": "missing_capability", "suite_id": "alpha-native", "module": "alpha",
        "capabilities": ["host", "vulkan"], "reason": "missing capabilities: vulkan",
    }]
    _write_json(selection, {**plan, "configuration": "Release"})
    junit.write_text(
        "<testsuites><testsuite>"
        '<testcase name="passes" />'
        '<testcase name="runtime_skip"><skipped /></testcase>'
        "</testsuite></testsuites>",
        encoding="utf-8",
    )

    assert _cli(
        native_repo, "report-ctest", "--selection", str(selection), "--junit", str(junit),
        "--output", str(output),
    ) == 0
    report = json.loads(output.read_text(encoding="utf-8"))
    assert report["kind"] == "termin-test-execution"
    assert report["executor"] == "ctest"
    assert report["selected"] == report["executed"] == [{"id": "alpha-native"}]
    assert report["skipped"] == report["failed"] == []
    assert report["details"]["configuration"] == "Release"
    registrations = report["details"]["registrations"]
    assert [entry["name"] for entry in registrations["selected"]] == ["passes", "runtime_skip"]
    assert [entry["name"] for entry in registrations["executed"]] == ["passes"]
    assert [entry["name"] for entry in registrations["skipped"]] == ["missing_capability", "runtime_skip"]


def test_cli_emits_stable_json_plan(repo: Path, capsys) -> None:
    assert _cli(repo, "plan", "pr", "--platform", "linux", "--json") == 0
    output = json.loads(capsys.readouterr().out)
    assert output["schema"] == 2
    assert output["kind"] == "termin-test-expected"
    assert output["profile"] == "pr"
    assert output["platform"] == "linux"
    assert len(output["fingerprint"]) == 64
    assert [suite["id"] for suite in output["suites"]] == ["alpha-python"]
    assert output["inapplicable"] == []


@pytest.mark.parametrize("profile, expected", [
    ("pr", "platform 'windows' is not in declared platforms: linux"),
    ("nightly", "profile 'pr' is not in declared profiles: nightly; "
                "platform 'windows' is not in declared platforms: linux"),
])
def test_plan_reports_profile_and_platform_exclusions(repo: Path, profile: str, expected: str):
    with _edit_manifest(repo) as data:
        data["profiles"].append({"id": "nightly", "description": "Nightly tests"})
        data["suites"][0]["profiles"] = [profile]

    plan = repository_control.build_plan(repository_control.load_catalog(repo), "pr", "windows")

    assert plan["suites"] == []
    assert plan["inapplicable"] == [{
        "id": "alpha-python", "module": "alpha", "executor": "pytest", "reason": expected,
    }]


def test_native_source_exclusion_requires_reason(repo: Path) -> None:
    with _edit_manifest(repo) as data:
        data["native_test_inventory"]["source_classifications"] = [{
            "path": "alpha/tests/test_native.cpp", "profiles": ["pr"],
            "capabilities": ["window"], "reason": "",
        }]

    with pytest.raises(
        repository_control.ManifestError,
        match=r"source_classifications\[0\]: reason must be a non-empty string",
    ):
        repository_control.load_catalog(repo)


def test_cli_logs_manifest_errors(repo: Path, capsys) -> None:
    (repo / "alpha/tests").rmdir()
    assert _cli(repo, "check") == 1
    assert "ERROR: alpha-python: test root does not exist: alpha/tests" in capsys.readouterr().err


def test_check_enforces_source_size_outside_generated_trees(repo: Path, capsys) -> None:
    with _edit_manifest(repo, POLICY_MANIFEST) as policy:
        policy["source_size"]["threshold"] = 3
    generated = repo / "termin-app/install/lib/python3.10/site-packages/vendor/oversized.py"
    generated.parent.mkdir(parents=True)
    generated.write_text("one\ntwo\nthree\n", encoding="utf-8")

    assert _cli(repo, "check") == 0
    assert capsys.readouterr().err == ""
    generated.rename(repo / "alpha/oversized.py")
    assert _cli(repo, "check") == 1
    assert "source-size policy violation: alpha/oversized.py: 3 lines" in capsys.readouterr().err


def _add_pytest_suite(repo: Path, name: str):
    root = f"alpha/{name}-tests"
    (repo / root).mkdir()
    with _edit_manifest(repo) as data:
        data["suites"].append({
            "id": f"{name}-python", "module": "alpha", "executor": "pytest", "roots": [root],
        })


def test_run_executes_manifest_pytest_suites(repo: Path, monkeypatch, capsys) -> None:
    process = Mock(stdout=StringIO("1 passed\n"))
    process.wait.return_value = 0
    popen = Mock(return_value=process)
    monkeypatch.setattr(subprocess, "Popen", popen)

    assert _cli(repo, *RUN_PR, "--python", "/test/python") == 0
    popen.assert_called_once()
    command = popen.call_args.args[0]
    options = popen.call_args.kwargs
    assert command[:7] == ["/test/python", "-m", "pytest", "-m", "not full", "alpha/tests", "--basetemp"]
    assert options["cwd"] == repo
    assert options["env"]["TMPDIR"].startswith(str(repo / "build/pt"))
    assert options["stdout"] is subprocess.PIPE
    assert options["stderr"] is subprocess.STDOUT
    assert options["text"] is True
    assert options["bufsize"] == 1
    output = capsys.readouterr().out
    assert "Pytest suites: 1" in output
    assert "1 passed" in output


def test_run_selected_pytest_isolates_targets_by_manifest_suite(repo: Path, pytest_runner, capsys):
    _add_pytest_suite(repo, "beta")
    targets = ["alpha/tests/test_first.py::test_first", "alpha/beta-tests/test_second.py"]
    for target in targets:
        (repo / target.partition("::")[0]).touch()

    assert _cli(
        repo, "run-selected-pytest", "--python", "/test/python", "--python-arg=--test-overlay",
        "--mark-expression", "not full", "--", *targets,
    ) == 0

    calls = pytest_runner.call_args_list
    assert len(calls) == 2
    for call, target in zip(calls, targets, strict=True):
        command, cwd, environment = call.args
        assert command[:7] == ["/test/python", "--test-overlay", "-m", "pytest", "-m", "not full", target]
        assert cwd == repo
        assert call.kwargs["stream_output"] is True
        assert environment["TMPDIR"] == command[command.index("--basetemp") + 1]
    assert calls[0].args[2]["TMPDIR"] != calls[1].args[2]["TMPDIR"]
    assert "Selected pytest suites: 2" in capsys.readouterr().out


@pytest.mark.parametrize("args", [
    (*RUN_PR, "--pytest-jobs", "2"),
    ("run-selected-pytest", "--pytest-jobs", "2", "--", "alpha"),
], ids=["profile", "selected"])
def test_parallel_pytest_groups_output_and_reports_failures_in_manifest_order(
    repo: Path, pytest_runner, capsys, args,
):
    _add_pytest_suite(repo, "beta")
    barrier = threading.Barrier(2, timeout=5)

    def run(command, repo_root, environment, *, stream_output):
        assert repo_root == repo
        assert not stream_output
        barrier.wait()
        root = next(arg for arg in command if arg in {"alpha/tests", "alpha/beta-tests"})
        return 3, f"{root}: first\n{root}: second\n"

    pytest_runner.side_effect = run
    assert _cli(repo, *args) == 1
    captured = capsys.readouterr()
    assert "Pytest workers: 2" in captured.out
    for root in ("alpha/tests", "alpha/beta-tests"):
        assert f"{root}: first\n{root}: second\n" in captured.out
    assert captured.err.index("  - alpha-python") < captured.err.index("  - beta-python")


@pytest.mark.parametrize("args, error", [
    ((*RUN_PR, "--pytest-jobs", "0"), "pytest jobs must be greater than zero"),
    (("run-selected-pytest", "--pytest-jobs", "0", "--", "alpha"), "pytest jobs must be greater than zero"),
    (("run-selected-pytest", "outside/tests/test_unknown.py"), "selected pytest target has no suite owner"),
])
def test_invalid_pytest_arguments_prevent_execution(repo: Path, pytest_runner, capsys, args, error):
    assert _cli(repo, *args) == 1
    assert error in capsys.readouterr().err
    pytest_runner.assert_not_called()


@pytest.mark.parametrize("window", [False, True])
def test_run_reports_only_executed_pytest_suites(repo: Path, pytest_runner, capsys, window: bool):
    window_test = "alpha/tests/test_window.py"
    (repo / window_test).touch()
    (repo / "alpha/tests/test_headless.py").touch()
    with _edit_manifest(repo) as data:
        data["suites"][0]["excluded_roots"] = [window_test]
        data["suites"].append({
            "id": "alpha-window-python", "module": "alpha", "executor": "pytest",
            "roots": [window_test], "required_capabilities": ["window"],
        })

    report = repo / "execution.json"
    options = ["--capability", "window"] if window else []
    assert _cli(repo, *RUN_PR, "--pytest-jobs", "1", "--report-output", str(report), *options) == 0
    commands = [call.args[0] for call in pytest_runner.call_args_list]
    assert len(commands) == (2 if window else 1)
    assert commands[0][5:9] == ["alpha/tests", "--ignore", window_test, "--basetemp"]

    execution = json.loads(report.read_text())
    assert execution["selected"] == [{"id": "alpha-python"}, {"id": "alpha-window-python"}]
    if window:
        assert window_test in commands[1]
        assert execution["executed"] == execution["selected"]
        assert execution["skipped"] == []
    else:
        reason = "missing capabilities: window"
        assert f"Pytest suite skipped: alpha-window-python: {reason}" in capsys.readouterr().out
        assert execution["executed"] == [{"id": "alpha-python"}]
        assert execution["skipped"] == [{"id": "alpha-window-python", "reason": reason}]


@pytest.mark.parametrize("returncode, output", [
    (3, "pytest failed\n"),
    (0, "1 passed\nnanobind: leaked 1 instances!\n - leaked instance 0x1234\n"),
], ids=["pytest-failure", "nanobind-leak"])
def test_run_reports_pytest_failures(repo: Path, pytest_runner, capsys, returncode, output):
    pytest_runner.return_value = returncode, output
    report = repo / "execution.json"
    assert _cli(repo, *RUN_PR, "--report-output", str(report)) == 1
    error = capsys.readouterr().err
    assert "  - alpha-python" in error
    if returncode == 0:
        assert "nanobind shutdown leak diagnostics" in error
        assert "nanobind: leaked 1 instances!" in error
    execution = json.loads(report.read_text())
    assert execution["executed"] == execution["skipped"] == []
    assert [entry["id"] for entry in execution["failed"]] == ["alpha-python"]


def test_run_schedules_new_then_longest_historical_pytest_suites_first(repo: Path, pytest_runner, capsys):
    _add_pytest_suite(repo, "beta")
    _add_pytest_suite(repo, "new")
    _write_json(repo / "build/pytest-cache/suite-durations.json", {
        "schema": 1,
        "profiles": {"pr/linux/full": {"alpha-python": 1.0, "beta-python": 20.0}},
    })

    assert _cli(repo, *RUN_PR, "--pytest-jobs", "1") == 0
    assert [call.args[0][5] for call in pytest_runner.call_args_list] == [
        "alpha/new-tests", "alpha/beta-tests", "alpha/tests",
    ]
    assert "Pytest timing history: 2/3 suites" in capsys.readouterr().out


def test_run_logs_and_replaces_invalid_pytest_duration_cache(repo: Path, pytest_runner, capsys):
    duration_cache = repo / "build/pytest-cache/suite-durations.json"
    duration_cache.parent.mkdir(parents=True)
    duration_cache.write_text("{invalid", encoding="utf-8")

    assert _cli(repo, *RUN_PR) == 0
    assert "ignoring invalid pytest duration cache" in capsys.readouterr().err
    cache = json.loads(duration_cache.read_text(encoding="utf-8"))
    assert cache["schema"] == 1
    assert cache["profiles"]["pr/linux/full"]["alpha-python"] >= 0


def _add_process_smoke_suite(repo: Path, platform: str, root: str) -> Path:
    with _edit_manifest(repo) as data:
        data["profiles"].append({"id": "smoke", "description": "Process smoke"})
        data["suite_defaults"]["process-smoke"] = {
            "profiles": ["smoke"], "platforms": [platform], "required_capabilities": ["editor"],
        }
        data["suites"].append({
            "id": "alpha-process-smoke", "module": "alpha", "executor": "process-smoke",
            "roots": [root], "reason": "Exercises the process boundary.",
        })
    command = repo / root
    command.parent.mkdir(parents=True, exist_ok=True)
    command.touch(mode=0o755)
    return command


@pytest.mark.parametrize("platform, root, error", [
    ("windows", "scripts/posix-smoke", "Windows process-smoke root has no supported runner"),
    *(("linux", f"scripts/smoke{suffix}", "Windows process-smoke root is declared for a non-Windows platform")
      for suffix in (".bat", ".cmd", ".ps1")),
])
def test_process_smoke_requires_a_platform_runner(repo: Path, platform, root, error):
    _add_process_smoke_suite(repo, platform, root)
    assert _catalog_errors(repo) == [f"alpha-process-smoke: {error}: {root}"]


@pytest.mark.parametrize("platform, root, prefix, timeout", [
    ("linux", "scripts/smoke", [], 900),
    ("windows", "scripts/smoke.ps1", ["pwsh.exe", "-NoProfile", "-File"], 12),
])
def test_run_executes_managed_process_smoke(
    repo: Path, monkeypatch, platform, root, prefix, timeout,
):
    command = _add_process_smoke_suite(repo, platform, root)
    report_path = repo / "build/process-execution.json"
    managed = Mock(return_value=subprocess.CompletedProcess([], 0, stdout="ok\n"))
    monkeypatch.setattr(process_smoke, "run_managed_process", managed)
    monkeypatch.setattr(subprocess, "run", Mock(side_effect=AssertionError("bypassed managed process")))
    monkeypatch.setattr(process_smoke.shutil, "which", lambda name: "pwsh.exe")
    options = []
    if platform == "windows":
        options = [
            "--executor", "process-smoke", "--configuration", "Debug", "--process-timeout", str(timeout),
            "--process-log-dir", str(repo / "build/process-logs"),
        ]

    assert _cli(
        repo, "run", "smoke", "--platform", platform, "--capability", "editor",
        "--report-output", str(report_path), *options,
    ) == 0
    managed.assert_called_once()
    assert managed.call_args.args[0] == [*prefix, str(command)]
    kwargs = managed.call_args.kwargs
    assert kwargs["cwd"] == repo
    assert kwargs["check"] is False
    assert kwargs["timeout"] == timeout
    assert kwargs["terminate_timeout_seconds"] == process_smoke.PROCESS_SMOKE_TERMINATE_TIMEOUT_SECONDS
    report = json.loads(report_path.read_text(encoding="utf-8"))
    assert report["kind"] == "termin-test-execution"
    assert report["executor"] == "process-smoke"
    assert report["selected"] == report["executed"] == [{"id": "alpha-process-smoke"}]
    if platform == "windows":
        assert kwargs["env"]["TERMIN_TEST_CONFIGURATION"] == "Debug"
        assert report["details"]["logs"] == {
            "alpha-process-smoke": "build/process-logs/alpha-process-smoke.log"
        }


def test_process_smoke_missing_capability_is_an_explicit_skip(repo: Path) -> None:
    _add_process_smoke_suite(repo, "windows", "scripts/smoke.ps1")
    result = repository_control.run_process_smoke_plan(
        repo, repository_control.load_catalog(repo), "smoke", "windows"
    )
    assert result.exit_code == 0
    assert result.executed == ()
    assert result.skipped == {"alpha-process-smoke": "missing capabilities: editor"}


def test_process_smoke_timeout_cleans_tree_and_retains_log(repo: Path, monkeypatch):
    platform = "windows" if os.name == "nt" else "linux"
    command = _add_process_smoke_suite(repo, platform, "scripts/smoke.py")
    fixture = Path(__file__).with_name("fixtures") / "process_tree_fixture.py"
    command.write_bytes(fixture.read_bytes())
    state_path = repo / "process-tree.json"
    monkeypatch.setenv("TERMIN_PROCESS_TREE_STATE", str(state_path))

    try:
        result = repository_control.run_process_smoke_plan(
            repo, repository_control.load_catalog(repo), "smoke", platform,
            capabilities=("editor",), timeout_seconds=1.0,
        )
        assert result.exit_code == 1
        assert "timed out after 1s" in result.failed["alpha-process-smoke"]
        log_path = repo / result.logs["alpha-process-smoke"]
        assert "PROCESS_TREE_READY" in log_path.read_text(encoding="utf-8")
        if os.name == "posix":
            state = json.loads(state_path.read_text())
            assert not process_group_exists(state["process_group_id"])
    finally:
        if os.name == "posix" and state_path.is_file():
            state = json.loads(state_path.read_text())
            group = state["process_group_id"]
            if group == state["wrapper_pid"] and process_group_exists(group):
                os.killpg(group, signal.SIGKILL)


def test_process_smoke_cleanup_failure_is_reported_and_retained(repo: Path, monkeypatch):
    _add_process_smoke_suite(repo, "linux", "scripts/smoke.py")
    managed = Mock(side_effect=ManagedProcessCleanupError("owned descendant survived"))
    monkeypatch.setattr(process_smoke, "run_managed_process", managed)

    result = repository_control.run_process_smoke_plan(
        repo, repository_control.load_catalog(repo), "smoke", "linux", capabilities=("editor",),
    )
    assert result.exit_code == 1
    assert "managed process cleanup failed" in result.failed["alpha-process-smoke"]
    log_path = repo / result.logs["alpha-process-smoke"]
    assert "owned descendant survived" in log_path.read_text(encoding="utf-8")


@pytest.fixture
def sdk_repo(native_repo: Path) -> Path:
    repo = native_repo
    # Paths deliberately carry no product identity. Only suite metadata determines eligibility.
    with _edit_manifest(repo, repository_control.MODULE_MANIFEST) as modules, _edit_manifest(repo) as tests:
        for suite in tests["suites"]:
            suite["sdk_profiles"] = ["full", "graphics", "core"]
        for module, profiles in (("beta", ["full", "graphics"]), ("gamma", ["full"])):
            (repo / module / "tests").mkdir(parents=True)
            modules["modules"].append({"id": module, "path": module, "kinds": ["native-library"]})
            for executor in ("pytest", "ctest"):
                tests["suites"].append({
                    "id": f"{module}-{executor}", "module": module, "executor": executor,
                    "roots": [f"{module}/tests"], "sdk_profiles": profiles,
                })
    for module in ("alpha", "beta", "gamma"):
        (repo / module / "tests" / f"test_{module}.cpp").touch()
    return repo


@pytest.mark.parametrize("sdk_profile,modules", [
    ("full", {"alpha", "beta", "gamma"}),
    ("graphics", {"alpha", "beta"}),
    ("core", {"alpha"}),
])
def test_sdk_scope_filters_suites_and_keeps_missing_native_coverage_strict(
    sdk_repo: Path, sdk_profile: str, modules: set[str]
) -> None:
    catalog = repository_control.load_catalog(sdk_repo)
    assert repository_control.validate_catalog(sdk_repo, catalog) == []
    plan = repository_control.build_plan(catalog, "pr", "linux", sdk_profile)
    assert plan["sdk_profile"] == sdk_profile
    assert {(suite["module"], suite["executor"]) for suite in plan["suites"]} == {
        (module, executor) for module in modules for executor in ("pytest", "ctest")
    }
    assert all("SDK profile" in suite["reason"] for suite in plan["inapplicable"])

    sources = [f"{module}/tests/test_{module}.cpp" for module in sorted(modules)]
    compiled = [{"file": str(sdk_repo / source)} for source in sources]
    assert repository_control.validate_native_compile_inventory(
        sdk_repo, catalog, compiled, "pr", ("host",), sdk_profile
    ) == []
    assert repository_control.validate_native_compile_inventory(
        sdk_repo, catalog, [], "pr", ("host",), sdk_profile
    ) == [f"native test source is absent from configured CMake graph: {source}" for source in sources]

    payload = {"tests": [_registration(f"{module}_test", module=module) for module in modules]}
    assert repository_control.validate_ctest_inventory(catalog, payload, sdk_profile) == []
    errors = repository_control.validate_ctest_inventory(catalog, {"tests": []}, sdk_profile)
    assert len(errors) == len(modules)
    selection = repository_control.build_ctest_execution_plan(
        catalog, payload, "pr", "linux", ("host",), sdk_profile
    )
    assert selection["sdk_profile"] == sdk_profile
    assert {test["module"] for test in selection["selected"]} == modules


def test_sdk_scope_rejects_unsupported_explicit_pytest_targets(sdk_repo: Path, pytest_runner, capsys):
    args = ("run-selected-pytest", "--sdk-profile", "core", "--")
    target = "alpha/tests/test_alpha.py::test_case"
    assert _cli(sdk_repo, *args, target) == 0
    pytest_runner.assert_called_once()
    assert target in pytest_runner.call_args.args[0]
    pytest_runner.reset_mock()
    for unsupported in ("beta/tests", str(sdk_repo)):
        assert _cli(sdk_repo, *args, unsupported) == 1
        assert "unsupported by SDK profile" in capsys.readouterr().err
    pytest_runner.assert_not_called()


def test_verify_suite_execution_requires_exact_executor_coverage(sdk_repo: Path, pytest_runner, capsys):
    plan = sdk_repo / "plan.json"
    report = sdk_repo / "execution.json"
    # The plan also expects CTest. This report only covers pytest.
    catalog = repository_control.load_catalog(sdk_repo)
    _write_json(plan, repository_control.build_plan(catalog, "pr", "linux", "core"))
    assert _cli(
        sdk_repo, *RUN_PR, "--sdk-profile", "core", "--executor", "pytest", "--report-output", str(report),
    ) == 0
    pytest_runner.assert_called_once()
    assert "alpha/tests" in pytest_runner.call_args.args[0]
    execution = json.loads(report.read_text())
    assert execution["sdk_profile"] == "core"
    assert execution["executed"] == [{"id": "alpha-python"}]
    capsys.readouterr()

    verify = ["verify-suite-execution", "--plan", str(plan), "--manifest", str(report), "--executor", "pytest"]
    assert _cli(sdk_repo, *verify) == 0
    assert json.loads(capsys.readouterr().out)["success"] is True

    execution["executed"] = []
    _write_json(report, execution)
    assert _cli(sdk_repo, *verify) == 1
    assert json.loads(capsys.readouterr().out)["missing"] == ["alpha-python"]


def test_sdk_scope_ctest_commands_require_configured_product_identity(sdk_repo: Path, monkeypatch, capsys):
    build = sdk_repo / "build"
    build.mkdir()
    cache = build / "CMakeCache.txt"
    cache.write_text("TERMIN_SDK_PROFILE:STRING=core\n")
    discover = Mock(return_value=subprocess.CompletedProcess([], 0, stdout='{"tests": []}'))
    monkeypatch.setattr(subprocess, "run", discover)
    args = [
        "ctest-plan", "--build-dir", str(build), "--profile", "pr", "--platform", "linux",
        "--config", "Release", "--json",
    ]
    assert _cli(sdk_repo, *args) == 0
    assert json.loads(capsys.readouterr().out)["sdk_profile"] == "core"
    assert discover.call_args.args[0] == [
        "ctest", "--test-dir", str(build), "-C", "Release", "--show-only=json-v1",
    ]
    discover.reset_mock()
    assert _cli(sdk_repo, *args, "--sdk-profile", "full") == 1
    assert "does not match configured CMake SDK profile" in capsys.readouterr().err
    cache.unlink()
    assert _cli(sdk_repo, *args) == 1
    assert "ERROR:" in capsys.readouterr().err
    discover.assert_not_called()


def test_checkout_suite_owners_and_sdk_profiles(checkout_catalog):
    owners = repository_control._TestOwners(checkout_catalog.suites, "pytest")
    profiles = {
        profile: {suite["id"] for suite in repository_control.build_plan(
            checkout_catalog, "pr", "linux", profile
        )["suites"]}
        for profile in ("full", "graphics", "core")
    }
    portable = {"full", "graphics"}
    for suite, expected, sources in (
        ("termin-build-tools-tests", {"full", "graphics", "core"}, [
            "core/termin-build-tools/tests/test_repository_control.py",
        ]),
        ("graphics-showcase-tests", portable, ["examples/graphics-showcase/tests/test_contract.py"]),
        ("termin-glb-player-window-tests", {"full"}, ["graphics/termin-glb/tests/test_glb_player_window.py"]),
        ("termin-glb-full-integration-tests", {"full"}, [
            "graphics/termin-glb/tests/test_glb_loader.py",
            "graphics/termin-glb/tests/test_glb_native_backend.py",
            "graphics/termin-glb/tests/test_glb_native_reference_models.py",
        ]),
        ("termin-glb-tests", portable, [
            "graphics/termin-glb/tests/test_glb_portable_animation_tracks.py",
            "graphics/termin-glb/tests/test_portable_import_boundary.py",
        ]),
        ("termin-materials-tests", portable, ["graphics/termin-materials/tests/test_shader_parser.py"]),
        ("termin-materials-full-integration-tests", {"full"}, [
            "graphics/termin-materials/tests/test_shader_parser_full_integration.py",
        ]),
    ):
        for source in sources:
            assert (CHECKOUT / source).is_file()
            assert owners.owners(Path(source)) == [suite], source
        assert {profile for profile, suites in profiles.items() if suite in suites} == expected, suite
    glb_player = next(s for s in checkout_catalog.suites if s.id == "termin-glb-player-window-tests")
    assert "window" in glb_player.required_capabilities
