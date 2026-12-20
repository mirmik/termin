"""Source-project scene population shared by all gameplay hosts."""

from __future__ import annotations

from collections.abc import Callable, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Any

from termin.base import log

if TYPE_CHECKING:
    from termin.engine import EngineCore
    from termin.prefab import PrefabAsset
    from termin.scene import TcScene as Scene


def lighting_path(scene_path: str | Path) -> Path:
    return Path(scene_path).with_suffix(".scene.lighting")


def apply_baked_lighting(scene, scene_path: str | Path) -> bool:
    """Install the sidecar without inspecting the scene. Input comparisons belong to the baker."""
    from termin.render import BakedLighting, scene_render_state

    path = lighting_path(scene_path)
    state = scene_render_state(scene)
    try:
        lighting = BakedLighting.load(path)
        if lighting is not None:
            state.set_baked_lighting(lighting)
            return True
    except (OSError, ValueError, RuntimeError, TypeError) as error:
        log.error(f"[BakeLighting] Cannot apply {path}: {error}")
    if state.has_sky_visibility:
        state.clear_sky_visibility()
    return False


@dataclass(frozen=True, slots=True)
class RuntimeSceneDocument:
    """Source path and checked JSON graph for one load, including in-place GLB repairs."""

    path: Path
    data: dict[str, Any]
    derived: bool = False


def read_runtime_scene_document(project_path: Path, identity: str) -> RuntimeSceneDocument:
    """Assemble a project file without publishing a scene or consulting the active world."""
    from termin.project.scene_paths import project_scene_identity
    from termin.project_modules.scene_source import assemble_scene
    from termin.scene.scene_document import read_scene_chain
    from termin_assets import get_resource_manager

    canonical = project_scene_identity(project_path, identity)
    if canonical != identity:
        raise ValueError(f"runtime scene identity {identity!r} resolves as {canonical!r}")
    documents = read_scene_chain(project_path, canonical)
    # Assets may be registered after the provider is installed. Resolve the
    # current catalogue only when the load actually needs a layer projection.
    derived = documents[-1].scene is None
    manager = get_resource_manager() if derived else None
    source = assemble_scene(documents, manager.get_prefab_by_uuid if manager is not None else None)
    return RuntimeSceneDocument(documents[-1].path, source.checked_data(log_prefix="[RuntimeScene]"), derived)


def populate_runtime_scene(
    scene: Scene, document: RuntimeSceneDocument, *,
    headless: bool = False, include_render_resources: bool = True,
    cancelled: Callable[[], bool] = lambda: False,
) -> None:
    """Fill an exclusively held inactive scene. Its owner handles cleanup on failure."""
    from termin.scene import SceneMode

    if not scene.is_alive() or scene.get_mode() != SceneMode.INACTIVE:
        raise ValueError("runtime scene must be alive and INACTIVE before loading")
    data = document.data
    if headless:
        data, extensions, components = _prepare_headless_scene_data(
            data, include_render_resources=include_render_resources,
        )
        if extensions:
            log.info("[RuntimeScene] Ignoring render-only scene extensions: " + ", ".join(extensions))
        if components:
            log.info("[RuntimeScene] Ignoring render-only scene components: " + ", ".join(components))
    scene.uuid = data.get("uuid", "")
    scene.source_path = str(document.path)
    if not data or cancelled():
        return

    from termin.glb_adapters.scene_animation_repair import repair_glb_animation_player_clip_refs
    from termin.project_modules.runtime import upgrade_scene_unknown_components

    repair_glb_animation_player_clip_refs(data)
    if cancelled():
        return
    scene.load_from_data(data, context=None, update_settings=True)
    if cancelled():
        return
    upgraded = upgrade_scene_unknown_components(scene)
    if upgraded:
        log.info(f"[RuntimeScene] Upgraded {upgraded} unknown component(s)")
    if include_render_resources and not cancelled():
        apply_baked_lighting(scene, document.path)


def collect_pipeline_materials(scene: Scene, manager, resources) -> None:
    """Match the render target lookup order without instantiating any passes."""
    from termin.render import scene_render_mount

    visited = set()
    for target in scene_render_mount(scene).render_target_configs:
        pipeline = None
        if target.pipeline_uuid:
            pipeline = manager.get_runtime_asset_by_uuid("pipeline", target.pipeline_uuid)
        if pipeline is None and target.pipeline_name:
            pipeline = manager.get_pipeline_asset(target.pipeline_name)
        if pipeline is not None and pipeline.uuid not in visited:
            visited.add(pipeline.uuid)
            pipeline.collect_materials(manager, resources)


