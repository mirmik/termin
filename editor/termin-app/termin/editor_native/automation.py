"""Own the editor automation services and wire the embedded Python console."""

from __future__ import annotations

from collections.abc import Callable
from typing import TYPE_CHECKING

from termin.editor_core.python_console_model import PythonConsoleController
from termin.editor_core.scene_edit_service import EditorSceneEditService
from termin.editor_core.scene_recipe_adapter import SceneRecipeAdapter
from termin.editor_native.python_console import (
    build_native_python_console,
    connect_python_console_command,
)
from termin.scene_recipe import SceneRecipeService

if TYPE_CHECKING:
    from termin.editor_core.python_executor import EditorPythonExecutor
    from termin.editor_native.editor_session import EditorSession
    from termin.editor_native.shell import NativeEditorShell, NativeMenuActivationRoute
    from termin.gui_native import Rect, TcDocument
    from termin.scene import Entity, TcScene
    from termin_assets import AssetRuntimeManager


def attach_editor_automation(
    session: EditorSession,
    *,
    document: TcDocument,
    shell: NativeEditorShell,
    debug_menu: NativeMenuActivationRoute,
    viewport: Callable[[], Rect],
    request_editor_render: Callable[[], None],
    scene_provider: Callable[[], TcScene | None],
    resource_manager: AssetRuntimeManager,
    is_play_mode: Callable[[], bool],
    get_selected_entity: Callable[[], Entity | None],
    push_undo_command: Callable[..., None],
    refresh_recipe_scene: Callable[[], None],
    build_context: Callable[[EditorSceneEditService, SceneRecipeService], dict[str, object | None]],
) -> EditorPythonExecutor:
    from termin.editor_core.mcp_server import start_editor_mcp_server
    from termin.editor_core.python_executor import EditorPythonExecutor

    stage = session.begin_stage("automation services")
    scene_recipe = stage.own(
        "scene recipe service",
        SceneRecipeService(
            SceneRecipeAdapter(
                scene_provider=scene_provider,
                resource_manager=resource_manager,
                is_play_mode=is_play_mode,
                push_undo_command=push_undo_command,
                refresh_editor=refresh_recipe_scene,
                request_render_update=request_editor_render,
            ),
        ),
    )
    scene_edit = stage.own(
        "scene edit service",
        EditorSceneEditService(
            scene_provider=scene_provider,
            get_selected_entity=get_selected_entity,
            push_undo_command=push_undo_command,
            request_viewport_update=request_editor_render,
        ),
    )
    executor = stage.own(
        "Python executor",
        EditorPythonExecutor(lambda: build_context(scene_edit, scene_recipe)),
    )
    python_console_controller = PythonConsoleController(executor)

    def activate_python_console_tab() -> None:
        shell.bottom_tabs.selected_index = 2

    python_console = stage.own(
        "Python console",
        build_native_python_console(
            document,
            python_console_controller,
            viewport=viewport,
            request_render=request_editor_render,
            embedded=True,
            activate_embedded=activate_python_console_tab,
        ),
        cleanup=lambda: python_console.close(),
    )
    shell.python_console_host.add_stretch_child(python_console.root)
    connect_python_console_command(debug_menu, shell.python_console_command, python_console)
    mcp_server = start_editor_mcp_server(executor)
    if mcp_server is not None:
        stage.own("editor MCP server", mcp_server, cleanup=lambda: mcp_server.stop())
    return executor
