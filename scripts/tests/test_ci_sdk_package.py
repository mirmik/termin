"""Run the Linux SDK wrapper in a disposable tree, without Git or network writes."""

import hashlib
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import zipfile

import pytest
import yaml


ROOT = Path(__file__).resolve().parents[2]
VERIFY = ROOT / "scripts" / "ci" / "verify-sdk-release.py"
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
    shutil.copyfile(VERIFY, script.with_name(VERIFY.name))
    tools = tmp_path / "tools"
    # No real git, gh, repository or SDK lives here. Record attempted writes.
    _tool(tools / "git", """
case "$3" in
  rev-parse) echo test-commit ;;
  remote)
    test "$*" = "-C $LOG remote get-url --push --all origin"
    cat "$LOG/origin" ;;
  tag|push) echo "$*" >> "$LOG/writes" ;;
  *) echo "unexpected git call: $*" >&2; exit 92 ;;
esac
""")
    (tmp_path / "origin").write_text("git@github.com:mirmik/termin.git\n")
    _tool(tools / "gh", 'echo "$*" >> "$LOG/writes"')
    sdk = tmp_path / "SDK staged"
    _tool(sdk / "bin" / "termin_python", f"""
if [ "$1" != -m ]; then exec {shlex.quote(sys.executable)} "$@"; fi
printf "%s\\n" "$@" > "$LOG/package"
""")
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
    result = run("--build-wheels", "--package-only")
    assert result.returncode == 0, result.stderr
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
    assert args[args.index("--channel") + 1] == "latest-ci"
    assert not (tmp_path / "writes").exists()
    assert not (tmp_path / "wheels").exists()


def _pair(tmp_path, platform="linux-x86_64", channel="local", **override):
    dest = tmp_path / "result"
    dest.mkdir(exist_ok=True)
    stem = f"termin-sdk-{platform}-py314t-{channel}"
    windows = platform == "windows-x86_64"
    archive = dest / (stem + (".zip" if windows else ".tar.zst"))
    manifest = json.dumps({
        "schema": 1, "name": "termin-sdk", "channel": channel, "profile_id": "full",
        "repository": "mirmik/termin", "sha": "test-commit", "platform": platform,
        "asset": archive.name, "python": "py314t", **override,
    })
    if windows:
        with zipfile.ZipFile(archive, "w") as package:
            package.writestr("manifest.json", manifest)
    else:
        (tmp_path / "manifest.json").write_text(manifest, encoding="utf-8")
        subprocess.run(["tar", "--zstd", "-cf", archive, "-C", tmp_path, "manifest.json"], check=True)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    checksum = dest / (stem + ".sha256")
    checksum.write_text(f"{digest}  {archive.name}\n", encoding="utf-8")
    return checksum


@pytest.mark.parametrize("tag", ["sdk-latest-ci", "SDK-LATEST-CI"])
def test_local_upload_cannot_touch_the_shared_tag(isolated, tmp_path, tag):
    _, run = isolated
    result = run("--tag", tag)
    assert result.returncode != 0 and "reserved" in result.stderr
    assert not (tmp_path / "package").exists()
    assert not (tmp_path / "writes").exists()


@pytest.mark.parametrize("url", [
    "https://github.com/other/termin.git",
    "git@github.com:mirmik/termin\nhttps://github.com/mirror/termin",
    "ssh://git@other.example/mirmik/termin.git",
])
def test_local_upload_requires_matching_single_push_url(isolated, tmp_path, url):
    _, run = isolated
    (tmp_path / "origin").write_text(url)
    result = run("--build-wheels")
    assert result.returncode != 0 and "origin" in result.stderr
    assert not (tmp_path / "wheels").exists()
    assert not (tmp_path / "writes").exists()


@pytest.mark.parametrize("invalid", ["incomplete", "profile", "revision", "digest"])
def test_local_upload_checks_the_archive_before_any_write(isolated, tmp_path, invalid):
    _, run = isolated
    checksum = _pair(tmp_path, **{
        "profile": {"profile_id": "core"}, "revision": {"sha": "wrong"}
    }.get(invalid, {}))
    if invalid == "incomplete":
        checksum.unlink()
    if invalid == "digest":
        checksum.write_text("invalid")
    result = run()
    assert result.returncode != 0 and "SDK release verification failed" in result.stderr
    assert not (tmp_path / "writes").exists()


def test_local_upload_only_writes_a_separate_linux_release(isolated, tmp_path):
    _, run = isolated
    checksum = _pair(tmp_path)
    result = run()
    assert result.returncode == 0, result.stderr
    args = (tmp_path / "package").read_text().splitlines()
    assert args[args.index("--channel") + 1] == "local"
    writes = (tmp_path / "writes").read_text()
    assert "push origin refs/tags/sdk-linux-local" in writes
    assert "release upload sdk-linux-local" in writes and checksum.name in writes
    assert "latest-ci" not in writes


def test_paired_release_requires_both_platforms_at_the_same_commit(tmp_path):
    def verify():
        return subprocess.run(
            [sys.executable, str(VERIFY), str(tmp_path / "result"), "--channel", "latest-ci",
             "--repository", "mirmik/termin", "--sha", "test-commit"],
            capture_output=True, text=True, check=False,
        )

    _pair(tmp_path, channel="latest-ci")
    assert verify().returncode != 0
    _pair(tmp_path, "windows-x86_64", "latest-ci", sha="old")
    assert "expected sha=" in verify().stderr
    _pair(tmp_path, "windows-x86_64", "latest-ci", profile_id="graphics")
    assert "expected profile_id=" in verify().stderr
    _pair(tmp_path, "windows-x86_64", "latest-ci")
    result = verify()
    assert result.returncode == 0, result.stderr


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
