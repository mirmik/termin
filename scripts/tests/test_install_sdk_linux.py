"""Exercise the Linux installation in a private filesystem tree."""

from __future__ import annotations

import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
from unittest.mock import patch

import pytest


pytestmark = pytest.mark.skipif(sys.platform != "linux", reason="Linux SDK installer")
SCRIPT = Path(__file__).resolve().parents[1] / "install" / "opt.py"


@pytest.fixture
def installer():
    spec = importlib.util.spec_from_file_location("install_in_test_tree", SCRIPT)
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@pytest.fixture
def sdk(tmp_path):
    source = tmp_path / "source checkout" / "sdk"
    (source / "bin").mkdir(parents=True)
    for name in ("termin", "termin_editor", "termin_launcher", "termin_python"):
        program = source / "bin" / name
        program.write_text(name)
        program.chmod(0o755)
    icon = source / "share/icons/hicolor/256x256/apps/termin-editor-icon.png"
    icon.parent.mkdir(parents=True)
    icon.write_bytes(b"packaged icon")
    return source


@pytest.mark.parametrize(("arg", "expected"), [("--help", 0), ("--bad", 2), ("--rem", 2)])
def test_parse_before_privileges_or_files(installer, capsys, arg, expected):
    with patch("os.geteuid", return_value=1000) as check_uid:
        with pytest.raises(SystemExit) as result:
            installer.main([arg])
    check_uid.assert_not_called()
    assert result.value.code == expected
    output = capsys.readouterr()
    assert "task install:sdk" in output.out + output.err


@pytest.mark.skipif(not shutil.which("rsync"), reason="requires rsync")
def test_install_over_old_launcher_link_then_remove(installer, sdk, tmp_path):
    root = tmp_path / "system root"
    prefix = root / "opt/termin"
    cli = root / "usr/local/bin/termin"
    editor = cli.with_name("termin_editor")
    desktop = root / "usr/share/applications/termin.desktop"
    cli.parent.mkdir(parents=True)
    cli.symlink_to(prefix / "bin/termin_launcher")
    desktop.parent.mkdir(parents=True)
    desktop.write_text(
        "[Desktop Entry]\nName=Termin\nComment=3D Engine and Editor\n"
        "Exec=/opt/termin/bin/termin_launcher %F\nTerminal=false\nType=Application\n"
        "Categories=Development;Graphics;3DGraphics;\nKeywords=3d;editor;engine;cad;\n"
    )

    installer.install(sdk, root)
    assert cli.is_symlink() and cli.read_text() == "termin"
    assert editor.is_symlink() and editor.read_text() == "termin_editor"
    assert "Exec=/opt/termin/bin/termin_launcher %F" in desktop.read_text()
    assert "StartupWMClass=termin\n" in desktop.read_text()
    icon = next(line[5:] for line in desktop.read_text().splitlines() if line.startswith("Icon="))
    assert (root / icon.lstrip("/")).read_bytes() == b"packaged icon"
    (prefix / "old").touch()
    installer.install(sdk, root)
    assert not (prefix / "old").exists()
    assert cli.read_text() == "termin"

    installer.uninstall(root)
    assert not prefix.exists()
    assert not cli.is_symlink()
    assert not editor.is_symlink()
    assert not desktop.exists()
    installer.uninstall(root)


@pytest.mark.skipif(not shutil.which("rsync"), reason="requires rsync")
def test_install_keeps_module_marker_until_copy_is_complete(installer, sdk, tmp_path):
    root = tmp_path / "system root"
    prefix = root / "opt/termin"
    marker = prefix / ".termin-module-sdk-installing"
    source_marker = sdk / marker.name
    source_marker.touch()
    with pytest.raises(RuntimeError, match="incomplete"):
        installer.install(sdk, root)
    assert not prefix.exists()
    source_marker.unlink()
    installer.install(sdk, root)
    run = subprocess.run

    def interrupt_copy(*args, **kwargs):
        assert marker.is_file()
        run(*args, **kwargs)
        assert marker.is_file()  # rsync --delete must preserve it
        raise subprocess.CalledProcessError(1, args[0])

    with patch.object(installer.subprocess, "run", side_effect=interrupt_copy):
        with pytest.raises(subprocess.CalledProcessError):
            installer.install(sdk, root)
    assert marker.is_file()
    installer.install(sdk, root)
    assert not marker.exists()


@pytest.mark.skipif(not shutil.which("rsync"), reason="requires rsync")
@pytest.mark.parametrize("partial", [False, True])
def test_retry_first_install_after_interruption_before_launcher(installer, sdk, tmp_path, partial):
    root = tmp_path / "system root"
    prefix = root / "opt/termin"

    def interrupt_copy(args, **kwargs):
        destination = Path(args[-1])
        if partial:
            (destination / "bin").mkdir()
            (destination / "bin/termin").write_bytes(b"partial")
        raise subprocess.CalledProcessError(1, args)

    with patch.object(installer.subprocess, "run", side_effect=interrupt_copy):
        with pytest.raises(subprocess.CalledProcessError):
            installer.install(sdk, root)
    assert not list(prefix.parent.iterdir())
    assert not (root / "usr/local/bin/termin").is_symlink()
    installer.install(sdk, root)
    assert (root / "usr/local/bin/termin").read_text() == "termin"
    assert not (prefix / installer.MODULE_INSTALL_MARKER).exists()


