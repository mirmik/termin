"""Own one private preview session for export or window presentation."""

from __future__ import annotations

import json
import sys
from contextlib import ExitStack
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import TYPE_CHECKING

from termin.base import log
from termin.bootstrap import bootstrap_player, shutdown_player
from termin.display import Display
from termin.editor_core.editor_pipeline import make_preview_pipeline
from termin.editor_core.shader_runtime import configure_shader_runtime
from termin.engine import EngineCore, SceneKey, SceneRole, default_scene_extensions
from termin.glb_adapters.scene_animation_repair import repair_glb_animation_player_clip_refs
from termin.graphics.mcp import capture_surface_screenshot
from termin.player.authoring_cli import read_scene_sources
from termin.player.project_runtime_support import open_source_project_resources
from termin.player.project_settings import load_project_runtime_settings
from termin.project_modules.runtime import upgrade_scene_unknown_components
from termin.project_modules.scene_source import assemble_scene
from termin.render import configure_project_render_phases, debug_geometry_types, scene_render_mount
from termin.render_components import CameraComponent
from termin.render_framework._render_framework_native import render_target_new
from termin.scene import SceneMode
from termin_assets.data_asset import without_implicit_asset_metadata_writes

from . import PreviewCamera
from ._camera import apply_camera, fit_camera

if TYPE_CHECKING:
    from termin_assets import PreLoadResult


_LOG_PREFIX = "[ScenePreview]"


def _require(success: bool, message: str) -> None:
    if not success:
        raise RuntimeError(message)


def _load_scene(engine, project: Path, identity: str, resource_manager, cleanup: ExitStack):
    source = project / identity
    documents = read_scene_sources(source, project)
    lookup = resource_manager.get_prefab_by_uuid if resource_manager is not None else None
    assembled = assemble_scene(documents, lookup)
    data = assembled.checked_data(log_prefix=_LOG_PREFIX)
    repair_glb_animation_player_clip_refs(data, resource_manager)

    scene_manager = engine.scene_manager
    key = SceneKey(identity, SceneRole.AUTHORING)
    scene = scene_manager.create_scene(key, default_scene_extensions())
    if scene is None:
        raise RuntimeError(f"could not create scene for {source}")
    cleanup.callback(_require_close_scene, scene_manager, key)
    scene.uuid = data.get("uuid", "")
    scene_manager.set_scene_path(key, str(source))
    scene.load_from_data(data, context=None, update_settings=True)
    upgrade_scene_unknown_components(scene)
    from termin.player.bake_lighting import apply_baked_lighting

    apply_baked_lighting(scene, source)
    scene_manager.set_mode(key, SceneMode.STOP)
    return scene


