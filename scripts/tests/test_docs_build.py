"""Exercise documentation output selection without a real SDK, MkDocs or network."""

import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest


ROOT = Path(__file__).resolve().parents[2]
pytestmark = pytest.mark.skipif(sys.platform != "linux", reason="Linux documentation tasks")


@pytest.fixture
def checkout(tmp_path):
    root = tmp_path / "source tree"
    scripts = root / "scripts/build"
    scripts.mkdir(parents=True)
    for name in ("docs.sh", "docs.py", "docs_links.py"):
        shutil.copy2(ROOT / "scripts/build" / name, scripts / name)
    data = root / "build-system"
    data.mkdir()
    manifest = {"public_sites": [{"root": "docs"}, {"root": "project/library/docs"}]}
    (data / "docs-publication.json").write_text(json.dumps(manifest), encoding="utf-8")
    (data / "python-docs-lock.txt").write_text("# Exact documentation toolchain. Test\n", encoding="utf-8")
    # A private fake interpreter handles only the commands of an already provisioned venv.
    env = root / "build/python-envs/docs"
    (env / "bin").mkdir(parents=True)
    (env / "pyvenv.cfg").touch()
    shutil.copyfile(data / "python-docs-lock.txt", env / "python-docs-lock.txt")
    python = env / "bin/python"
    python.write_text("""#!/bin/sh
set -eu
case "$*" in
    *"repository_control"*"docs-plan")
        printf 'repository\\tmkdocs.yml\\t.\\nlibrary\\tproject/library/mkdocs.yml\\tlibrary\\n' ;;
    *"repository_control"*"check") ;;
    *"-m mkdocs build --strict"*)
        while [ "$1" != "--site-dir" ]; do shift; done
        mkdir -p "$2/search"
        echo current > "$2/index.html"
        echo 'document.currentScript.catalogue={"pages":[{"path":"","title":"Home","entries":[["","",""]]}]};' > "$2/search/reader.js"
        if [ -f broken ]; then echo '<a href="missing.png">link</a>' >> "$2/index.html"; fi
        case "$2" in
            */library) if [ -f fail ]; then exit 67; fi ;;
            *) if [ ! -f orphan ]; then echo '<a href="library/">Library</a>' >> "$2/index.html"; fi ;;
        esac ;;
    *"-m mkdocs serve"*) printf 'served %s\\n' "$*" ;;
    *) echo "Unexpected command: $*" >&2; exit 92 ;;
esac
""", encoding="utf-8")
    python.chmod(0o755)
    return root


def run(root, *args, **changes):
    env = {k: v for k, v in os.environ.items() if not k.startswith("TERMIN_DOCS_")}
    env["PYTHON_BOOTSTRAP"] = sys.executable
    return subprocess.run(
        [root / "scripts/build/docs.sh", *args], env=dict(env, **changes), cwd=root,
        text=True, capture_output=True, timeout=20,
    )


@pytest.mark.parametrize("variable,command", [
    ("TERMIN_DOCS_SITE", ("build",)),
    ("TERMIN_DOCS_OFFLINE", ("offline",)),
    ("TERMIN_DOCS_ENV", ("setup", "--force")),
])
def test_unowned_directories_are_never_cleared(checkout, variable, command):
    target = checkout / "another project"
    target.mkdir()
    note = target / "keep.txt"
    note.write_text("untouched", encoding="utf-8")
    result = run(checkout, *command, **{variable: str(target)})
    assert result.returncode and "Not a managed" in result.stderr, result
    assert note.read_text(encoding="utf-8") == "untouched"


@pytest.mark.parametrize("path", [".", "..", "docs", "project/library/docs/generated", ".git/test"])
def test_protected_locations_are_rejected_before_creation(checkout, path):
    result = run(checkout, "build", TERMIN_DOCS_SITE=path)
    assert result.returncode and "ERROR:" in result.stderr, result
    assert not (checkout / path / ".termin-docs").exists()


def test_symlink_and_nested_outputs_are_rejected(checkout):
    link = checkout / "alias"
    link.symlink_to(checkout / "uncreated", target_is_directory=True)
    result = run(checkout, "build", TERMIN_DOCS_SITE="alias")
    assert result.returncode and "symlink" in result.stderr, result
    assert link.is_symlink() and not link.exists()
    for prefix, site in [("env", "env"), ("env", "env/site"), ("site/venv", "site")]:
        result = run(checkout, "build", TERMIN_DOCS_ENV=prefix, TERMIN_DOCS_SITE=site)
        assert result.returncode and "overlap" in result.stderr, result


@pytest.mark.parametrize("location", ["_site", "_site/inside", "build", "build/python-envs/docs/snapshot"])
def test_offline_site_may_not_overlap_the_other_outputs(checkout, location):
    result = run(checkout, "offline", TERMIN_DOCS_OFFLINE=location)
    assert result.returncode and "overlap" in result.stderr, result
    assert not (checkout / "build/docs-plan.tsv").exists()


def test_help_and_bad_arguments_do_no_work(checkout):
    for option in ("--help", "--typo"):
        result = run(checkout, "build", option)
        assert result.returncode == (0 if option == "--help" else 2)
        assert not (checkout / "build/docs-plan.tsv").exists()
        assert not (checkout / "_site").exists()


def test_second_site_failure_keeps_the_previous_build(checkout):
    site = checkout / "custom site"
    for attempt in range(2):
        result = run(checkout, "build", TERMIN_DOCS_SITE=str(site))
        assert not result.returncode, result
        assert (site / "library/index.html").read_text(encoding="utf-8") == "current\n"
    old = site / "index.html"
    old.write_text("previous", encoding="utf-8")
    (checkout / "fail").touch()
    result = run(checkout, "build", TERMIN_DOCS_SITE=str(site))
    assert result.returncode and "exit status 67" in result.stderr
    assert old.read_text(encoding="utf-8") == "previous"
    assert not list(checkout.glob(".termin-docs-*-*"))


@pytest.mark.parametrize("failure,expected", [
    ("broken", "missing file missing.png"),
    ("orphan", "unreachable page library/index.html"),
])
def test_broken_link_keeps_the_previous_build(checkout, failure, expected):
    result = run(checkout, "build")
    assert result.returncode == 0, result
    old = checkout / "_site/index.html"
    old.write_text("previous", encoding="utf-8")
    (checkout / failure).touch()
    result = run(checkout, "build")
    assert result.returncode and expected in result.stderr, result
    assert old.read_text(encoding="utf-8") == "previous"


def test_failed_install_restores_the_original_environment(checkout):
    spec = importlib.util.spec_from_file_location("docs_driver", checkout / "scripts/build/docs.py")
    driver = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(driver)
    with pytest.raises(RuntimeError, match="pip failed"):
        with driver.install(driver.ENV, "env"):
            driver.ENV.mkdir()
            (driver.ENV / "partial").touch()
            raise RuntimeError("pip failed")
    assert (driver.ENV / "bin/python").is_file()
    assert not (driver.ENV / "partial").exists()


def test_serve_uses_the_same_interpreter_and_passes_options(checkout):
    result = run(checkout, "serve", "--dev-addr", "127.0.0.1:8001")
    assert not result.returncode and "served -I -m mkdocs serve --dev-addr 127.0.0.1:8001" in result.stdout, result
