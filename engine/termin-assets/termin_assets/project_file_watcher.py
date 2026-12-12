"""
Project file watching system with pluggable file pre-loaders.

Provides centralized file watching for the editor with support for
different file types via FilePreLoader implementations.

PreLoaders don't parse files - they only:
- Determine file type
- Read UUID if possible (currently only .material files)
- Read file content (to avoid re-reading)
- Pass data to ResourceManager which creates/finds Asset and calls Asset.ensure_loaded()
"""

from __future__ import annotations

import os
import threading
import time
from abc import ABC, abstractmethod
from pathlib import Path
from collections.abc import Iterable
from typing import TYPE_CHECKING, Callable, Dict, Protocol, Set, runtime_checkable

from termin.base import log
from termin_assets.preload import AssetRegistration, FileReloadStatus, PreLoadResult
from termin_assets.spec_file import get_uuid_from_spec, read_spec_file, write_spec_file

if TYPE_CHECKING:
    from termin_assets.catalog import AssetCatalog

# Debounce delay in seconds
DEBOUNCE_DELAY_S = 0.3


@runtime_checkable
class _ResourceFileUnregisterer(Protocol):
    def unregister_file(
        self,
        result: PreLoadResult,
        registration: AssetRegistration | None = None,
    ) -> bool:
        ...


