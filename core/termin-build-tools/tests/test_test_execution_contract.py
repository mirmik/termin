from __future__ import annotations

import json
from pathlib import Path

import pytest

from termin_build import repository_control
from termin_build.execution_manifest import (
    TestExecutionContractError,
    build_execution_manifest,
    build_expected_manifest,
    validate_expected_manifest,
    verify_execution_manifests,
)


@pytest.fixture
def expected():
    return build_expected_manifest(
        "pr", "linux",
        [
            {"id": "python", "module": "alpha", "executor": "pytest"},
            {"id": "native", "module": "alpha", "executor": "ctest"},
        ],
        [{
            "id": "windows-smoke", "module": "alpha", "executor": "process-smoke",
            "reason": "requires Windows",
        }],
    )


@pytest.fixture
def pytest_manifest(expected):
    return build_execution_manifest(
        expected, "pytest", selected=["python"], executed=["python"], skipped={}, failed={},
    )


def test_expected_fingerprint_covers_suites_and_sdk_profile(expected) -> None:
    suites = expected["suites"]
    inapplicable = expected["inapplicable"]
    assert build_expected_manifest("pr", "linux", suites, inapplicable) == expected
    assert expected["kind"] == "termin-test-expected"
    assert expected["sdk_profile"] == "full"
    assert len(expected["fingerprint"]) == 64

    core = build_expected_manifest("pr", "linux", suites, inapplicable, sdk_profile="core")
    assert core["sdk_profile"] == "core"
    assert core["fingerprint"] != expected["fingerprint"]

    suites[0]["module"] = "other"
    with pytest.raises(TestExecutionContractError, match="fingerprint does not match"):
        validate_expected_manifest(expected)


def test_inapplicable_suite_requires_a_reason(expected) -> None:
    del expected["inapplicable"][0]["reason"]
    with pytest.raises(TestExecutionContractError, match="inapplicable suite windows-smoke reason"):
        build_expected_manifest("pr", "linux", [], expected["inapplicable"])


def test_expected_manifest_requires_current_schema_and_sdk_profile(expected) -> None:
    with pytest.raises(TestExecutionContractError, match="unsupported schema"):
        validate_expected_manifest(expected | {"schema": 1})
    del expected["sdk_profile"]
    with pytest.raises(TestExecutionContractError, match="unsupported SDK profile"):
        validate_expected_manifest(expected)


@pytest.mark.parametrize("changes, error", [
    ({"sdk_profile": "graphics"}, "SDK profile does not match"),
    ({"cancelled": [{"id": "python"}]}, "unknown fields: cancelled"),
], ids=["wrong-sdk", "unknown-outcome"])
def test_verifier_rejects_invalid_execution(expected, pytest_manifest, changes, error) -> None:
    with pytest.raises(TestExecutionContractError, match=error):
        verify_execution_manifests(expected, [pytest_manifest | changes])


def test_verifier_combines_independent_executor_manifests(expected, pytest_manifest) -> None:
    ctest_manifest = build_execution_manifest(
        expected, "ctest", selected=["native"], executed=[],
        skipped={"native": "window capability is unavailable"}, failed={},
    )
    report = verify_execution_manifests(expected, [pytest_manifest, ctest_manifest])

    assert report["success"] is True
    assert report["sdk_profile"] == "full"
    assert report["executed"] == ["python"]
    assert report["skipped"] == [{"id": "native", "reason": "window capability is unavailable"}]
    assert report["missing"] == []
    assert report["inapplicable"] == [
        {"id": "windows-smoke", "executor": "process-smoke", "reason": "requires Windows"}
    ]


def test_verifier_reports_unaccounted_and_unknown_suites(expected) -> None:
    manifest = build_execution_manifest(
        expected, "pytest", selected=["python", "unknown"], executed=["unknown"], skipped={}, failed={},
    )
    report = verify_execution_manifests(expected, [manifest])
    assert report["success"] is False
    assert report["missing"] == ["native", "python"]
    assert report["missing_selected"] == ["native"]
    assert report["unexpected_selected"] == ["unknown"]
    assert report["unexpected_results"] == ["unknown"]


def test_verifier_rejects_even_empty_unknown_executor() -> None:
    expected = build_expected_manifest("pr", "linux", [], [])
    device = build_execution_manifest(
        expected, "device", selected=[], executed=[], skipped={}, failed={},
    )
    report = verify_execution_manifests(expected, [device])
    assert report["success"] is False
    assert report["unexpected_executors"] == ["device"]


@pytest.mark.parametrize("executed, skipped, failed, error", [
    ([], {"python": ""}, {}, "reason must be"),
    (["python"], {}, {"python": "pytest failed"}, "multiple outcomes"),
], ids=["empty-skip-reason", "executed-and-failed"])
def test_execution_outcome_is_unique_and_skip_reason_is_required(
    expected, executed, skipped, failed, error
) -> None:
    with pytest.raises(TestExecutionContractError, match=error):
        build_execution_manifest(
            expected, "pytest", selected=["python"], executed=executed, skipped=skipped, failed=failed,
        )


def test_verify_execution_cli_reports_missing_suite(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], expected, pytest_manifest
) -> None:
    expected_path = tmp_path / "expected.json"
    manifest_path = tmp_path / "pytest.json"
    expected_path.write_text(json.dumps(expected), encoding="utf-8")
    manifest_path.write_text(json.dumps(pytest_manifest), encoding="utf-8")

    result = repository_control.main([
        "--repo-root", str(tmp_path), "verify-execution",
        "--expected", str(expected_path), "--manifest", str(manifest_path),
    ])

    report = json.loads(capsys.readouterr().out)
    assert result == 1
    assert report["kind"] == "termin-test-verification"
    assert report["missing"] == ["native"]
