from termin.editor_core.menu_bar_model import (
    DebugMenuActions,
    EditMenuActions,
    EditorMenuActions,
    EditorMenuHandleSetters,
    EditorMenuSpecConfig,
    EditorMenuStateGetters,
    FileMenuActions,
    GameMenuActions,
    HelpMenuActions,
    NavigationMenuActions,
    SceneMenuActions,
    ViewMenuActions,
    build_editor_menu_spec,
)


def _noop():
    return None


def _menu_config() -> EditorMenuSpecConfig:
    return EditorMenuSpecConfig(
        actions=EditorMenuActions(
            file=FileMenuActions(
                new_scene=_noop,
                save_scene=_noop,
                save_scene_as=_noop,
                load_scene=_noop,
                close_scene=_noop,
                load_material=_noop,
                deploy_stdlib=_noop,
                exit=_noop,
                create_derived_scene=_noop,
                reload_base=_noop,
                unapplied_overrides=_noop,
                transfer_to_generator=_noop,
            ),
            edit=EditMenuActions(
                undo=_noop,
                redo=_noop,
                settings=_noop,
                project_settings=_noop,
                entity_classification=_noop,
            ),
            view=ViewMenuActions(
                toggle_fullscreen=_noop,
                show_spacemouse_settings=_noop,
            ),
            scene=SceneMenuActions(
                scene_properties=_noop,
                shadow_settings=_noop,
                bake_lighting=_noop,
                pipeline_editor=_noop,
            ),
            navigation=NavigationMenuActions(
                show_agent_types=_noop,
                show_navmesh_areas=_noop,
            ),
            game=GameMenuActions(
                toggle_game_mode=_noop,
                show_build_profiles=_noop,
                build_selected_profile=_noop,
                run_selected_profile=_noop,
                install_selected_profile=_noop,
                launch_selected_profile=_noop,
            ),
            debug=DebugMenuActions(
                toggle_profiler=_noop,
                toggle_modules=_noop,
                toggle_camera_frustums=_noop,
                show_undo_stack_viewer=_noop,
                show_framegraph_debugger=_noop,
                show_audio_debugger=_noop,
                show_scene_manager_viewer=_noop,
                show_python_console=_noop,
            ),
            help=HelpMenuActions(
                show_about=_noop,
            ),
        ),
        states=EditorMenuStateGetters(
            fullscreen=lambda: False,
            profiler_visible=lambda: False,
            modules_visible=lambda: False,
            camera_frustums_visible=lambda: True,
        ),
        handles=EditorMenuHandleSetters(
            undo=_noop,
            redo=_noop,
            play=_noop,
            fullscreen=_noop,
            profiler=_noop,
            modules=_noop,
            camera_frustums=_noop,
        ),
    )


def test_debug_menu_contains_camera_frustums_toggle():
    specs = build_editor_menu_spec(_menu_config())

    debug_menu = next(spec for spec in specs if spec.name == "Debug")
    item = next(item for item in debug_menu.items if item and item.label == "Camera Frustums")

    assert item.is_checkable is True
    assert item.state_getter is not None
    assert item.state_getter() is True


def test_editor_file_menu_does_not_own_project_selection():
    specs = build_editor_menu_spec(_menu_config())

    file_menu = next(spec for spec in specs if spec.name == "File")
    labels = [item.label for item in file_menu.items if item is not None]

    assert "New Project..." not in labels
    assert "Open Project..." not in labels
    assert "Load Components..." not in labels
    assert labels[labels.index("Unapplied Overrides...") + 1] == "Transfer to Generator..."
