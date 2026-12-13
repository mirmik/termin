"""Take a fresh copy from a trusted publication, or inspect a ready directory in place."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile

from docs_sources import validate_members
from . import ROOT


def sites() -> list[str]:
    plan = json.loads((ROOT / "build-system/docs-publication.json").read_bytes())
    return [site["site_path"] for site in plan["public_sites"]]


def fresh_archive() -> Path:
    subprocess.run(["task", "docs:offline"], cwd=ROOT, check=True)
    return ROOT / (os.environ.get("TERMIN_DOCS_OFFLINE") or "build/termin-handbook") / "Termin.zip"


def check_root(root: Path, *, portable: bool) -> None:
    for name in ("index.html", "search/reader.js"):
        if not (root / name).is_file():
            raise ValueError(f"{root}: missing {name}")
    marker = "data-termin-sources=" in (root / "index.html").read_text(encoding="utf-8")
    if marker != (root / "sources/index.html").is_file() or (portable and not marker):
        raise ValueError(f"{root}: expected the offline source index and links to it")


@contextmanager
def edition(path: Path):
    path = path.resolve(strict=True)
    if path.is_dir():
        check_root(path, portable=False)
        yield path
        return

    # In particular, never serve assets from the directory next to the ZIP.
    # A confined browser (e.g. a snap) can have a private /tmp.
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="Книга без сети ", dir=build) as temp:
        with ZipFile(path) as archive:
            validate_members(archive)
            archive.extractall(temp)
        root = Path(temp) / "Termin"
        check_root(root, portable=True)
        yield root


def pages(root: Path) -> list[str]:
    return sorted(
        p.relative_to(root).as_posix() for p in root.rglob("*.html")
        if p.name != "404.html" and p.relative_to(root).parts[0] != "sources"
    )
