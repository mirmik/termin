"""Headless scene runtime for tests and simulation-only execution."""

from __future__ import annotations

import math
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

from termin.player.project_runtime_support import (
    close_project_modules,
    create_project_world_controller,
    load_project_modules,
    register_project_runtime_resources,
    scan_project_assets,
)


class HeadlessRuntimeError(RuntimeError):
    """Raised when a headless runtime cannot initialize a project scene."""


@dataclass(frozen=True)
class HeadlessRunStats:
    frames: int
    simulated_time: float
    exit_code: int = 0


class HeadlessRuntime:
    """Run scene lifecycle/update without display, GPU, RenderingManager or render passes."""

    def __init__(
        self,
        project_path: str | Path,
        scene_name: str,
        *,
        load_modules: bool = True,
        load_assets: bool = True,
        register_builtin_resources: bool = True,
        include_render_resources: bool = False,
        scene_extensions: Sequence[int] | None = None,
        scene_manager=None,
        manage_bootstrap: bool = True,
    ) -> None:
        self.project_path = Path(project_path)
        self.scene_name = scene_name
        self.load_modules = load_modules
        self.load_assets = load_assets
        self.register_builtin_resources = register_builtin_resources
        self.include_render_resources = include_render_resources
        self.scene_extensions = None if scene_extensions is None else tuple(scene_extensions)
        self.scene_manager = scene_manager
        self.manage_bootstrap = manage_bootstrap
        self._engine = None
        self._world = None
        self._project_modules_runtime = None
        self._session_started = False
        self._bootstrap_started = False
        self._project_phases_installed = False
        self.scene = None
        self.frames = 0
        self.simulated_time = 0.0
        self.initialized = False
        self.running = False
        self.exit_code = 0

    def initialize(self) -> None:
        from termin.base import log
        from termin.bootstrap import bootstrap_player

        if self.initialized:
            return
        if not self.project_path.exists():
            raise HeadlessRuntimeError(f"Project path does not exist: {self.project_path}")

        bootstrap_player()
        self._bootstrap_started = self.manage_bootstrap
        try:
            if self.scene_extensions is None:
                self.scene_extensions = _default_headless_scene_extensions()
            _validate_headless_scene_extensions(self.scene_extensions)
            from termin.engine import EngineCore
            from termin.player.project_settings import load_project_runtime_settings
            from termin.project_modules.runtime_scene import install_project_scene_provider
            from termin.render import configure_project_render_phases

            # Components can read materials on the CPU even when the scanner
            # deliberately skips all pipelines and no display is mounted.
            settings = load_project_runtime_settings(self.project_path)
            configure_project_render_phases(settings.render_phase_names)
            self._project_phases_installed = True
            self._engine = EngineCore()
            log.info(f"[HeadlessRuntime] Initializing project: {self.project_path}")
            if self.register_builtin_resources:
                register_project_runtime_resources(
                    include_render_resources=self.include_render_resources
                )
            if self.load_modules:
                module_scene_manager = self.scene_manager or self._engine.scene_manager
                self._project_modules_runtime = load_project_modules(
                    self.project_path,
                    log_prefix="[HeadlessRuntime]",
                    scene_manager=module_scene_manager,
                )
            controller = create_project_world_controller(
                self.project_path,
                log_prefix="[HeadlessRuntime]",
            )
            if not self._engine.begin_session(controller, render=False):
                raise HeadlessRuntimeError("EngineCore refused to start RuntimeSession")
            self._session_started = True
            install_project_scene_provider(
                self._engine,
                self.project_path,
                extensions=self.scene_extensions,
                headless=True,
                include_render_resources=self.include_render_resources,
            )
            if self.load_assets:
                scan_project_assets(
                    self.project_path,
                    log_prefix="[HeadlessRuntime]",
                    include_render_resources=self.include_render_resources,
                )

            self.scene = self._engine.load_initial_scene(self.scene_name)
            if self.scene is None:
                raise HeadlessRuntimeError(f"Failed to load initial scene: {self.scene_name}")
            self._activate_primary_scene()
            self.initialized = True
            log.info(f"[HeadlessRuntime] Scene loaded: {self.scene_name}")
        except BaseException:
            self.shutdown()
            raise

    def step(self, dt: float) -> None:
        if not math.isfinite(dt) or dt < 0.0:
            raise ValueError("dt must be finite and non-negative")
        if not self.initialized:
            self.initialize()
        if self.scene is None:
            raise HeadlessRuntimeError("Headless runtime has no scene")

        if self._engine is None:
            raise HeadlessRuntimeError("Headless runtime has no EngineCore")
        self._engine.tick(float(dt))
        self._reconcile_primary_scene()
        self.frames += 1
        self.simulated_time += float(dt)

    def run_frames(self, frames: int, dt: float = 1.0 / 60.0) -> HeadlessRunStats:
        if frames < 0:
            raise ValueError("frames must be non-negative")
        return self._run_loop(frame_limit=frames, dt=dt, realtime=False)

    def run_forever(
        self,
        dt: float = 1.0 / 60.0,
        *,
        realtime: bool = True,
    ) -> HeadlessRunStats:
        return self._run_loop(frame_limit=None, dt=dt, realtime=realtime)

    def request_quit(self, exit_code: int = 0) -> None:
        self.exit_code = int(exit_code)
        self.running = False

    def shutdown(self) -> None:
        from termin.base import log

        if self._session_started and self._engine is not None:
            if not self._engine.end_session():
                log.error("[HeadlessRuntime] RuntimeSession shutdown reported lifecycle failures")
            self._session_started = False

        if self._bootstrap_started:
            # Release cached meshes and pipelines while their native registries are still alive.
            from termin.default_assets.resource_manager import DefaultResourceManager

            DefaultResourceManager.shutdown_instance()

        if self._engine is not None:
            if not self._engine.shutdown():
                log.error("[HeadlessRuntime] EngineCore shutdown reported lifecycle failures")
        self.scene = None
        self._world = None
        self._engine = None

        close_project_modules(
            self._project_modules_runtime,
            log_prefix="[HeadlessRuntime]",
        )
        self._project_modules_runtime = None

        if self._project_phases_installed:
            from termin.project.render_phases import PROJECT_RENDER_PHASE_CAPACITY
            from termin.render import configure_project_render_phases

            configure_project_render_phases(("",) * PROJECT_RENDER_PHASE_CAPACITY)
            self._project_phases_installed = False
        if self._bootstrap_started:
            try:
                from termin.bootstrap import shutdown_player

                shutdown_player()
            except Exception as error:
                log.error(f"[HeadlessRuntime] Failed to shutdown bootstrap runtime: {error}")
            self._bootstrap_started = False
        self.initialized = False
        self.running = False

    def _run_loop(
        self,
        *,
        frame_limit: int | None,
        dt: float,
        realtime: bool,
    ) -> HeadlessRunStats:
        if not math.isfinite(dt) or dt < 0.0:
            raise ValueError("dt must be finite and non-negative")
        if not self.initialized:
            self.initialize()

        from termin.base import log
        import termin.player.runtime as player_runtime

        previous_runtime = player_runtime._active_runtime
        player_runtime._active_runtime = self
        self.running = True
        completed = 0
        try:
            while self.running and (frame_limit is None or completed < frame_limit):
                frame_started_at = time.perf_counter()
                self.step(dt)
                completed += 1
                if realtime and dt > 0.0:
                    elapsed = time.perf_counter() - frame_started_at
                    remaining = dt - elapsed
                    if remaining > 0.0:
                        time.sleep(remaining)
        except KeyboardInterrupt:
            log.info("[HeadlessRuntime] Interrupted by user")
        finally:
            player_runtime._active_runtime = previous_runtime
            self.running = False

        return HeadlessRunStats(
            frames=self.frames,
            simulated_time=self.simulated_time,
            exit_code=self.exit_code,
        )

    def _activate_primary_scene(self) -> None:
        from termin.engine import require_world_context

        if self._engine is None or self.scene is None:
            raise HeadlessRuntimeError("Cannot activate a headless scene without EngineCore")
        context = require_world_context(self.scene, "HeadlessRuntime initial scene")
        self._world = context
        # Simulation uses lazy resources for both entry and later transitions.
        if not context.transition_to(self.scene_name):
            raise HeadlessRuntimeError("RuntimeSession rejected the initial headless scene")
        self._engine.tick(0.0)

        primary = context.primary_scene
        primary_handle = primary.scene_handle() if primary is not None else None
        scene_handle = self.scene.scene_handle()
        if (
            primary_handle is None
            or primary_handle.index != scene_handle.index
            or primary_handle.generation != scene_handle.generation
        ):
            raise HeadlessRuntimeError("RuntimeSession failed to activate the headless scene")

    def _reconcile_primary_scene(self) -> None:
        from termin.engine import SceneRole

        # A replacement may have destroyed the old scene during this tick.
        primary = self._world.primary_scene
        if primary is None:
            raise HeadlessRuntimeError("RuntimeSession has no primary scene after tick")
        if primary.equal(self.scene):
            return

        key = self._engine.scene_manager.key_of(primary)
        if key is None or key.role != SceneRole.RUNTIME:
            raise HeadlessRuntimeError("RuntimeSession published an unmanaged runtime scene")
        self.scene = primary
        self.scene_name = key.identity


