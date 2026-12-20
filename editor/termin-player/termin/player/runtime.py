"""
Minimal game runtime for standalone player.
"""

from __future__ import annotations

import math
import os
import sys
import signal
import threading
from collections.abc import Iterator, Mapping
from contextlib import contextmanager
from dataclasses import replace
from functools import cached_property
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from termin.gui_native import TcDocument, WidgetRef
    from termin.viewport import Viewport

    from .stages import CaptureTarget, StageCapture, StageSource

from termin.player.project_runtime_support import (
    close_project_modules,
    create_project_world_controller,
    load_project_modules,
    register_project_runtime_resources,
    scan_project_assets,
)
from termin.player.project_settings import load_project_runtime_settings
from termin.project.player_window import ProjectPlayerWindowSettings

_active_runtime: "PlayerRuntime | None" = None
_driver_lock = threading.Lock()


def active_runtime() -> "PlayerRuntime | None":
    """Return the active standalone runtime while its player loop is running."""
    return _active_runtime


def request_quit(exit_code: int = 0) -> bool:
    """Request graceful standalone player shutdown from game code.

    Returns True when an active player runtime accepted the request. In editor
    or tool contexts there may be no standalone runtime, and callers should not
    fall back to raising SystemExit from input callbacks.
    """
    runtime = _active_runtime
    if runtime is None:
        from termin.base import log
        log.warning("[PlayerRuntime] Quit requested without an active player runtime")
        return False

    runtime.request_quit(exit_code)
    return True


def _resolve_player_window_settings(
    base: ProjectPlayerWindowSettings,
    *,
    width: int | None,
    height: int | None,
    fullscreen: bool | None,
) -> ProjectPlayerWindowSettings:
    return replace(
        base,
        width=_resolve_positive_window_int(width, base.width, "width"),
        height=_resolve_positive_window_int(height, base.height, "height"),
        fullscreen=_resolve_window_bool(fullscreen, base.fullscreen, "fullscreen"),
    )


def _create_player_backend_window(
    graphics_session,
    *,
    title: str,
    width: int,
    height: int,
    vsync: bool,
    monitor_index: int | None = None,
    fullscreen: bool = False,
):
    from termin.display.window import PresentationMode

    presentation_mode = PresentationMode.VSYNC if vsync else PresentationMode.IMMEDIATE
    try:
        return graphics_session.create_window(
            title,
            width,
            height,
            presentation_mode=presentation_mode,
            monitor_index=monitor_index,
            fullscreen=fullscreen,
        )
    except Exception as error:
        requested_mode = "vsync" if vsync else "immediate"
        raise RuntimeError(
            "failed to create player window with requested presentation mode "
            f"'{requested_mode}': {error}"
        ) from error


def _resolve_positive_window_int(value: object, default: int, field_name: str) -> int:
    from termin.base import log

    if value is None:
        return default
    if type(value) is not int or value <= 0:
        log.error(f"[PlayerRuntime] Window {field_name} must be a positive integer, using {default}")
        return default
    return value


def _resolve_window_bool(value: object, default: bool, field_name: str) -> bool:
    from termin.base import log

    if value is None:
        return default
    if type(value) is not bool:
        log.error(f"[PlayerRuntime] Window {field_name} must be a boolean, using {default}")
        return default
    return value


class PlayerView:
    """Live properties shared by the SDK player and the embedded player."""

    _bridge = None
    _entry_scene_name = ""
    application_id: str

    @property
    def preferred_monitor(self) -> str | None:
        """Return this game's saved selector, independent of temporary overrides."""
        from .monitor_preference import game_monitor_path, read_monitor_preference

        return read_monitor_preference(game_monitor_path(self.application_id))

    def set_preferred_monitor(self, selector: str | int | None) -> None:
        """Choose the monitor for future launches. None clears this game's choice."""
        from .monitor_preference import game_monitor_path, save_monitor

        save_monitor(game_monitor_path(self.application_id), selector)

    @property
    def scene(self):
        from termin.scene import TcScene

        handle = self._bridge.scene_handle() if self._bridge is not None else None
        return TcScene.from_handle(*handle) if handle is not None else None

    @property
    def scene_name(self) -> str:
        if self._bridge is None:
            return self._entry_scene_name
        return self._bridge.scene_name() or self._entry_scene_name

    @property
    def viewport(self):
        from termin.viewport import Viewport

        handle = self._bridge.viewport_handle() if self._bridge is not None else None
        return Viewport._from_handle(handle) if handle is not None else None

    @property
    def camera(self):
        viewport = self.viewport
        target = viewport.render_target if viewport is not None else None
        return target.camera if target is not None else None

    @property
    def delta_time(self) -> float:
        return self._bridge.delta_time() if self._bridge is not None else 0.0


