import json
from pathlib import Path
import subprocess
import sys

import pytest

from termin_modules import ModuleEnvironment, ModuleRuntime, ModuleState, PythonModuleBackend


def _distribution(root: Path, version: str) -> None:
    directory = root / "termin_requirement_probe-1.0.dist-info"
    directory.mkdir(exist_ok=True)
    (directory / "METADATA").write_text(
        f"Metadata-Version: 2.1\nName: termin-requirement-probe\nVersion: {version}\n",
        encoding="utf-8",
    )


def _runtime(root: Path, requirements: list[str], *, allow_install: bool = False) -> ModuleRuntime:
    (root / "requirement_owner.py").write_text(
        "from pathlib import Path\nPath(__file__).with_suffix('.imported').touch()\n",
        encoding="utf-8",
    )
    (root / "owner.pymodule").write_text(
        json.dumps({"packages": ["requirement_owner"], "requirements": requirements}),
        encoding="utf-8",
    )
    environment = ModuleEnvironment()
    environment.project_root = str(root)
    environment.use_project_venv = False
    environment.allow_python_package_install = allow_install
    # Never point the simulated installer at a working Python environment.
    environment.python_executable = str(root / "test-installer")
    runtime = ModuleRuntime()
    runtime.set_environment(environment)
    runtime.register_python_backend(PythonModuleBackend())
    assert runtime.discover(root), runtime.last_error
    return runtime


def test_module_accepts_matching_versions_and_skips_inactive_markers(tmp_path: Path) -> None:
    _distribution(tmp_path, "1.5+sdk123")
    runtime = _runtime(tmp_path, [
        "termin-requirement-probe",
        "termin_requirement_probe >= 1.4, < 2",
        "termin-requirement-probe==1.5",
        'termin-absent-probe==99; python_version < "2"',
    ])
    try:
        assert runtime.load_all(), runtime.last_error
        assert runtime.find("owner").state == ModuleState.Loaded
        assert "requirement_owner" in sys.modules
    finally:
        assert runtime.shutdown()


@pytest.mark.parametrize(("specification", "reason"), [
    ("termin-requirement-probe==9999.0", "installed 1.5"),
    ("termin-requirement-probe!=1.5", "installed 1.5"),
    ("termin-absent-probe>=1", "not installed"),
    ("termin-requirement-probe=>1", "Invalid Python requirement"),
    ("termin-requirement-probe[feature]", "extras"),
    ("termin-requirement-probe @ file:///example.whl", "direct URLs"),
])
def test_unsatisfied_requirement_prevents_import(tmp_path: Path, specification: str, reason: str) -> None:
    _distribution(tmp_path, "1.5")
    runtime = _runtime(tmp_path, [specification])
    try:
        assert not runtime.load_all()
        assert runtime.find("owner").state == ModuleState.Failed
        assert specification in runtime.last_error
        assert reason in runtime.last_error
        assert not (tmp_path / "requirement_owner.imported").exists()
    finally:
        assert runtime.shutdown()


@pytest.mark.parametrize("installed", ["1.5", "2.0", "3.0"])
def test_module_rechecks_all_requirements_after_install(tmp_path: Path, monkeypatch, installed: str) -> None:
    _distribution(tmp_path, "1.5")
    calls = []

    def install(args, **kwargs):
        calls.append(args)
        _distribution(tmp_path, installed)
        return subprocess.CompletedProcess(args, 0, stdout="simulated pip output")

    monkeypatch.setattr(subprocess, "run", install)
    constraints = ["termin-requirement-probe>=2", "termin_requirement_probe<3"]
    runtime = _runtime(tmp_path, constraints, allow_install=True)
    try:
        assert runtime.load_all() == (installed == "2.0")
        assert calls == [[str(tmp_path / "test-installer"), "-m", "pip", "install", *constraints]]
        assert runtime.find("owner").diagnostics == "simulated pip output"
        assert (tmp_path / "requirement_owner.imported").exists() == (installed == "2.0")
        if installed != "2.0":
            assert "after install" in runtime.last_error
            assert f"installed {installed}" in runtime.last_error
    finally:
        assert runtime.shutdown()