class FilePreLoader(ABC):
    """
    Abstract base class for file pre-loaders.

    PreLoaders detect file type, read UUID if possible, and pass
    data to ResourceManager. Actual parsing is done by Asset._load().
    """

    def __init__(
        self,
        resource_manager: object,
        on_resource_reloaded: Callable[[str, str], None] | None = None,
    ):
        self._resource_manager = resource_manager
        self._on_resource_reloaded = on_resource_reloaded
        # file_path -> canonical resource identifiers created from this file.
        # Plugin-backed assets store UUIDs; module processors store module ids.
        self._file_to_resources: Dict[str, Set[str]] = {}
        self._file_to_preload_result: Dict[str, PreLoadResult] = {}
        self._file_to_registrations: Dict[str, Set[AssetRegistration]] = {}
        self._project_root: str | None = None

    def set_project_root(self, project_root: str | None) -> None:
        self._project_root = project_root

    @property
    def priority(self) -> int:
        """
        Loading priority. Lower values are loaded first.

        Default priorities:
        - 0: shaders (no dependencies)
        - 10: textures (no dependencies)
        - 20: materials (depend on shaders, textures)
        - 30: other assets
        """
        return 30

    @property
    @abstractmethod
    def extensions(self) -> Set[str]:
        """
        Set of file extensions this pre-loader handles.
        Extensions include the dot, e.g., {'.material', '.shader'}.
        """
        ...

    @property
    @abstractmethod
    def resource_type(self) -> str:
        """
        Resource type name (e.g., 'material', 'shader', 'texture').
        """
        ...

    def preload(self, path: str) -> PreLoadResult | None:
        """
        Pre-load a file: read content, extract UUID if possible.

        Args:
            path: Path to the file

        Returns:
            PreLoadResult with file data, or None if not implemented.

        Note:
            Default returns None. Subclasses that use new PreLoadResult-based
            registration should override this. Legacy processors can override
            on_file_added/on_file_changed directly.
        """
        return None

    # --- Spec file helpers ---

    @staticmethod
    def read_spec_file(path: str) -> dict | None:
        """Compatibility wrapper for termin_assets.read_spec_file."""
        return read_spec_file(path)

    @staticmethod
    def write_spec_file(path: str, data: dict) -> bool:
        """Compatibility wrapper for termin_assets.write_spec_file."""
        return write_spec_file(path, data)

    @staticmethod
    def get_uuid_from_spec(path: str) -> str | None:
        """Compatibility wrapper for termin_assets.get_uuid_from_spec."""
        return get_uuid_from_spec(path)

    def on_file_added(self, path: str) -> bool | None:
        """
        Called when a new file is detected.
        Pre-loads the file and registers with ResourceManager.
        """
        result = self.preload(path)
        if result is None:
            log.warn(f"[FilePreLoader] preload returned None for {path}")
            return False

        registration = self._resource_manager.register_file(result)
        if registration is None:
            log.error(f"[FilePreLoader] Resource registration failed for added file: {path}")
            return False

        self._file_to_resources[path] = {registration.uuid}
        self._file_to_registrations[path] = {registration}
        self._file_to_preload_result[path] = result

        self._notify_reloaded(registration.name)
        return True

    def on_initial_file_added(self, path: str) -> bool | None:
        """
        Called while an existing project tree is scanned.

        Most processors should treat initial scan the same as a created file.
        Processors that keep dirty state can override this to avoid marking all
        existing project files as changed when the watcher starts.
        """
        return self.on_file_added(path)

    def on_file_changed(self, path: str) -> bool | None:
        """
        Called when an existing file is modified.
        Reloads a registered file or attempts first registration if none succeeded.
        """
        registrations = self._file_to_registrations.get(path)
        if not registrations:
            return self.on_file_added(path)
        if len(registrations) != 1:
            log.error(f"[FilePreLoader] Ambiguous canonical registration for changed file: {path}")
            return False

        result = self.preload(path)
        if result is None:
            log.warn(f"[FilePreLoader] preload returned None for changed file: {path}")
            return False
        registration = next(iter(registrations))

        status = self._resource_manager.reload_file_status(result, registration)
        if status is FileReloadStatus.FAILED:
            log.error(f"[FilePreLoader] Resource reload failed for changed file: {path}")
            return False
        self._file_to_preload_result[path] = result

        if status is FileReloadStatus.RELOADED:
            self._notify_reloaded(registration.name)
        return True

    def on_file_removed(self, path: str) -> None:
        """
        Called when a file is deleted.
        Cleans up tracking.
        """
        result = self._file_to_preload_result.pop(path, None)
        registrations = self._file_to_registrations.pop(path, set())
        if result is not None:
            if isinstance(self._resource_manager, _ResourceFileUnregisterer):
                for registration in registrations:
                    if not self._resource_manager.unregister_file(result, registration):
                        log.error(
                            f"[FilePreLoader] Resource unregister failed for "
                            f"{registration.type_id} UUID '{registration.uuid}' from {path}"
                        )
            else:
                log.error(
                    f"[FilePreLoader] Resource manager does not support unregister_file for {path}"
                )

        self._file_to_resources.pop(path, None)

    def on_spec_changed(self, spec_path: str, resource_path: str) -> bool | None:
        """
        Called when a .meta file for a resource changes.
        Triggers reload of the main resource.
        """
        if os.path.exists(resource_path):
            return self.on_file_changed(resource_path)
        return None

    def get_file_count(self) -> int:
        """Returns number of tracked files."""
        return len(self._file_to_resources)

    def get_resource_count(self) -> int:
        """Returns total number of resources created from tracked files."""
        return sum(len(names) for names in self._file_to_resources.values())

    def get_tracked_files(self) -> Dict[str, Set[str]]:
        """Returns copy of file -> resources mapping."""
        return {path: names.copy() for path, names in self._file_to_resources.items()}

    def _notify_reloaded(self, resource_name: str) -> None:
        """Helper to call the reload callback."""
        if self._on_resource_reloaded is not None:
            self._on_resource_reloaded(self.resource_type, resource_name)


class _WatchHandler:
    """watchdog event handler that enqueues changes for ProjectFileWatcher."""

    def __init__(self, watcher: ProjectFileWatcher) -> None:
        from watchdog.events import FileSystemEventHandler
        self._watcher = watcher
        self._base = FileSystemEventHandler()

    _RELEVANT_EVENTS = frozenset(("created", "modified", "deleted", "moved"))

    def dispatch(self, event) -> None:
        if event.is_directory:
            return
        etype = event.event_type
        if etype not in self._RELEVANT_EVENTS:
            return
        src = event.src_path
        if etype == "moved":
            self._watcher._enqueue_change(event.dest_path, "created")
            self._watcher._enqueue_change(src, "deleted")
        else:
            self._watcher._enqueue_change(src, etype)