@dataclass(frozen=True, slots=True, weakref_slot=True)
class ProjectSceneProvider:
    """The engine holds this provider for the session. Prefab projections borrow it weakly."""

    root: Path
    headless: bool
    include_render_resources: bool

    def populate(self, identity: str, scene: Scene, cancelled: Callable[[], bool]) -> None:
        from termin.prefab.asset import bind_prefab_scene_owner

        if cancelled():
            return
        document = read_runtime_scene_document(self.root, identity)
        if cancelled():
            return
        if document.derived:
            bind_prefab_scene_owner(scene, self)
        populate_runtime_scene(
            scene, document, headless=self.headless, include_render_resources=self.include_render_resources,
            cancelled=cancelled,
        )

    def refresh_prefab(self, asset: PrefabAsset) -> None:
        # A live game owns its mutations. Reconciliation on a flattened instance
        # would bypass the upper layers and resurrect suppressed prefab members.
        log.info(f"[RuntimeScene] Derived scenes will use prefab {asset.uuid} on their next load")


def install_project_scene_provider(
    engine: EngineCore, project_path: str | Path, *,
    extensions: Sequence[int] | None = None, headless: bool = False,
    include_render_resources: bool = True, background: bool = False,
) -> ProjectSceneProvider:
    """Install a session provider that retains only immutable project configuration."""
    from termin.engine import default_scene_extensions
    from termin.glb_adapters.scene_rigs import plan_scene_rigs
    from termin_assets import get_resource_manager

    provider = ProjectSceneProvider(Path(project_path).resolve(), headless, include_render_resources)
    selected = default_scene_extensions() if extensions is None else list(extensions)

    def plan_resources(scene, additions):
        manager = get_resource_manager()
        if manager is None:
            return None
        if include_render_resources and not headless:
            collect_pipeline_materials(scene, manager, additions)
        return plan_scene_rigs(scene, manager)

    if not engine.set_scene_load_provider(
        provider.populate, selected, background=background, plan_resources=plan_resources,
    ):
        raise RuntimeError("EngineCore refused the project scene provider")
    return provider


def copy_initial_scene(
    engine: EngineCore, source: Scene, identity: str, *, provider: ProjectSceneProvider | None = None,
) -> Scene | None:
    """Start Play from the open document, including edits that have not been saved."""
    from termin.prefab.asset import bind_prefab_scene_owner, is_prefab_projection

    def populate(_identity: str, scene: Scene, _cancelled: Callable[[], bool]) -> None:
        if provider is not None and is_prefab_projection(source):
            bind_prefab_scene_owner(scene, provider)
        scene.uuid = source.uuid
        scene.source_path = source.source_path
        scene.load_from_data(source.serialize(), context=None, update_settings=True)
        if scene.source_path:
            apply_baked_lighting(scene, scene.source_path)

    return engine.load_initial_scene(identity, populate)


_RENDER_SCENE_EXTENSION_KEYS = frozenset({"render_mount", "render_state"})
_RENDER_ONLY_COMPONENT_TYPES = frozenset(
    {"CameraComponent", "LightComponent", "MeshRenderer", "SpriteRenderer2D", "SpriteAnimator2D"}
)


def _prepare_headless_scene_data(
    data: dict,
    *,
    include_render_resources: bool,
) -> tuple[dict, tuple[str, ...], tuple[str, ...]]:
    scene_data = dict(data)
    ignored_components: list[str] = []
    if not include_render_resources:
        entities = scene_data.get("entities")
        if isinstance(entities, list):
            scene_data["entities"] = [
                _filter_headless_entity(entity, ignored_components)
                for entity in entities
            ]

    extensions = scene_data.get("extensions")
    if not isinstance(extensions, dict):
        return scene_data, (), tuple(sorted(set(ignored_components)))

    headless_extensions = dict(extensions)
    ignored_extensions = tuple(
        sorted(_RENDER_SCENE_EXTENSION_KEYS.intersection(headless_extensions))
    )
    for key in ignored_extensions:
        del headless_extensions[key]

    if headless_extensions:
        scene_data["extensions"] = headless_extensions
    else:
        scene_data.pop("extensions", None)
    return scene_data, ignored_extensions, tuple(sorted(set(ignored_components)))


def _uses_entity_mesh(component: object) -> bool:
    if not isinstance(component, dict) or component.get("type") != "ColliderComponent":
        return False
    data = component.get("data")
    return (
        isinstance(data, dict)
        and data.get("collider_type") == "ConvexHull"
        and data.get("convex_hull_mesh_source") == "MeshComponent"
    )


def _filter_headless_entity(entity: object, ignored_components: list[str]) -> object:
    if not isinstance(entity, dict):
        return entity

    filtered = dict(entity)
    components = entity.get("components")
    if isinstance(components, list):
        # A hull reads the sibling's CPU geometry and local mesh offset.
        # Determine this before filtering so component order is immaterial.
        needs_mesh = any(_uses_entity_mesh(component) for component in components)
        retained_components = []
        for component in components:
            component_type = component.get("type") if isinstance(component, dict) else None
            if component_type in _RENDER_ONLY_COMPONENT_TYPES or (component_type == "MeshComponent" and not needs_mesh):
                ignored_components.append(component_type)
                continue
            retained_components.append(component)
        filtered["components"] = retained_components

    children = entity.get("children")
    if isinstance(children, list):
        filtered["children"] = [
            _filter_headless_entity(child, ignored_components)
            for child in children
        ]
    return filtered
