from termin.bootstrap import bootstrap_editor, shutdown_editor
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.resource_loader import register_editor_builtin_resources
from termin.scene import ComponentRegistry


def test_editor_registers_camera_components_and_render_assets() -> None:
    bootstrap_editor()
    resource_manager = DefaultResourceManager()
    try:
        register_editor_builtin_resources(resource_manager)
        assert ComponentRegistry.instance().has("EditorCameraComponent")
        assert ComponentRegistry.instance().has("EditorCameraUIController")
        assert resource_manager.get_mesh_asset("Cube") is not None
        assert resource_manager.get_texture_asset("__white_1x1__") is not None
        assert resource_manager.get_pipeline_asset("Triangle") is not None
    finally:
        resource_manager.clear_runtime_state()
        shutdown_editor()
