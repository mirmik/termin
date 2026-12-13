"""Run the Linux SDK wrapper in a disposable tree, without Git or network writes."""

from pathlib import Path
import shutil
import subprocess
import sys

import pytest
import yaml


ROOT = Path(__file__).resolve().parents[2]
pytestmark = pytest.mark.skipif(sys.platform != "linux", reason="Linux SDK publication wrapper")


def test_local_task_has_no_publication_step():
    tasks = yaml.safe_load((ROOT / "taskfiles/distribution.yml").read_text())["tasks"]
    assert tasks["package:sdk"]["cmds"] == [
        "./scripts/ci/publish-sdk.sh --package-only {{.CLI_ARGS}}"
    ]


def _tool(path, script):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/bin/sh\nset -eu\n" + script + "\n", encoding="utf-8")
    path.chmod(0o755)


@pytest.fixture
def isolated(tmp_path):
    script = tmp_path / "scripts" / "ci" / "publish-sdk.sh"
    script.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / "scripts" / "ci" / script.name, script)
    tools = tmp_path / "tools"
    # No real git, gh, repository or SDK lives here. Only read-only Git calls may succeed.
    _tool(tools / "git", """
case "$3" in
  rev-parse) echo test-commit ;;
  *) echo "unexpected git call: $*" >&2; exit 92 ;;
esac
""")
    _tool(tools / "gh", 'echo "unexpected gh call: $*" >&2; exit 93')
    sdk = tmp_path / "SDK staged"
    _tool(sdk / "bin" / "termin_python", 'printf "%s\\n" "$@" > "$LOG/package"')
    _tool(tmp_path / "scripts" / "build" / "wheels.sh", """
printf '%s\\n' "${SDK_PREFIX-}" "$@" > "$LOG/wheels"
""")
    env = {"PATH": f"{tools}:/usr/bin:/bin", "LOG": str(tmp_path),
           "WHEEL_DIR": str(tmp_path / "unrelated wheels")}

    def run(*options):
        return subprocess.run(
            ["/bin/bash", str(script), "--sdk", sdk.name, "--publish-dir", "result", *options],
            cwd=tmp_path, env=env, capture_output=True, text=True, check=False,
        )

    return sdk, run


def test_rebuild_uses_the_selected_installation(isolated, tmp_path):
    sdk, run = isolated
    result = run("--build-wheels")
    # The first attempt to move a tag must stop this simulated publication.
    assert result.returncode == 92, result.stderr
    assert "unexpected git call" in result.stderr
    assert (tmp_path / "wheels").read_text().splitlines() == [
        str(sdk), "--wheel-dir", str(sdk / "wheels")
    ]


def test_package_only_stops_before_tag_or_release(isolated, tmp_path):
    sdk, run = isolated
    result = run("--package-only")
    assert result.returncode == 0, result.stderr
    args = (tmp_path / "package").read_text().splitlines()
    assert args[:3] == ["-m", "termin_build.sdk_release", "package"]
    assert args[args.index("--sdk-prefix") + 1] == str(sdk)
    assert args[args.index("--output-dir") + 1] == str(tmp_path / "result")
    assert not (tmp_path / "wheels").exists()


def test_package_only_rejects_downstream_trigger(isolated, tmp_path):
    _, run = isolated
    result = run("--package-only", "--trigger-diffusion-editor")
    assert result.returncode != 0
    assert "--trigger-diffusion-editor requires publishing" in result.stderr
    assert not (tmp_path / "package").exists()


def test_output_inside_sdk_rejected_before_rebuilding_wheels(isolated, tmp_path):
    sdk, run = isolated
    (tmp_path / "redirect").symlink_to(sdk, target_is_directory=True)
    result = run("--build-wheels", "--publish-dir", "redirect/output")
    assert result.returncode != 0
    assert "--publish-dir" in result.stderr
    assert not (sdk / "output").exists()
    assert not (tmp_path / "wheels").exists()