def _prepare_preview_resources(scene) -> None:
    """Finish cold resources before entering the one-shot frame."""
    from termin.default_assets.render.resource_loading import LoadStatus, ResourceLoadRequest
    from termin.foliage import FoliageLayerComponent
    from termin.graphics import tc_texture_is_loaded
    from termin.mesh import MeshLoadRequest, tc_mesh_is_loaded
    from termin.mesh.components import MeshComponent
    from termin.render_components import MeshRenderer

    prepared = set()

    def prepare_material(material, entity):
        if not material.is_valid:
            return
        if not material.is_loaded:
            status = ResourceLoadRequest(material).wait()
            if status != LoadStatus.LOADED:
                raise RuntimeError(f"Cannot prepare material '{material.uuid}' on '{entity.name}' for preview ({status})")
            log.info(f"{_LOG_PREFIX} prepared type=MaterialAsset name='{material.name}' uuid='{material.uuid}' status=ok")
        held = material.read()
        if held.version_key in prepared:
            return
        for phase in held.phases:
            for texture in phase.textures.values():
                if texture.is_valid and not tc_texture_is_loaded(texture):
                    status = ResourceLoadRequest(texture).wait()
                    if status != LoadStatus.LOADED:
                        raise RuntimeError(f"Cannot prepare texture '{texture.uuid}' on '{entity.name}' for preview ({status})")
        prepared.add(held.version_key)

    def prepare_mesh(mesh, entity):
        if mesh.is_valid and not tc_mesh_is_loaded(mesh):
            status = MeshLoadRequest(mesh).wait()
            if status != LoadStatus.LOADED:
                raise RuntimeError(f"Cannot prepare mesh '{mesh.uuid}' on '{entity.name}' for preview ({status})")

    for entity in scene.get_all_entities():
        if not entity.enabled or not entity.visible:
            continue
        component = entity.get_component(MeshComponent)
        renderer = entity.get_component(MeshRenderer)
        if component is not None and renderer is not None and renderer.enabled:
            mesh = component.get_mesh()
            prepare_mesh(mesh, entity)
            if mesh.is_valid:
                if renderer.override_material:
                    prepare_material(renderer.get_base_material(), entity)
                for index in range(len(mesh.mesh.submeshes)):
                    prepare_material(renderer.get_material_for_submesh(index), entity)
        foliage = entity.get_component(FoliageLayerComponent)
        if foliage is not None and foliage.enabled and foliage.foliage_uuid:
            prepare_mesh(foliage.prototype_mesh, entity)
            prepare_material(foliage.material, entity)


def _require_close_scene(scene_manager, key) -> None:
    _require(scene_manager.close_scene(key), f"could not close preview scene {key.identity}")


def _preload_trial_navmeshes(scene_path: Path) -> tuple[PreLoadResult, ...]:
    from termin.default_assets.navmesh.asset_plugin import NavMeshImportPlugin

    directory = scene_path.parent
    paths = (*directory.glob("*.navmesh"), *(directory / "navmeshes").rglob("*.navmesh"))
    plugin = NavMeshImportPlugin()
    assets_by_uuid: dict[str, PreLoadResult] = {}
    for path in sorted({path.resolve() for path in paths if path.is_file()}):
        result = plugin.preload(str(path))
        if result is None or not isinstance(result.uuid, str) or not result.uuid:
            raise ValueError(f"preview NavMesh requires a UUID in {path}.meta")
        previous = assets_by_uuid.get(result.uuid)
        if previous is not None:
            raise ValueError(f"duplicate preview NavMesh UUID {result.uuid}: {previous.path} and {path}")
        assets_by_uuid[result.uuid] = result
    return tuple(assets_by_uuid.values())


