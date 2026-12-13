"""Publish generated files against the last local output of each generator."""

from __future__ import annotations

from contextlib import contextmanager
import hashlib
import json
import logging
import os
from pathlib import Path, PureWindowsPath
import re
import stat
import tempfile

from .project_authoring import AuthoringProject


_log = logging.getLogger(__name__)


class GenerationConflict(FileExistsError):
    """The generator cannot safely replace one or more project files."""

    def __init__(self, conflicts: dict[str, str]):
        self.conflicts = conflicts
        super().__init__("Generation blocked: " + ", ".join(f"{p} ({why})" for p, why in conflicts.items()))


def _digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def _read_registry(path: Path) -> dict:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return {}
    if not isinstance(data, dict) or not all(
        isinstance(entry, dict)
        and isinstance(entry.get("generator"), str) and entry["generator"].strip()
        and isinstance(entry.get("sha256"), str) and re.fullmatch("[0-9a-f]{64}", entry["sha256"])
        for entry in data.values()
    ):
        raise ValueError(f"Invalid generation registry: {path}")
    return data


@contextmanager
def _publication_lock(directory: Path):
    # Lock a persistent file, since the registry itself is replaced by rename.
    # The OS releases the lock even if a generator exits unexpectedly.
    with (directory / "publish.lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt

            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)
        else:
            import fcntl

            fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def _check_path(root: Path, relative: Path) -> Path:
    path = root
    for part in relative.parts:
        path /= part
        if path.is_symlink() or path.is_junction():
            raise ValueError(f"Generated files cannot use linked paths: {path}")
    return path


def _validate_output(relative: Path) -> None:
    if (
        not relative.parts or relative.anchor or PureWindowsPath(relative).drive
        or ".." in relative.parts or "\\" in relative.as_posix()
        or relative.parts[0].lower() in (".git", ".termin")
    ):
        raise ValueError(f"Expected a project-relative output file: {relative}")


class GenerationSession:
    """Stage outputs under .termin and publish them only on explicit commit().

    Use a stable generator name and project-relative output paths. Files written
    alongside a declared output (e.g. .meta) are included in the same check.
    Leaving the context discards any unpublished files.
    """

    def __init__(self, project: AuthoringProject | str | Path, generator: str):
        if not isinstance(generator, str) or not generator.strip():
            raise ValueError("A stable generator name is required")
        root = project.project_root if isinstance(project, AuthoringProject) else Path(project)
        self.root = root.resolve(strict=True)
        self.generator = generator
        self._directory = _check_path(self.root, Path(".termin/generated"))
        self._registry = self._directory / "registry.json"
        self._outputs: set[Path] = set()
        self._stage: Path | None = None
        self._temp = None

    def __enter__(self) -> GenerationSession:
        if self._temp is not None:
            raise RuntimeError("Generation session already active")
        self._directory.mkdir(parents=True, exist_ok=True)
        try:
            with (self._directory / ".gitignore").open("x", encoding="utf-8") as ignore:
                ignore.write("*\n")
        except FileExistsError:
            pass
        try:
            self._initial = _read_registry(self._registry)
        except (OSError, ValueError):
            _log.exception("Could not read generation registry %s", self._registry)
            raise
        self._temp = tempfile.TemporaryDirectory(dir=self._directory)
        self._stage = Path(self._temp.name) / "outputs"
        self._outputs.clear()
        return self

    def __exit__(self, *exc):
        self._stage = None
        self._temp.cleanup()
        self._temp = None

    def output(self, path: str | Path) -> Path:
        """Return a temporary path with the final filename, creating its parents."""
        if self._stage is None:
            raise RuntimeError("Use output() inside a generation session before commit()")
        relative = Path(path)
        _validate_output(relative)
        target = _check_path(self._stage, relative)
        target.parent.mkdir(parents=True, exist_ok=True)
        self._outputs.add(relative)
        return target

    def commit(self) -> list[Path]:
        """Check the complete batch before replacing files. Return changed paths."""
        if self._stage is None or not self._outputs:
            raise RuntimeError("No pending generation outputs")
        try:
            staged = {}
            for path in self._stage.rglob("*"):
                relative = path.relative_to(self._stage)
                _validate_output(relative)
                _check_path(self._stage, relative)
                if path.is_dir():
                    continue
                if not path.is_file():
                    raise ValueError(f"Unexpected generated file: {relative}")
                staged[relative] = _digest(path)
            missing = self._outputs.difference(staged)
            if missing:
                raise FileNotFoundError(f"Missing generated outputs: {sorted(map(str, missing))}")
            with _publication_lock(self._directory):
                return self._publish(staged)
        except GenerationConflict as error:
            _log.error("%s: %s", self.generator, error)
            raise
        except Exception:
            _log.exception("Could not publish generator %r", self.generator)
            raise
        finally:
            self._stage = None

    def _publish(self, staged: dict[Path, str]) -> list[Path]:
        current = _read_registry(self._registry)
        updates = {}
        changes = []
        conflicts = {}
        for relative, digest in sorted(staged.items()):
            key = Path(os.path.normcase(relative)).as_posix()
            target = _check_path(self.root, relative)
            entry = current.get(key)
            if entry and entry["generator"] != self.generator:
                conflicts[key] = f"owned by {entry['generator']}"
                continue
            try:
                mode = target.lstat().st_mode
            except FileNotFoundError:
                actual = None
            else:
                if not stat.S_ISREG(mode):
                    conflicts[key] = "not a regular file"
                    continue
                actual = _digest(target)
            if actual != digest:
                if entry != self._initial.get(key):
                    conflicts[key] = "another generation published during this run"
                elif actual is not None and not entry:
                    conflicts[key] = "unknown origin"
                elif actual is not None and actual != entry["sha256"]:
                    conflicts[key] = "changed since generation"
                else:
                    changes.append(relative)
            updates[key] = {"generator": self.generator, "sha256": digest}
        if conflicts:
            raise GenerationConflict(conflicts)

        updated = current | updates
        pending = Path(self._temp.name) / "registry.json"
        if updated != current:
            pending.write_text(json.dumps(updated, indent=2, sort_keys=True, ensure_ascii=False) + "\n",
                               encoding="utf-8")
        for relative in changes:
            (self.root / relative).parent.mkdir(parents=True, exist_ok=True)
        # Importers may see the payload immediately and need its UUID sidecar.
        changes.sort(key=lambda path: path.suffix != ".meta")
        for relative in changes:
            (self._stage / relative).replace(self.root / relative)
        if updated != current:
            pending.replace(self._registry)
        return [self.root / path for path in changes]