class ProjectFileWatcher:
    """
    Central file watcher for project resources.

    Uses watchdog for live filesystem monitoring and os.walk for initial scan.
    Dispatches events to registered FilePreLoaders.
    """

    def __init__(
        self,
        on_resource_reloaded: Callable[[str, str], None] | None = None,
        ignored_roots_provider: Callable[[Path], Iterable[Path | str]] | None = None,
    ):
        self._observer = None  # watchdog Observer
        self._project_path: str | None = None
        self._watched_dirs: Set[str] = set()
        self._watched_files: Set[str] = set()

        # extension -> processor
        self._processors: Dict[str, FilePreLoader] = {}
        self._on_resource_reloaded = on_resource_reloaded
        self._external_asset_catalog = None
        self._ignored_roots_provider = ignored_roots_provider
        self._ignored_roots_cache: tuple[Path, ...] = ()

        # All project files by extension (for statistics)
        self._all_files_by_ext: Dict[str, Set[str]] = {}

        # Thread-safe pending changes from watchdog
        self._lock = threading.Lock()
        self._pending_changes: Dict[str, str] = {}  # path -> "created"/"modified"/"deleted"
        self._debounce_deadline: float | None = None
        self._wakeup: Callable[[], None] | None = None

    def set_wakeup(self, callback: Callable[[], None] | None) -> None:
        """Notify the owner when its work plan changes; callback must be lifetime-safe."""
        with self._lock:
            self._wakeup = callback
            notify = callback if self._pending_changes else None
        if notify is not None:
            notify()

    @property
    def has_pending(self) -> bool:
        with self._lock:
            return bool(self._pending_changes)

    @property
    def next_deadline(self) -> float | None:
        """Absolute monotonic debounce deadline, not immediate reload readiness."""
        with self._lock:
            return self._debounce_deadline

    def register_processor(self, processor: FilePreLoader) -> None:
        for ext in processor.extensions:
            if ext in self._processors:
                raise ValueError(f"Extension {ext} already registered")
            self._processors[ext] = processor
        processor.set_project_root(self._project_path)

    def set_external_asset_catalog(self, catalog: "AssetCatalog") -> None:
        self._external_asset_catalog = catalog
        if self._project_path is not None:
            catalog.set_project_root(self._project_path)

    def enable(self, project_path: str | None = None) -> None:
        """Enable file watching. Starts watchdog observer."""
        if project_path:
            self.watch_directory(project_path)

    def disable(self) -> None:
        """Stop watchdog observer and clear all state."""
        if self._observer is not None:
            self._observer.stop()
            self._observer.join(timeout=2.0)
            self._observer = None

        self._project_path = None
        for processor in self.get_all_processors():
            processor.set_project_root(None)
        self._watched_dirs.clear()
        self._watched_files.clear()
        self._all_files_by_ext.clear()
        self._ignored_roots_cache = ()
        with self._lock:
            self._pending_changes.clear()
            self._debounce_deadline = None

    def rescan(self) -> None:
        project_path = self._project_path
        if project_path is None:
            return

        previously_watched_files = set(self._watched_files)

        self._watched_files.clear()
        self._all_files_by_ext.clear()

        self._scan_directory(
            project_path,
            previously_watched_files=previously_watched_files,
        )

        removed_files = previously_watched_files - self._watched_files
        for path in sorted(removed_files):
            self._on_file_removed(path)

    def watch_directory(self, path: str) -> None:
        """Scan directory for resources and start live watching."""
        self._project_path = path
        for processor in self.get_all_processors():
            processor.set_project_root(path)
        if self._external_asset_catalog is not None:
            self._external_asset_catalog.set_project_root(path)

        if not os.path.exists(path):
            return

        # Synchronous scan
        self._scan_directory(path)

        # Start watchdog observer for live changes
        self._start_observer(path)


    def _scan_directory(
        self,
        path: str,
        *,
        previously_watched_files: Set[str] | None = None,
    ) -> None:
        """Recursively scan directory and process resource files."""
        self._refresh_ignored_roots(path)
        scan_started_at = time.perf_counter()
        scan_thread_id = threading.get_ident()
        log.info(
            f"[AssetScan] begin root='{path}' thread={scan_thread_id}"
        )
        pending_files: list[tuple[int, str, str]] = []

        for root, dirs, files in os.walk(path):
            dirs[:] = [
                d for d in dirs
                if not d.startswith((".", "__"))
                and not self._is_ignored_path(os.path.join(root, d))
            ]
            self._watched_dirs.add(root)

            for filename in files:
                if filename.startswith("."):
                    continue

                file_path = os.path.join(root, filename)
                if self._is_ignored_path(file_path):
                    continue

                ext = os.path.splitext(filename)[1].lower()

                if ext:
                    if ext not in self._all_files_by_ext:
                        self._all_files_by_ext[ext] = set()
                    self._all_files_by_ext[ext].add(file_path)

                if ext in self._processors:
                    priority = self._processors[ext].priority
                    pending_files.append((priority, file_path, ext))

        pending_files.sort(key=lambda x: (x[0], x[1]))
        log.info(
            f"[AssetScan] discovered candidates={len(pending_files)} "
            f"elapsed_ms={(time.perf_counter() - scan_started_at) * 1000.0:.3f} "
            f"root='{path}' thread={scan_thread_id}"
        )

        processed_count = 0
        for index, (_priority, file_path, _ext) in enumerate(pending_files, start=1):
            if previously_watched_files is not None and file_path in previously_watched_files:
                self._watched_files.add(file_path)
            else:
                self._add_file(
                    file_path,
                    initial_scan=True,
                    progress=(index, len(pending_files)),
                )
                processed_count += 1

            sidecar_path = file_path + ".meta"
            if os.path.isfile(sidecar_path):
                self._watched_files.add(sidecar_path)

        log.info(
            f"[AssetScan] complete candidates={len(pending_files)} "
            f"processed={processed_count} "
            f"duration_ms={(time.perf_counter() - scan_started_at) * 1000.0:.3f} "
            f"root='{path}' thread={scan_thread_id}"
        )

    def _start_observer(self, path: str) -> None:
        """Start watchdog observer for live file change detection."""
        if self._observer is not None:
            self._observer.stop()
            self._observer.join(timeout=2.0)
            self._observer = None

        try:
            from watchdog.observers import Observer

            handler = _WatchHandler(self)
            self._observer = Observer()
            self._observer.daemon = True
            self._observer.schedule(handler, path, recursive=True)
            self._observer.start()
        except Exception as e:
            log.error(f"[ProjectFileWatcher] Failed to start watchdog observer: {e}")

    def _enqueue_change(self, path: str, kind: str) -> None:
        """Called from watchdog thread. Enqueues change for poll() processing."""
        if not self._should_watch_file(path):
            return
        with self._lock:
            # A write can modify a newly created file before the next poll.
            # Keep the last structural event across subsequent modifications.
            if kind != "modified" or path not in self._pending_changes:
                self._pending_changes[path] = kind
            self._debounce_deadline = time.monotonic() + DEBOUNCE_DELAY_S
            notify = self._wakeup
        if notify is not None:
            try:
                notify()
            except Exception:
                log.error("[ProjectFileWatcher] failed to wake owner loop", exc_info=True)
                raise

    def poll(self) -> None:
        """Process pending file changes. Call from main loop each frame."""
        with self._lock:
            if not self._pending_changes:
                return
            if (
                self._debounce_deadline is not None
                and time.monotonic() < self._debounce_deadline
            ):
                return
            pending = dict(self._pending_changes)
            self._pending_changes.clear()
            self._debounce_deadline = None

        newly_added: set[str] = set()
        # A new asset's preloader already reads the sidecar present on disk.
        for path, kind in sorted(pending.items(), key=lambda event: event[0].endswith(".meta")):
            if kind == "deleted":
                self._on_file_removed(path)
                continue
            if not os.path.exists(path):
                continue
            is_sidecar = path.endswith(".meta")
            if is_sidecar and path[:-5] in newly_added:
                self._watched_files.add(path)
            elif kind == "created" and path not in self._watched_files:
                self._add_file(path)
                if not is_sidecar:
                    newly_added.add(path)
            else:
                self._watched_files.add(path)
                self._on_file_changed(path)

    def _get_spec_base_ext(self, path: str) -> str | None:
        if path.endswith(".meta"):
            base_path = path[:-5]
            return os.path.splitext(base_path)[1].lower() or None
        return None

    def _add_file(
        self,
        path: str,
        *,
        initial_scan: bool = False,
        progress: tuple[int, int] | None = None,
    ) -> None:
        """Register a file with its processor."""
        self._watched_files.add(path)

        ext = os.path.splitext(path)[1].lower()

        if ext == ".meta":
            if initial_scan:
                return
            base_ext = self._get_spec_base_ext(path)
            if base_ext:
                processor = self._processors.get(base_ext)
                if processor is not None:
                    resource_path = path[:-5]
                    try:
                        self._run_processor_operation(
                            "initial-meta" if initial_scan else "meta",
                            processor,
                            path,
                            lambda: processor.on_spec_changed(path, resource_path),
                            progress=progress,
                        )
                    except Exception:
                        log.exception(f"[ProjectFileWatcher] Error processing meta {path}")
            return

        processor = self._processors.get(ext)
        if processor is not None:
            try:
                if initial_scan:
                    self._run_processor_operation(
                        "initial",
                        processor,
                        path,
                        lambda: processor.on_initial_file_added(path),
                        progress=progress,
                    )
                else:
                    self._run_processor_operation(
                        "add",
                        processor,
                        path,
                        lambda: processor.on_file_added(path),
                    )
            except Exception:
                log.exception(f"[ProjectFileWatcher] Error processing {path}")

    def _should_watch_file(self, path: str) -> bool:
        if self._is_ignored_path(path):
            return False

        ext = os.path.splitext(path)[1].lower()
        if ext in self._processors:
            return True
        if ext == ".meta":
            base_ext = self._get_spec_base_ext(path)
            return base_ext is not None and base_ext in self._processors
        return False

    def _on_file_removed(self, path: str) -> None:
        ext = os.path.splitext(path)[1].lower()
        processor = self._processors.get(ext)
        try:
            if processor is not None:
                self._run_processor_operation(
                    "remove",
                    processor,
                    path,
                    lambda: processor.on_file_removed(path),
                )
        except Exception:
            log.exception(f"[ProjectFileWatcher] Error removing {path}")
        finally:
            self._watched_files.discard(path)

    def _on_file_changed(self, path: str) -> None:
        ext = os.path.splitext(path)[1].lower()

        if ext == ".meta":
            base_ext = self._get_spec_base_ext(path)
            if base_ext:
                processor = self._processors.get(base_ext)
                if processor is not None:
                    resource_path = path[:-5]
                    try:
                        self._run_processor_operation(
                            "meta-reload",
                            processor,
                            path,
                            lambda: processor.on_spec_changed(path, resource_path),
                        )
                    except Exception:
                        log.exception(f"[ProjectFileWatcher] Error processing meta {path}")
            return

        processor = self._processors.get(ext)
        if processor is not None:
            try:
                self._run_processor_operation(
                    "reload",
                    processor,
                    path,
                    lambda: processor.on_file_changed(path),
                )
            except Exception:
                log.exception(f"[ProjectFileWatcher] Error reloading {path}")

    def _run_processor_operation(
        self,
        operation: str,
        processor: FilePreLoader,
        path: str,
        action: Callable[[], bool | None],
        *,
        progress: tuple[int, int] | None = None,
    ) -> None:
        started_at = time.perf_counter()
        thread_id = threading.get_ident()
        progress_text = (
            ""
            if progress is None
            else f" index={progress[0]}/{progress[1]}"
        )
        log.info(
            f"[AssetLoad] begin operation={operation} "
            f"type={processor.resource_type}{progress_text} "
            f"path='{path}' thread={thread_id}"
        )
        try:
            status = "failed" if action() is False else "ok"
        except Exception:
            log.info(
                f"[AssetLoad] end operation={operation} "
                f"type={processor.resource_type} status=failed "
                f"duration_ms={(time.perf_counter() - started_at) * 1000.0:.3f} "
                f"path='{path}' thread={thread_id}"
            )
            raise
        log.info(
            f"[AssetLoad] end operation={operation} "
            f"type={processor.resource_type} status={status} "
            f"duration_ms={(time.perf_counter() - started_at) * 1000.0:.3f} "
            f"path='{path}' thread={thread_id}"
        )

    def _refresh_ignored_roots(self, project_path: str) -> None:
        if self._ignored_roots_provider is None:
            self._ignored_roots_cache = ()
            return

        project_root = Path(project_path).resolve()
        roots: list[Path] = []
        for ignored_path in self._ignored_roots_provider(project_root):
            ignored = Path(ignored_path)
            if not ignored.is_absolute():
                ignored = project_root / ignored
            roots.append(ignored.resolve())
        self._ignored_roots_cache = tuple(roots)

    def _is_ignored_path(self, path: str) -> bool:
        ignored_roots = self._ignored_roots_cache
        if not ignored_roots:
            return False

        resolved = Path(path).resolve()
        if self._is_resolved_path_ignored(resolved, ignored_roots):
            return True

        if path.endswith(".meta"):
            resource_path = Path(path[:-5]).resolve()
            return self._is_resolved_path_ignored(resource_path, ignored_roots)

        return False

    def _is_resolved_path_ignored(self, resolved: Path, ignored_roots: tuple[Path, ...]) -> bool:
        for ignored_root in ignored_roots:
            if resolved == ignored_root or ignored_root in resolved.parents:
                return True
        return False

    # ------------------------------------------------------------------
    # Statistics
    # ------------------------------------------------------------------

    def get_file_count(self, ext: str | None = None) -> int:
        if ext is None:
            return len(self._watched_files)
        return sum(
            1 for f in self._watched_files if os.path.splitext(f)[1].lower() == ext
        )

    def get_all_files_count(self) -> int:
        return sum(len(files) for files in self._all_files_by_ext.values())

    def get_all_files_by_extension(self) -> Dict[str, int]:
        stats = {ext: len(files) for ext, files in self._all_files_by_ext.items()}
        return dict(sorted(stats.items(), key=lambda x: (-x[1], x[0])))

    def get_stats(self) -> Dict[str, int]:
        stats: Dict[str, int] = {}
        seen_processors: Set[int] = set()
        for processor in self._processors.values():
            if id(processor) not in seen_processors:
                seen_processors.add(id(processor))
                stats[processor.resource_type] = processor.get_file_count()
        return stats

    def get_all_extensions(self) -> Set[str]:
        return set(self._processors.keys())

    def get_processor(self, ext: str) -> FilePreLoader | None:
        return self._processors.get(ext)

    def get_all_processors(self) -> list[FilePreLoader]:
        seen: Set[int] = set()
        result: list[FilePreLoader] = []
        for processor in self._processors.values():
            if id(processor) not in seen:
                seen.add(id(processor))
                result.append(processor)
        return result

    @property
    def project_path(self) -> str | None:
        return self._project_path

    @property
    def watched_dirs(self) -> Set[str]:
        return self._watched_dirs.copy()

    @property
    def watched_files(self) -> Set[str]:
        return self._watched_files.copy()

    @property
    def is_enabled(self) -> bool:
        return self._observer is not None