class _PreviewRenderer:
    def __init__(self, manager, scene, size: tuple[int, int], cleanup: ExitStack) -> None:
        self._manager = manager
        self._scene = scene
        self._mount = scene_render_mount(scene)
        render_engine = manager.render_engine
        self._device = render_engine.tgfx2_device
        self._context = render_engine.tgfx2_ctx
        self._size = size

        self._display = Display.offscreen(self._device, *size, name="Scene Preview", editor_only=True)
        cleanup.callback(self._display.destroy)
        manager.add_editor_display(self._display)
        cleanup.callback(manager.remove_editor_display, self._display)

        entity = scene.create_entity("Preview Camera")
        entity.add_component_by_name("CameraComponent")
        self._camera = entity.get_component(CameraComponent)
        if self._camera is None:
            raise RuntimeError("could not create preview camera")
        pipeline = make_preview_pipeline()
        cleanup.callback(pipeline.destroy)
        render_target = render_target_new("Scene Preview")
        if not render_target.valid:
            raise RuntimeError("could not create preview render target")
        cleanup.callback(render_target.free)
        render_target.scene = scene
        render_target.camera = self._camera
        render_target.pipeline = pipeline
        render_target.dynamic_resolution = True
        render_target.locked = True
        cleanup.callback(_unlock_target, render_target)

        viewport = self._display.create_viewport(scene=scene, camera=self._camera)
        cleanup.callback(self._display.remove_viewport, viewport)
        cleanup.callback(self._camera.remove_viewport, viewport)
        viewport.render_target = render_target
        if not manager.register_viewport_attachment(self._display, viewport, False):
            raise RuntimeError("could not attach preview viewport")
        cleanup.callback(manager.unregister_viewport_attachment, viewport)

        # The preview owns the only viewport. Keep authored render targets for
        # materials that sample them and mount render lifecycle participants.
        self._mount.clear_viewport_configs()
        self._mount.clear_pipeline_templates()
        cleanup.callback(manager.detach_scene_full, scene)
        manager.attach_scene_full(scene)
        _require(manager.topology.is_attached(scene), "could not mount preview render scene")

    def render(self, view: dict, size: tuple[int, int], layer_ids: set[str]):
        if size != self._size:
            self._display.resize(*size)
            _require(self._display.framebuffer_size() == size, f"could not resize preview to {size}")
            self._size = size

        camera = view["camera"]
        if isinstance(camera, str):
            camera = fit_camera(self._scene, camera, size[0] / size[1])
        else:
            camera = PreviewCamera(**camera)
        apply_camera(self._camera, camera)
        for stable_id in sorted(layer_ids):
            enabled = view["debug_geometry"].get(stable_id, False)
            if self._mount.debug_geometry_enabled(stable_id) != enabled:
                self._mount.set_debug_geometry_enabled(stable_id, enabled)

        # Submit the render and the display composite in the same host frame.
        self._context.begin_frame()
        try:
            self._manager.render_all()
        finally:
            self._context.end_frame()
        return self._display.color_tex

    def capture(self, frame: dict, layer_ids: set[str]) -> None:
        self.render(frame, tuple(frame["size"]), layer_ids)
        _save_frame(self._display, self._device, Path(frame["output"]))


def _unlock_target(render_target) -> None:
    render_target.locked = False


def _save_frame(display, device, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".termin-preview-", dir=destination.parent) as directory:
        temporary = Path(directory)
        staging = temporary / "frame.png"
        capture_surface_screenshot(
            display, device,
            source_is_linear=True,
            output_path=str(staging),
            default_dir=temporary,
            default_prefix="preview",
            log_prefix="ScenePreview",
        )
        staging.replace(destination)


def _create_windowed_graphics(cleanup: ExitStack):
    from termin.window import WindowedGraphicsSession, quit_sdl

    cleanup.callback(quit_sdl)
    graphics = WindowedGraphicsSession.create_native()
    cleanup.callback(graphics.close)
    return graphics


def _show_window(graphics, window, renderer: _PreviewRenderer, view: dict, layer_ids: set[str]) -> None:
    rendered_size = None
    color_texture = None
    while True:
        window.poll_events()
        if window.should_close():
            return
        if window.presentable:
            framebuffer_size = window.framebuffer_size()
            if framebuffer_size != rendered_size:
                color_texture = renderer.render(view, framebuffer_size, layer_ids)
                rendered_size = framebuffer_size
            window.present(color_texture)
        graphics.wait_events(timeout=0.25)


def _play_frame(project: Path, identity: str, options: dict) -> None:
    from termin.engine import SceneTransitionState, require_world_context
    from termin.player import PlayerRuntime
    from termin.player.screenshot import capture_player_screenshot
    from termin.stdlib import sync_stdlib

    sync_stdlib(project)
    size = tuple(options["size"])
    count = options["count"]
    with PlayerRuntime.controlled(project, identity, size=size) as player:
        player.wait_for_resources(timeout=options["timeout"])
        if count:
            completed = player.step(options["dt"], count=count)
            if completed != count or not player.running:
                raise RuntimeError(f"Player quit after {completed}/{count} steps (exit {player.exit_code})")
            status = require_world_context(player.scene, "preview").scene_load_status
            if status.transition in (SceneTransitionState.PENDING, SceneTransitionState.FAILED,
                                     SceneTransitionState.CANCELLED):
                raise RuntimeError(f"Cannot capture during scene transition {status.transition}: {status.error}")
        else:
            player.render()
        actual = player.display.framebuffer_size()
        if actual != size:
            raise RuntimeError(f"Expected a {size} framebuffer, got {actual}")
        capture_player_screenshot(player, output_path=options["output"])
    if player.exit_code:
        raise RuntimeError(f"Player exited with code {player.exit_code}")