class PlayerRuntime(PlayerView):
    """
    Standalone game runtime.

    Manages window, scene, and game loop without editor overhead.
    Uses RenderingManager for display/viewport management.
    """

    def __init__(
        self,
        project_path: str | Path,
        scene_name: str,
        width: int | None = None,
        height: int | None = None,
        title: str = "Termin Player",
        fullscreen: bool | None = None,
        mcp_enabled: bool = False,
        mcp_options: dict | None = None,
        engine=None,
        monitor_index: int | None = None,
    ):
        self.project_path = Path(project_path)
        self._entry_scene_name = scene_name
        runtime_settings = load_project_runtime_settings(self.project_path)
        window_settings = _resolve_player_window_settings(
            runtime_settings.player_window,
            width=width,
            height=height,
            fullscreen=fullscreen,
        )
        self.width = window_settings.width
        self.height = window_settings.height
        self.title = title
        self.monitor_index = monitor_index
        # Keep explicit launch options distinguishable from project defaults.
        self.fullscreen_override = fullscreen
        self.fullscreen = window_settings.fullscreen
        self.vsync = window_settings.vsync
        self._software_cursor = window_settings.software_cursor
        self._target_fps = float(window_settings.target_fps)
        self._background_scene_loading = runtime_settings.background_scene_loading
        self.render_phase_names = runtime_settings.render_phase_names
        self.layer_names = runtime_settings.layer_names
        self.flag_names = runtime_settings.flag_names
        self.mcp_enabled = bool(mcp_enabled)
        self.mcp_options = mcp_options if mcp_options is not None else {}

        self.running = False
        self.window = None
        self._graphics_session = None
        self.graphics = None
        self._engine = engine
        self._owns_engine = engine is None
        self._project_modules_runtime = None
        self._bootstrap_started = False
        self._display = None
        self._automation = None
        self._resource_manager = None
        self._pipeline_reload_binding = None
        self._prefab_reloads = None
        self._owner_thread: int | None = None
        self._controlled = False
        self._in_operation = False
        self.exit_code = 0

    @cached_property
    def application_id(self) -> str:
        from termin.project.settings import load_project_settings

        return load_project_settings(self.project_path).application.application_id

    @property
    def target_fps(self) -> float:
        return self._target_fps

    @target_fps.setter
    def target_fps(self, value: float) -> None:
        if self.running:
            self._engine.target_fps = value
        self._target_fps = value

    @property
    def display(self):
        return self._display

    @property
    def resource_manager(self):
        return self._resource_manager

    @property
    def rendering_manager(self):
        if self._engine is None:
            raise RuntimeError("PlayerRuntime has no initialized EngineCore")
        return self._engine.rendering_manager

    def initialize(self) -> bool:
        """Initialize transactionally and release every acquired runtime layer on failure."""
        from termin.base import log

        if self._bridge is not None or self._bootstrap_started:
            raise RuntimeError("Player is already initialized")
        try:
            if not self._initialize():
                return False
            self._owner_thread = threading.get_ident()
            return True
        except Exception as error:
            log.error(f"[PlayerRuntime] Unexpected initialization failure: {error}")
            self.shutdown()
            return False

    def _initialize(self) -> bool:
        """Initialize player systems."""
        from termin.base import log
        from termin.bootstrap import bootstrap_player

        bootstrap_player()
        self._bootstrap_started = True
        from termin.render import configure_project_render_phases
        configure_project_render_phases(self.render_phase_names)
        self._configure_backend_default()

        # Load the app render bindings before resource preloaders touch
        # materials/shaders. Importing tgfx-only helpers first leaves some
        # build materials in a state where the runtime pipeline clears but
        # draws no scene geometry.
        self._ensure_texture_registry()

        if not self._ensure_engine_core():
            self.shutdown()
            return False
        self._engine.scene_manager.configure_entity_classification(
            self.layer_names,
            self.flag_names,
        )
        if not self._configure_shader_runtime():
            self.shutdown()
            return False

        from termin.default_assets.resource_manager import DefaultResourceManager
        from termin.default_assets.render.pipeline_reload_binding import PipelineReloadBinding
        from termin.prefab import subscribe_prefab_reloads

        self._resource_manager = DefaultResourceManager.instance()
        self._pipeline_reload_binding = PipelineReloadBinding(
            self._resource_manager,
            self._engine.rendering_manager,
        )

        log.info(f"[PlayerRuntime] Initializing project: {self.project_path}")

        # Register components
        self._register_components()

        # Load C++ modules
        try:
            self._start_project_session()
        except Exception as error:
            log.error(f"[PlayerRuntime] Failed to start project runtime session: {error}")
            self.shutdown()
            return False

        self._prefab_reloads = subscribe_prefab_reloads(self._resource_manager, self._engine.runtime_scenes)
        self._scan_project_assets()

        # Create default pipeline and configure RenderingManager
        manager = self._engine.rendering_manager
        pipeline = manager.create_pipeline("Default")
        log.info(f"[PlayerRuntime] Created pipeline: {pipeline.name} with {len(pipeline.passes)} passes")

        manager.set_pipeline_factory(self._create_pipeline_for_name)

        # Create one host-owned graphics runtime before its presentation
        # window. RenderEngine reuses this device instead of creating a second
        # device with incompatible texture handles.
        from termin.display.window import WindowedGraphicsSession

        try:
            self._graphics_session = WindowedGraphicsSession.create_native()
            self.window = _create_player_backend_window(
                self._graphics_session,
                title=self.title,
                width=self.width,
                height=self.height,
                vsync=self.vsync,
                monitor_index=self.monitor_index,
                fullscreen=self.fullscreen and self.monitor_index is not None,
            )
            self.window.software_cursor = self._software_cursor
            manager.render_engine.set_graphics_host(self._graphics_session.graphics)
            from termin.graphics import Tgfx2Context

            self.graphics = Tgfx2Context.from_runtime(self._graphics_session.graphics)
            if self.fullscreen and self.monitor_index is None:
                self.window.set_fullscreen(True)
        except Exception as e:
            log.error(f"[PlayerRuntime] Failed to create backend window: {e}")
            self.shutdown()
            return False

        # Create display
        from termin.display import Display

        surface_width, surface_height = self.window.framebuffer_size()
        self._display = Display.offscreen(
            self.graphics.device, surface_width, surface_height, name="Main"
        )
        manager.set_display_factory(self._runtime_display_factory)

        scene = self._engine.load_initial_scene(self._entry_scene_name)
        if scene is None:
            raise RuntimeError(f"Failed to load initial scene: {self._entry_scene_name}")
        self._bridge.activate(self._entry_scene_name, scene, self.window, self._display)

        from termin.player.mcp_server import PlayerAutomation

        self._automation = PlayerAutomation(
            self, explicit=self.mcp_enabled, manifest_options=self.mcp_options,
            wakeup=self._bridge.notify_automation,
        )
        log.info("[PlayerRuntime] Initialization complete")
        return True

    def _runtime_display_factory(self, name: str):
        """Return the player's native display for scene-declared displays."""
        from termin.base import log

        if self._display is None:
            log.error(f"[PlayerRuntime] Display factory requested '{name}' before display initialization")
            return None

        if name != "":
            self._display.name = name
        return self._display

    def _create_pipeline_for_name(self, name: str):
        """Resolve non-default pipelines from loaded build resources."""
        if not name or name in ("Default", "(Default)"):
            return None

        rm = self._resource_manager
        if rm is None:
            raise RuntimeError("PlayerRuntime resource manager is not initialized")
        if "-" in name:
            pipeline = rm.get_pipeline_by_uuid(name)
            if pipeline is not None:
                return pipeline

        pipeline = rm.get_pipeline(name)
        if pipeline is not None:
            return pipeline

        from termin.base import log
        log.error(f"[PlayerRuntime] Pipeline not found: {name}")
        return None

    def _configure_backend_default(self) -> None:
        """Use the source-player platform default unless explicitly overridden."""
        from termin.base import log

        if "TERMIN_BACKEND" in os.environ:
            backend = os.environ["TERMIN_BACKEND"]
            log.info(f"[PlayerRuntime] Using TERMIN_BACKEND={backend}")
            return

        default_backend = "d3d11" if sys.platform == "win32" else "vulkan"
        os.environ["TERMIN_BACKEND"] = default_backend
        log.info(
            f"[PlayerRuntime] TERMIN_BACKEND not set; using {default_backend} for standalone player"
        )

    def _configure_shader_runtime(self) -> bool:
        """Configure development shader artifacts for source-project execution."""
        from termin.shader_runtime import configure_project_shader_runtime

        return configure_project_shader_runtime(
            self.project_path,
            label="source player",
            render_engine=self._engine.rendering_manager.render_engine,
        )

    def _ensure_texture_registry(self) -> None:
        """Load the tgfx texture registry before app-native modules."""
        from termin.graphics import tc_texture_count

        tc_texture_count()

    def _ensure_engine_core(self) -> bool:
        """Ensure EngineCore exists so RenderingManager has a real backend."""
        from termin.base import log
        if self._engine is not None:
            return True

        try:
            from termin.engine import register_default_scene_extensions

            register_default_scene_extensions()
            from termin.engine import EngineCore

            self._engine = EngineCore()
        except TypeError as e:
            log.error(
                "[PlayerRuntime] EngineCore cannot be created from Python. "
                "Rebuild termin-engine bindings after enabling EngineCore.__init__."
            )
            log.error(f"[PlayerRuntime] EngineCore creation failed: {e}")
            return False
        except Exception as e:
            log.error(f"[PlayerRuntime] EngineCore creation failed: {e}")
            return False

        log.info("[PlayerRuntime] Created EngineCore from Python")
        return True

    def _register_components(self):
        """Register builtin components and resources."""
        register_project_runtime_resources(include_render_resources=True)

    def _load_modules(self):
        """Load all project modules through termin-modules runtime."""
        return load_project_modules(
            self.project_path,
            log_prefix="[PlayerRuntime]",
            scene_manager=self._engine.scene_manager,
        )

    def _start_project_session(self) -> None:
        """Publish project modules, create the selected controller and transfer it."""
        from termin.player._player_native import PlayerSession
        from termin.project_modules.runtime_scene import install_project_scene_provider

        def load():
            self._project_modules_runtime = self._load_modules()

        def create_controller():
            return create_project_world_controller(self.project_path, log_prefix="[PlayerRuntime]")

        self._bridge = PlayerSession(self._engine)
        self._bridge.start(load, create_controller)
        install_project_scene_provider(
            self._engine, self.project_path, background=self._background_scene_loading,
        )

    def _scan_project_assets(self):
        """Scan project directory for assets and register them."""
        scan_project_assets(self.project_path, log_prefix="[PlayerRuntime]")

    @contextmanager
    def _drive(self, *, controlled: bool) -> Iterator[bool]:
        """One process-wide driver owns startup, time, publication and teardown."""
        from termin.base import log
        global _active_runtime

        if _active_runtime is not None or not _driver_lock.acquire(blocking=False):
            raise RuntimeError("A Player driver is already active")
        try:
            if not self.initialize():
                log.error("[PlayerRuntime] Initialization failed")
                self.exit_code = 1
                self.shutdown()
                yield False
                return

            previous_fps = self._engine.target_fps
            _active_runtime = self
            self.running = True
            self._controlled = controlled
            try:
                self._engine.target_fps = self.target_fps
                yield True
            finally:
                self._controlled = False
                _active_runtime = None
                if not self._owns_engine:
                    self._engine.target_fps = previous_fps
                self.shutdown()
        finally:
            _driver_lock.release()

    @classmethod
    @contextmanager
    def controlled(
        cls, project_path: str | Path, scene_name: str, *, size: tuple[int, int] | None = None,
    ) -> Iterator[PlayerRuntime]:
        """Open a windowed source Player driven only by explicit steps on this thread."""
        if size is not None and (len(size) != 2 or any(type(v) is not int or v <= 0 for v in size)):
            raise ValueError("size must contain two positive integers")
        width, height = size if size is not None else (None, None)
        player = cls(project_path, scene_name, width=width, height=height, fullscreen=False)
        with player._drive(controlled=True) as ready:
            if not ready:
                raise RuntimeError(f"Cannot initialize Player for {scene_name}")
            yield player

    @contextmanager
    def _operation(self) -> Iterator[None]:
        from termin.base import log

        if self._bridge is None or self._owner_thread != threading.get_ident():
            raise RuntimeError("Manual operations require an initialized Player on its owner thread")
        if self._in_operation or (_active_runtime is not None and not self._controlled):
            raise RuntimeError("Cannot enter a manual Player operation during another frame")
        if self.window.should_close():
            raise RuntimeError("Player window is closing")
        self._in_operation = True
        try:
            yield
        except Exception as error:
            log.error(f"[PlayerRuntime] Manual operation failed in {self.scene_name}: {error}")
            raise
        finally:
            self._in_operation = False

    def step(self, dt: float = 1 / 60, *, count: int = 1, render: bool = True) -> int:
        """Run up to count engine updates, returning the number completed before quit."""
        if not self._controlled:
            raise RuntimeError("step() requires PlayerRuntime.controlled()")
        if not math.isfinite(dt) or dt < 0:
            raise ValueError("dt must be finite and non-negative")
        if type(count) is not int or count < 0:
            raise ValueError("count must be a non-negative integer")
        with self._operation():
            completed = 0
            while completed < count and self.running:
                if not self._bridge.step(dt, render, self._automation.process_pending):
                    self.running = False
                    break
                completed += 1
            return completed

    def wait_for_resources(self, timeout: float = 30.0) -> None:
        """Wait for the current scene's declared resources without advancing simulation."""
        from termin.base import ResourceLoadStatus
        from termin.engine import collect_scene_resources, preload_resources

        if not math.isfinite(timeout) or timeout < 0:
            raise ValueError("timeout must be finite and non-negative")
        with self._operation():
            self._bridge.require_current_scene()
            ready = threading.Event()
            preload = preload_resources(collect_scene_resources(self.scene))
            preload.on_complete(lambda status: ready.set())
            if not ready.wait(timeout):
                preload.cancel()
                raise TimeoutError(f"Timed out after {timeout:g}s loading resources for {self.scene_name}")
            if preload.status != ResourceLoadStatus.LOADED:
                raise RuntimeError(f"Resource preload failed ({preload.status}): {preload.error}")
            self._bridge.require_current_scene()

    def render(self) -> None:
        """Redraw the active display without running any scene updates."""
        with self._operation():
            self._bridge.render()

    def capture(self, path: str | Path) -> Path:
        """Force a fresh render without simulation, then save the display as a PNG."""
        from termin.player.screenshot import capture_player_screenshot

        with self._operation():
            self._bridge.render()
            shot = capture_player_screenshot(self, output_path=str(path))
            return Path(shot["path"])

    def capture_widget(
        self, widget: str | WidgetRef, path: str | Path, *,
        document: TcDocument | None = None, viewport: Viewport | None = None,
    ) -> Path:
        """Crop a named widget or WidgetRef from the last rendered display, without drawing."""
        from .screenshot import capture_player_screenshot
        from .widget_capture import widget_region

        with self._operation():
            self._bridge.require_current_scene()
            region = widget_region(self.display, widget, document=document, viewport=viewport)
            shot = capture_player_screenshot(self, output_path=str(path), region=region)
            return Path(shot["path"])

    def capture_targets(self) -> tuple[CaptureTarget, ...]:
        """List graph targets, passes and outputs without drawing or advancing the game."""
        from .stages import _capture_targets

        with self._operation():
            self._bridge.require_current_scene()
            return _capture_targets(self.rendering_manager)

    def capture_stages(
        self, sources: Mapping[str, StageSource], *,
        target: str | CaptureTarget | None = None, include_display: bool = True,
    ) -> StageCapture:
        """Capture named resources or (pass, output) pairs and the display in one redraw."""
        from .stages import _capture_stages

        with self._operation():
            self._bridge.require_current_scene()
            return _capture_stages(self.rendering_manager, self._bridge.render,
                                   self.display if include_display else None, sources, target)

    def run(self) -> int:
        """Run the game loop and return its process exit code."""
        from termin.base import log

        with self._drive(controlled=False) as ready:
            if ready:
                log.info("[PlayerRuntime] Starting game loop")
                handle_interrupt = (
                    threading.current_thread() is threading.main_thread()
                    and signal.getsignal(signal.SIGINT) is signal.default_int_handler
                )
                try:
                    self._bridge.run(self._automation.process_pending, handle_interrupt)
                except KeyboardInterrupt:
                    log.info("[PlayerRuntime] Interrupted by user")
        return self.exit_code

    def shutdown(self):
        """Clean up resources."""
        from termin.base import log

        if self._in_operation or _active_runtime is self:
            raise RuntimeError("Cannot shut down an active Player driver, use request_quit()")
        self._owner_thread = None
        log.info("[PlayerRuntime] Shutting down")

        if self._automation is not None:
            self._automation.close()
            self._automation = None

        manager = None
        if self._engine is not None:
            try:
                manager = self._engine.rendering_manager
            except Exception as e:
                log.error(f"[PlayerRuntime] Failed to access RenderingManager during shutdown: {e}")

        if self._bridge is not None:
            if not self._bridge.end():
                log.error("[PlayerRuntime] RuntimeSession shutdown reported lifecycle failures")
                self.exit_code = self.exit_code or 1
            self._bridge = None

        if self._prefab_reloads is not None:
            self._prefab_reloads.close()
            self._prefab_reloads = None

        if self._pipeline_reload_binding is not None:
            try:
                self._pipeline_reload_binding.close()
            except Exception as e:
                log.error(f"[PlayerRuntime] Failed to close pipeline reload binding: {e}")
            self._pipeline_reload_binding = None

        if manager is not None:
            manager.set_display_factory(None)
            manager.set_pipeline_factory(None)
            if self._display is not None:
                manager.remove_display(self._display)

        if self._display is not None:
            self._display.destroy()
            self._display = None
        self.graphics = None

        if self._bootstrap_started and self._resource_manager is not None:
            # Drain frame jobs while project callbacks and native stores are live.
            from termin.default_assets.resource_manager import DefaultResourceManager

            DefaultResourceManager.shutdown_instance()
            self._resource_manager = None

        if self._owns_engine and self._engine is not None:
            if not self._engine.shutdown():
                log.error("[PlayerRuntime] EngineCore shutdown reported lifecycle failures")
                self.exit_code = self.exit_code or 1

        if self.window is not None:
            self.window.close()
            self.window = None

        if self._graphics_session is not None:
            try:
                self._graphics_session.close()
            except Exception as e:
                log.error(f"[PlayerRuntime] Failed to close graphics runtime: {e}")
            self._graphics_session = None
            try:
                from termin.display.window import quit_sdl

                quit_sdl()
            except Exception as e:
                log.error(f"[PlayerRuntime] Failed to quit SDL: {e}")

        if not close_project_modules(self._project_modules_runtime, log_prefix="[PlayerRuntime]"):
            self.exit_code = self.exit_code or 1
        self._project_modules_runtime = None

        if self._bootstrap_started:
            try:
                from termin.bootstrap import shutdown_player

                shutdown_player()
            except Exception as e:
                log.error(f"[PlayerRuntime] Failed to shutdown bootstrap runtime: {e}")
            self._bootstrap_started = False

        # Release a borrowed wrapper only after all runtime-owned objects are gone.
        self._engine = None
        self._resource_manager = None

        self.running = False

    def request_quit(self, exit_code: int = 0) -> None:
        """Request graceful shutdown at the next game loop boundary."""
        self.exit_code = self.exit_code or int(exit_code)
        if self.running:
            self._engine.stop()
        self.running = False
        if self.window is not None:
            self.window.set_should_close(True)


def run_project(
    project_path: str | Path,
    scene_name: str,
    width: int | None = None,
    height: int | None = None,
    title: str = "Termin Player",
    fullscreen: bool | None = None,
    mcp_enabled: bool = False,
    mcp_options: dict | None = None,
    monitor_index: int | None = None,
) -> int:
    """
    Run a project in standalone player mode and return its process exit code.

    Args:
        project_path: Path to project directory
        scene_name: Scene filename to load (e.g., "main.scene")
        width: Window width
        height: Window height
        title: Window title
        fullscreen: Enable borderless desktop fullscreen
        monitor_index: SDL display index requested for initial window placement
    """
    runtime = PlayerRuntime(
        project_path=project_path,
        scene_name=scene_name,
        width=width,
        height=height,
        title=title,
        fullscreen=fullscreen,
        monitor_index=monitor_index,
        mcp_enabled=mcp_enabled,
        mcp_options=mcp_options,
    )
    return runtime.run()
