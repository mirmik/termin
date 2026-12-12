import json
from pathlib import Path
import shutil
import subprocess
import sys


def _check_ownership(root: Path, editor_packages: list[str], sdk_packages: list[str]):
    manifests = root / "build-system"
    manifests.mkdir()
    districts = [
        {"id": "editor", "root": "editor", "packages": editor_packages},
        {"id": "core", "root": "core", "packages": ["termin-base"]},
    ]
    (manifests / "districts.json").write_text(
        json.dumps({"districts": districts, "shared_roots": ["build-system", "scripts"]}),
        encoding="utf-8",
    )
    (manifests / "packages.json").write_text(
        json.dumps({"packages": [{"path": path} for path in sdk_packages]}), encoding="utf-8"
    )
    (root / "core/termin-base").mkdir(parents=True)
    for path in sdk_packages:
        (root / path).mkdir(parents=True)
    scripts = root / "scripts"
    scripts.mkdir(exist_ok=True)
    script = scripts / "check-district-ownership.py"
    shutil.copyfile(Path(__file__).parents[1] / script.name, script)
    return subprocess.run([sys.executable, str(script)], capture_output=True, text=True)


def test_missing_packages_report_full_paths_including_groups(tmp_path):
    result = _check_ownership(tmp_path, [], ["editor/termin-viewer", "editor/group/termin-base"])
    assert result.returncode == 1
    assert "unowned SDK package: editor/termin-viewer" in result.stderr
    assert "unowned SDK package: editor/group/termin-base" in result.stderr


def test_nested_packages_do_not_require_group_or_auxiliary_directory_owners(tmp_path):
    (tmp_path / "editor/tools").mkdir(parents=True)
    result = _check_ownership(tmp_path, ["group/termin-app"], ["editor/group/termin-app", "scripts/tool"])
    assert result.returncode == 0, result.stderr


def test_duplicate_ownership_and_legacy_package_roots_are_still_rejected(tmp_path):
    (tmp_path / "termin-base").mkdir()
    result = _check_ownership(tmp_path, ["termin-base"], ["editor/termin-base"])
    assert result.returncode == 1
    assert "package termin-base is owned by both editor and core" in result.stderr
    assert "legacy package root remains: termin-base" in result.stderr