def _run_job(job: dict, workspace: Path) -> dict:
    project = Path(job["project"])
    scene_identity = job["scene"]
    if job.get("play") is not None:
        _play_frame(project, scene_identity, job["play"])
        return {}
    scene_path = Path(scene_identity)
    preferred_assets = _preload_trial_navmeshes(scene_path) if scene_path.is_absolute() else ()
    frames = job["frames"]
    window_view = job.get("window")
    views = frames if window_view is None else [window_view]
    with ExitStack() as cleanup:
        cleanup.enter_context(without_implicit_asset_metadata_writes())
        cleanup.callback(shutdown_player)
        bootstrap_player()
        # Engine consumers are released before the window and its graphics host.
        window_cleanup = cleanup.enter_context(ExitStack())
        graphics = None
        settings = load_project_runtime_settings(project)
        configure_project_render_phases(settings.render_phase_names)
        engine = EngineCore()
        cleanup.callback(_shutdown_engine, engine)
        engine.scene_manager.configure_entity_classification(settings.layer_names, settings.flag_names)
        manager = engine.rendering_manager
        render_engine = manager.render_engine
        if views:
            configure_shader_runtime(
                artifact_root=workspace / "shader-artifacts",
                cache_root=workspace / "shader-cache",
                label="scene preview",
                render_engine=render_engine,
            )
            if window_view is not None:
                graphics = _create_windowed_graphics(window_cleanup)
                render_engine.set_graphics_host(graphics.graphics)
            render_engine.ensure_tgfx2()
            _require(render_engine.tgfx2_device is not None, "no offscreen render device is available")

        resource_manager = cleanup.enter_context(open_source_project_resources(
            project, log_prefix=_LOG_PREFIX, scene_manager=engine.scene_manager,
            preferred_assets=preferred_assets,
        ))

        manager.set_pipeline_factory(
            lambda name: resource_manager.get_pipeline_by_uuid(name) or resource_manager.get_pipeline(name)
        )
        cleanup.callback(manager.set_pipeline_factory, None)
        scene = _load_scene(engine, project, scene_identity, resource_manager, cleanup)
        if views:
            _prepare_preview_resources(scene)
        renderer = _PreviewRenderer(manager, scene, tuple(views[0]["size"]), cleanup) if views else None
        layers = debug_geometry_types()
        for item in layers:
            del item["type_id"]
        layers.sort(key=lambda item: item["stable_id"])
        layer_ids = {item["stable_id"] for item in layers}
        for view in views:
            unknown = view["debug_geometry"].keys() - layer_ids
            if unknown:
                raise ValueError(f"unknown debug geometry IDs: {', '.join(sorted(unknown))}")
        if window_view is not None:
            title = f"Termin Preview — {scene_path.name}"
            window = graphics.create_window(title, *window_view["size"])
            window_cleanup.callback(window.close)
            _show_window(graphics, window, renderer, window_view, layer_ids)
        elif renderer is not None:
            for frame in frames:
                renderer.capture(frame, layer_ids)
    return {"debug_geometry": layers}


def _shutdown_engine(engine: EngineCore) -> None:
    _require(engine.shutdown(), "could not shut down preview engine")


def main(request_path: str) -> int:
    request = Path(request_path)
    try:
        result = _run_job(json.loads(request.read_text(encoding="utf-8")), request.parent)
    except Exception as error:
        log.error(f"{_LOG_PREFIX} {error}")
        request.with_name("response.json").write_text(json.dumps({"error": str(error)}), encoding="utf-8")
        return 1
    request.with_name("response.json").write_text(json.dumps(result), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
