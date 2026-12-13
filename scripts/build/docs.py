"""Build the public documentation in a disposable tree and install it on success."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "build-system/python-docs-lock.txt"
ENV = ROOT / "build/python-envs/docs"
SITE = ROOT / "_site"
OWNER = ".termin-docs"


def destination(variable: str, default: Path) -> Path:
    raw = Path(os.environ.get(variable) or default)
    if raw.is_symlink():
        raise ValueError(f"{variable} must not be a symlink: {raw}")
    path = raw.resolve()
    if path == ROOT or path in ROOT.parents or path == Path.home():
        raise ValueError(f"Refusing to use {variable}={path}")
    if path.is_relative_to(ROOT / ".git"):
        raise ValueError(f"{variable} points inside Git metadata: {path}")
    for site in json.loads((ROOT / "build-system/docs-publication.json").read_bytes())["public_sites"]:
        source = (ROOT / site["root"]).resolve()
        if path.is_relative_to(source) or source.is_relative_to(path):
            raise ValueError(f"{variable} overlaps the documentation source {source}")
    return path


def legacy_tree(path: Path, kind: str) -> bool:
    # Only the previous two default outputs can predate our ownership markers.
    if kind == "env" and path == ENV:
        stamp = path / LOCK.name
        return (path / "pyvenv.cfg").is_file() and stamp.is_file() and stamp.read_bytes().startswith(
            b"# Exact documentation toolchain."
        )
    if kind == "site" and path == SITE:
        index = path / "index.html"
        return (index.is_file() and (path / "search/search_index.json").is_file()
                and 'rel="canonical" href="https://mirmik.github.io/termin/"' in index.read_text(encoding="utf-8")
                and (path / "assets/javascripts").is_dir())
    return False


def check_output(path: Path, kind: str) -> None:
    if path.is_symlink():
        raise ValueError(f"Refusing to replace symlink: {path}")
    if not path.exists():
        return
    if not path.is_dir() or (path / ".git").exists():
        raise ValueError(f"Refusing to replace {path}")
    if not any(path.iterdir()):
        return
    marker = path / OWNER
    if marker.is_file() and not marker.is_symlink() and marker.read_bytes() == kind.encode():
        return
    if not marker.exists() and legacy_tree(path, kind):
        return
    raise ValueError(f"Not a managed Termin docs {kind} directory: {path}. Select a new or empty directory.")


@contextmanager
def install(path: Path, kind: str):
    """Retain the previous tree until the new one has been installed successfully."""
    check_output(path, kind)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".termin-docs-swap-", dir=path.parent) as temp:
        old = Path(temp) / "previous"
        if path.exists():
            path.rename(old)
        try:
            yield
            (path / OWNER).write_text(kind, encoding="utf-8")
        except BaseException:
            if path.exists():
                path.rename(Path(temp) / "incomplete")
            if old.exists():
                old.rename(path)
            raise


def setup(env: Path, force: bool) -> Path:
    python = env / "bin/python"
    stamp = env / LOCK.name
    check_output(env, "env")
    if not force and python.is_file() and stamp.is_file() and LOCK.read_bytes() == stamp.read_bytes():
        print(f"Documentation environment is up to date: {env}")
        return python
    if Path(sys.prefix).resolve().is_relative_to(env):
        raise ValueError("Choose a bootstrap Python outside the environment being replaced")
    print(f"Creating documentation environment: {env}")
    # venv entry points embed absolute paths, so the new environment is built in place.
    with install(env, "env"):
        subprocess.run([sys.executable, "-I", "-m", "venv", env], check=True)
        subprocess.run([python, "-I", "-m", "pip", "install", "--no-deps", "--requirement", LOCK], check=True)
        subprocess.run([python, "-I", "-m", "mkdocs", "--version"], check=True)
        stamp.write_bytes(LOCK.read_bytes())
    return python


def publication_plan(python: Path) -> list[tuple[str, str, str]]:
    command = [python, "-m", "termin_build.repository_control", "--repo-root", ROOT]
    env = dict(os.environ, PYTHONPATH=str(ROOT / "core/termin-build-tools"))
    subprocess.run([*command, "check"], env=env, check=True)
    plan = subprocess.check_output([*command, "docs-plan"], env=env, text=True)
    rows = []
    for line in plan.splitlines():
        module, config, directory = line.split("\t")
        if not all((module, config, directory)) or Path(directory).is_absolute() or ".." in Path(directory).parts:
            raise ValueError(f"Invalid documentation plan entry: {line!r}")
        rows.append((module, config, directory))
    if not rows or rows[0][2] != ".":
        raise ValueError("The documentation plan must start with the root portal")
    (ROOT / "build/docs-plan.tsv").write_text(plan, encoding="utf-8")
    return rows


def build(python: Path, site: Path) -> None:
    # The driver runs with -I. Import helpers only from the repository's build scripts.
    sys.path.insert(0, str(ROOT / "scripts/build"))
    from docs_links import Publication

    rows = publication_plan(python)
    site.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".termin-docs-build-", dir=site.parent) as temp:
        stage = Path(temp) / "site"
        for module, config, directory in rows:
            print(f"=== Building {module} docs ===", flush=True)
            subprocess.run(
                [python, "-I", "-m", "mkdocs", "build", "--strict",
                 "--config-file", ROOT / config, "--site-dir", stage / directory],
                env=dict(os.environ, TERMIN_DOCS_CATALOGUES=json.dumps([
                    os.path.relpath(target, directory) for _, _, target in rows
                ])),
                check=True,
            )
        Publication(stage, ROOT).assemble([directory for _, _, directory in rows])
        with install(site, "site"):
            stage.rename(site)
    print(f"Documentation site built at: {site}")


def main(action: str, args: list[str]) -> None:
    if action not in {"build", "setup", "serve"}:
        raise ValueError(f"Unknown docs task: {action}")
    force = False
    if action != "serve":
        parser = argparse.ArgumentParser(prog=f"task docs:{action} --", allow_abbrev=False)
        if action == "setup":
            parser.add_argument("--force", "-f", action="store_true", help="recreate the pinned environment")
        options = parser.parse_args(args)
        force = action == "setup" and options.force

    env = destination("TERMIN_DOCS_ENV", ENV)
    site = destination("TERMIN_DOCS_SITE", SITE)
    if env.is_relative_to(site) or site.is_relative_to(env):
        raise ValueError(f"Documentation environment and site overlap: {env}, {site}")
    (ROOT / "build").mkdir(exist_ok=True)
    with (ROOT / "build/docs.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if action == "build":
            check_output(site, "site")
        python = setup(env, force)
        if action == "build":
            build(python, site)
    if action == "serve":
        os.execv(python, [str(python), "-I", "-m", "mkdocs", "serve", *args])


if __name__ == "__main__":
    try:
        main(sys.argv[1], sys.argv[2:])
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"ERROR: {error}")
