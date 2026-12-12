"""Exercise the Linux installation in a private filesystem tree."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import shutil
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
    source = tmp_path / "source" / "sdk"
    (source / "bin").mkdir(parents=True)
    for name in ("termin", "termin_editor", "termin_launcher", "termin_python"):
        program = source / "bin" / name
        program.write_text(name)
        program.chmod(0o755)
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

    installer.install(sdk, root)
    assert cli.is_symlink() and cli.read_text() == "termin"
    assert editor.is_symlink() and editor.read_text() == "termin_editor"
    assert "Exec=/opt/termin/bin/termin_launcher %F" in desktop.read_text()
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