@pytest.mark.skipif(not shutil.which("rsync"), reason="requires rsync")
@pytest.mark.parametrize("updating", [False, True])
def test_install_detects_sdk_replacement_during_copy(installer, sdk, tmp_path, updating):
    root = tmp_path / "system root"
    header = sdk / "include/termin_modules/sdk_header_id.h"
    header.parent.mkdir(parents=True)
    header.write_text("first SDK")
    if updating:
        installer.install(sdk, root)
    run = subprocess.run

    def replace_source(*args, **kwargs):
        run(*args, **kwargs)
        header.write_text("second SDK")

    with patch.object(installer.subprocess, "run", side_effect=replace_source):
        with pytest.raises(RuntimeError, match="SDK headers changed"):
            installer.install(sdk, root)
    if updating:
        assert (root / "opt/termin/.termin-module-sdk-installing").is_file()
    else:
        assert not (root / "opt/termin").exists()
        assert not (root / "usr/local/bin/termin").is_symlink()


def test_bindings_marks_live_prefix_during_staged_install(tmp_path):
    # CMake installs to staging on Linux. Observe the actual destination at
    # each sync, including failure after headers but before the last library.
    prefix = tmp_path / "live sdk"
    marker = prefix / ".termin-module-sdk-installing"
    tools = tmp_path / "tools"
    tools.mkdir()
    for name, body in {
        "cmake": 'if [ "$1" = --install ]; then mkdir -p "$4/bin" "$4/include" "$4/lib"; fi',
        "rsync": (
            'test -f "$SDK_PREFIX/.termin-module-sdk-installing" || exit 20\n'
            'for dest do :; done\n'
            'if [ "$STOP" = yes ] && [ "$dest" = "$SDK_PREFIX/lib/" ]; then exit 21; fi'
        ),
    }.items():
        program = tools / name
        program.write_text("#!/bin/sh\n" + body + "\n")
        program.chmod(0o755)
    env = {
        "PATH": f"{tools}:{os.defpath}", "SDK_PREFIX": str(prefix),
        "BUILD_DIR": str(tmp_path / "build"), "PYTHON_BIN": "/bin/true",
    }
    script = SCRIPT.parents[1] / "build/bindings.sh"
    failed = subprocess.run(["bash", script], env={**env, "STOP": "yes"}, check=False)
    assert failed.returncode == 21 and marker.is_file()
    subprocess.run(["bash", script], env=env, check=True)
    assert not marker.exists()


def test_user_desktop_follows_checkout_without_root_or_copy(installer, sdk, tmp_path, monkeypatch):
    data_home = tmp_path / "data"
    monkeypatch.setenv("XDG_DATA_HOME", str(data_home))
    monkeypatch.setattr(installer, "__file__", str(sdk.parent / "scripts/install/opt.py"))
    desktop = data_home / "applications/termin.desktop"
    with patch("os.geteuid", return_value=1000):
        assert installer.main(["--user-desktop"]) == 0
        assert installer.main(["--user-desktop"]) == 0
        entry = desktop.read_text()
        assert f'Exec="{sdk}/bin/termin_launcher" %F\n' in entry
        assert f"Icon={sdk}/{installer.ICON}\n" in entry
        assert f"StartupWMClass={desktop.stem}\n" in entry
        assert installer.main(["--user-desktop", "--remove"]) == 0
    assert not desktop.exists()
    assert (sdk / "bin/termin_launcher").is_file()


def test_user_desktop_protects_existing_entry(installer, sdk, tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_DATA_HOME", str(tmp_path))
    desktop = tmp_path / "applications/termin.desktop"
    desktop.parent.mkdir()
    desktop.write_text("custom")
    for remove in (False, True):
        with pytest.raises(RuntimeError, match="unrelated desktop entry"):
            installer.user_desktop(sdk, remove=remove)
        assert desktop.read_text() == "custom"


def test_missing_icon_does_not_publish_entry(installer, sdk, tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_DATA_HOME", str(tmp_path))
    (sdk / installer.ICON).unlink()
    with pytest.raises(RuntimeError, match="missing application icon"):
        installer.install(sdk, tmp_path)
    with pytest.raises(RuntimeError, match="missing application icon"):
        installer.user_desktop(sdk, remove=False)
    assert not (tmp_path / "applications/termin.desktop").exists()
    assert not (tmp_path / "opt").exists()


def test_refuse_incomplete_sdk_before_modifying_old_install(installer, sdk, tmp_path):
    root = tmp_path / "system"
    prefix = root / "opt/termin"
    prefix.mkdir(parents=True)
    saved = prefix / "saved"
    saved.write_text("unchanged")
    (sdk / "bin/termin").unlink()
    with pytest.raises(RuntimeError, match="bin/termin"):
        installer.install(sdk, root)
    assert saved.read_text() == "unchanged"


@pytest.mark.parametrize("kind", ["file", "link", "desktop", "prefix", "directory"])
def test_do_not_replace_or_remove_an_unrelated_path(installer, sdk, tmp_path, kind):
    root = tmp_path / "system"
    targets = {
        "file": "usr/local/bin/termin",
        "link": "usr/local/bin/termin_editor",
        "desktop": "usr/share/applications/termin.desktop",
        "prefix": "opt/termin",
        "directory": "opt/termin/notes.txt",
    }
    foreign = root / targets[kind]
    foreign.parent.mkdir(parents=True)
    if kind == "link":
        foreign.symlink_to("/another/program")
    elif kind == "prefix":
        foreign.symlink_to(sdk, target_is_directory=True)
    else:
        foreign.write_text("some other program")
    for action in (lambda: installer.install(sdk, root), lambda: installer.uninstall(root)):
        with pytest.raises(RuntimeError, match="refusing"):
            action()
        if kind in {"link", "prefix"}:
            assert foreign.is_symlink()
        else:
            assert foreign.read_text() == "some other program"
        assert not (root / "opt/termin/bin").is_dir() or kind == "prefix"