def _validate_headless_scene_extensions(scene_extensions: Sequence[int]) -> None:
    from termin.render import SCENE_EXT_TYPE_RENDER_MOUNT

    if SCENE_EXT_TYPE_RENDER_MOUNT in scene_extensions:
        message = "Headless runtime cannot request render_mount without a graphics host"
        from termin.base import log

        log.error(f"[HeadlessRuntime] {message}")
        raise HeadlessRuntimeError(message)


def _default_headless_scene_extensions() -> tuple[int, ...]:
    from termin_nanobind.runtime import preload_sdk_libs

    preload_sdk_libs("termin_graphics", "termin_graphics2")

    from termin.engine import SCENE_EXT_TYPE_COLLISION_WORLD, register_default_scene_extensions

    register_default_scene_extensions()
    return (SCENE_EXT_TYPE_COLLISION_WORLD,)


def run_headless_project(
    project_path: str | Path,
    scene_name: str,
    *,
    frames: int | None = None,
    dt: float = 1.0 / 60.0,
    load_modules: bool = True,
    load_assets: bool = True,
) -> HeadlessRunStats:
    runtime = HeadlessRuntime(
        project_path=project_path,
        scene_name=scene_name,
        load_modules=load_modules,
        load_assets=load_assets,
    )
    try:
        if frames is None:
            return runtime.run_forever(dt=dt)
        return runtime.run_frames(frames=frames, dt=dt)
    finally:
        runtime.shutdown()
