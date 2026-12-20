from termin_nanobind.runtime import preload_sdk_libs

preload_sdk_libs("termin_engine")

from termin.engine._engine_native import (
    EngineCore,
    ResourceSet,
    ResourcePreload,
    preload_resources,
    collect_scene_resources,
    collect_inspect_resources,
    EngineLoopClient,
    EngineLoopPlan,
    EngineLoopClientConnection,
    SceneLoadState,
    SceneResourcePolicy,
    SceneLoadStatus,
    SceneTransitionState,
    WorldContext,
    WorldControllerRef,
    WorldControllerInstance,
    create_world_controller,
    require_world_context,
    _borrow_engine_core as _borrow_engine_core,
    SCENE_EXT_TYPE_COLLISION_WORLD,
    create_scene,
    create_scene_with_extensions,
    create_scene_with_render,
    default_scene_extensions,
    deserialize_scene,
    deserialize_scene_with_render,
    modules,
    register_default_scene_extensions,
    render,
    scene,
    scene_ext_attached_names,
    world_context,
)

from .world_controller import (
    WorldController,
    list_python_world_controller_owner,
    publish_world_controller,
    publish_world_controller_owner,
    publish_world_controllers,
    shutdown_python_world_controllers,
    unregister_python_world_controller_owner,
)

TermModulesIntegration = modules.TermModulesIntegration
RenderingManager = render.RenderingManager
FrameGraphDebugger = render.FrameGraphDebugger
FrameGraphDebuggerMode = render.FrameGraphDebuggerMode
FrameGraphDebuggerPassInfo = render.FrameGraphDebuggerPassInfo
FrameGraphDebuggerState = render.FrameGraphDebuggerState
FrameGraphDebuggerSuspendReason = render.FrameGraphDebuggerSuspendReason
RenderAttachmentContext = render.RenderAttachmentContext
RenderTopology = render.RenderTopology
SceneManager = scene.SceneManager
SceneKey = scene.SceneKey
SceneRole = scene.SceneRole
SceneMode = scene.SceneMode
ManagedSceneInfo = scene.ManagedSceneInfo
ViewportRenderState = render.ViewportRenderState

__all__ = [
    "EngineCore",
    "ResourceSet",
    "ResourcePreload",
    "preload_resources",
    "collect_scene_resources",
    "collect_inspect_resources",
    "EngineLoopClient",
    "EngineLoopPlan",
    "EngineLoopClientConnection",
    "FrameGraphDebugger",
    "FrameGraphDebuggerMode",
    "FrameGraphDebuggerPassInfo",
    "FrameGraphDebuggerState",
    "FrameGraphDebuggerSuspendReason",
    "RenderingManager",
    "RenderAttachmentContext",
    "RenderTopology",
    "SCENE_EXT_TYPE_COLLISION_WORLD",
    "ManagedSceneInfo",
    "SceneKey",
    "SceneManager",
    "SceneMode",
    "SceneRole",
    "TermModulesIntegration",
    "ViewportRenderState",
    "SceneLoadState",
    "SceneResourcePolicy",
    "SceneLoadStatus",
    "SceneTransitionState",
    "WorldContext",
    "WorldController",
    "WorldControllerInstance",
    "WorldControllerRef",
    "create_world_controller",
    "require_world_context",
    "create_scene",
    "create_scene_with_extensions",
    "create_scene_with_render",
    "default_scene_extensions",
    "deserialize_scene",
    "deserialize_scene_with_render",
    "modules",
    "register_default_scene_extensions",
    "render",
    "scene",
    "scene_ext_attached_names",
    "world_context",
    "list_python_world_controller_owner",
    "publish_world_controller",
    "publish_world_controller_owner",
    "publish_world_controllers",
    "shutdown_python_world_controllers",
    "unregister_python_world_controller_owner",
]
