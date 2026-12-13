"""Wire the scene menu to workspace settings and project-specific lighting."""

from __future__ import annotations

from pathlib import Path

from termin.editor_core.lighting_bake_controller import BakeTarget, LightingBakeController
from termin.editor_core.scene_settings_model import ScenePropertiesController, ShadowSettingsController
from termin.editor_native.lighting_bake_dialog import NativeLightingBakeDialog
from termin.editor_native.scene_settings_dialogs import (
    build_native_scene_properties_dialog,
    build_native_shadow_settings_dialog,
    connect_scene_settings_command,
)


def configure_native_scene_settings(
    *, scene, workspace_stage, document, scene_menu, shell, dialog_service, viewport, request_render, push_undo_command,
):
    if scene is None:
        return None, None
    properties = build_native_scene_properties_dialog(
        document,
        ScenePropertiesController(scene, push_undo_command=push_undo_command, on_changed=request_render),
        dialog_service=dialog_service,
        viewport=viewport,
        request_render=request_render,
    )
    workspace_stage.own("scene properties dialog", properties, cleanup=properties.close)
    shadows = build_native_shadow_settings_dialog(
        document, ShadowSettingsController(scene, on_changed=request_render), viewport=viewport, request_render=request_render,
    )
    workspace_stage.own("shadow settings dialog", shadows, cleanup=shadows.close)
    connect_scene_settings_command(scene_menu, shell.scene_properties_command, properties)
    connect_scene_settings_command(scene_menu, shell.shadow_settings_command, shadows)
    return properties, shadows


def configure_native_lighting_bake(
    *, project_file, project_stage, scene_manager, current_scene, prefab_edit_controller, undo_history,
    document, scene_menu, command, viewport, request_render, present_output,
):
    from termin.engine import SceneRole

    def lighting_target() -> BakeTarget | None:
        scene = current_scene()
        if scene is None or prefab_edit_controller.is_editing:
            return None
        key = scene_manager.key_of(scene)
        if key is None or key.role != SceneRole.AUTHORING:
            return None
        path = scene_manager.get_scene_path(key)
        return BakeTarget(scene, Path(path).resolve()) if path else None

    controller = LightingBakeController(project_file, lighting_target, request_render)
    project_stage.own("lighting bake controller", controller, cleanup=controller.close)
    controller.changed.connect(present_output)
    undo_history.changed.connect(controller.scene_changed)
    project_stage.add_cleanup(
        "lighting scene tracking",
        lambda: undo_history.changed.disconnect(controller.scene_changed),
    )
    dialog = NativeLightingBakeDialog(document, controller, viewport=viewport, request_render=request_render)
    project_stage.own("lighting bake dialog", dialog, cleanup=dialog.close)
    connect_scene_settings_command(scene_menu, command, dialog)
    return controller, dialog
