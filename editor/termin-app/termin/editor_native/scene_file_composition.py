"""Connect native file actions and inspector fields to the active scene document."""

from termin.editor_core.editor_state_io import EditorStateIO
from termin.editor_core.scene_file_controller import SceneFileController
from termin.project.scene_paths import scene_display_label


def scene_document_label(identity: str | None, controller: SceneFileController | None) -> str:
    if identity is None:
        return "No Scene"
    label = scene_display_label(identity)
    editing = controller.editing if controller is not None else None
    if editing is not None:
        if editing.dirty:
            label += " *"
        if editing.diagnostics:
            label += f" · File > Unapplied Overrides ({len(editing.diagnostics)})"
    return label


def native_editor_state_io(native_viewport, current_scene, scene_tree, scene_hierarchy_controller):
    editor_state_io = None
    if native_viewport is not None:
        editor_state_io = EditorStateIO(
            native_viewport.attachment,
            native_viewport.interaction,
        )
        editor_state_io.get_scene = current_scene
        editor_state_io.on_entity_selected = scene_tree.select_object
        editor_state_io.get_expanded_entity_uuids = scene_hierarchy_controller.get_expanded_entity_uuids
        editor_state_io.set_expanded_entity_uuids = scene_hierarchy_controller.set_expanded_entity_uuids
    return editor_state_io


def connect_scene_file_commands(
    scene_file_controller: SceneFileController, *, shell, file_menu, dialog_service, scene_tree,
    entity_inspector_controller, scene_properties_dialog,
    push_undo_command, request_editor_render,
) -> None:
    def query_scene_field(uid, component, field):
        editing = scene_file_controller.editing
        return editing.query(uid, component, field) if editing is not None else None

    def change_scene_field(uid, component, field, reset):
        editing = scene_file_controller.editing
        if editing is not None:
            push_undo_command(editing.field_action(uid, component, field, reset))
            request_editor_render()

    scene_tree.controller.set_document_provider(scene_file_controller.editing_for)
    entity_inspector_controller.set_document_provider(scene_file_controller.editing_for)
    entity_inspector_controller.set_scene_override_handlers(query_scene_field, change_scene_field)
    if scene_properties_dialog is not None:
        scene_properties_dialog.set_scene_override_handlers(query_scene_field, change_scene_field)

    def reload_base():
        def accept(choice):
            if choice == "Reload":
                scene_file_controller.request_refresh_base(lambda _ok: None)

        dialog_service.show_choice(
            "Reload Base", "Keep current overrides and reload the base from disk? This clears Undo history.",
            ["Reload", "Cancel"], accept, default="Reload", cancel="Cancel",
        )

    scene_file_commands = {
        shell.create_derived_scene_command: scene_file_controller.create_derived_scene,
        shell.reload_base_command: reload_base,
        shell.unapplied_overrides_command: scene_file_controller.show_unapplied_overrides,
        shell.transfer_to_generator_command: scene_file_controller.show_transfer_to_generator,
        shell.new_scene_command: scene_file_controller.new_scene,
        shell.load_scene_command: scene_file_controller.load_scene,
        shell.save_scene_command: scene_file_controller.save_scene,
        shell.save_scene_as_command: scene_file_controller.save_scene_as,
    }

    def on_scene_file_command(_menu_index: int, command_id: int, _command) -> None:
        callback = scene_file_commands.get(command_id)
        if callback is not None:
            callback()

    file_menu.connect_activated(on_scene_file_command)
