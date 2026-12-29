from types import SimpleNamespace
from unittest.mock import Mock, sentinel

from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.inspector_model import InspectorModel
from termin.editor_core.rendering_inspector_models import (
    DisplayInspectorController,
    RenderTargetInspectorController,
    ViewportInspectorController,
)
from termin.editor_native.rendering_inspectors import build_native_rendering_inspectors


def test_native_inspector_host_switches_rendering_object_panels(scene, viewport_display, document):
    display = viewport_display
    viewport, = display.viewports
    target = viewport.render_target

    resources = Mock(spec=DefaultResourceManager)
    resources.get_material.return_value = sentinel.material
    resources.get_runtime_asset.return_value = sentinel.glb
    resources.get_pipeline_asset.return_value = SimpleNamespace(data=sentinel.pipeline)
    resources.list_pipeline_names.return_value = []
    model = InspectorModel(resources)
    render = Mock()
    panels = {
        key: Mock(root=document.create_vstack(key))
        for key in ("entity", "material", "texture", "mesh", "glb", "pipeline", "tool")
    }
    host = build_native_rendering_inspectors(
        document, model=model, request_render=render,
        **{f"{key}_inspector": panel for key, panel in panels.items()},
        display_controller=DisplayInspectorController(editor_displays=tuple),
        viewport_controller=ViewportInspectorController(
            displays=lambda _: (display,), scenes=lambda: (scene,), render_targets=lambda: (target,),
            owner_display=lambda _: display, move_viewport=Mock(), can_move_viewport=lambda _: False,
        ),
        render_target_controller=RenderTargetInspectorController(
            resources, scenes=lambda: (scene,), layer_names=tuple, create_default_pipeline=Mock(),
        ),
    )
    assert document.add_root(host.root.handle)

    def check_selected(panel):
        assert panel.root.visible
        assert sum(child.visible for child in host.root.children) == 1
        render.assert_called()
        render.reset_mock()

    model.show_entity(scene.create_entity("Selected"))
    check_selected(panels["entity"])
    model.show_material("Material")
    check_selected(panels["material"])
    panels["material"].set_target.assert_called_once_with(sentinel.material)
    panels["entity"].set_target.assert_called_with(None)

    for key, show, path, asset in (
        ("texture", model.show_texture_for_file, "/project/albedo.png", None),
        ("mesh", model.show_mesh_for_file, "/project/mesh.obj", None),
        ("glb", model.show_glb_for_file, "/project/model.glb", sentinel.glb),
        ("pipeline", model.show_pipeline_for_file, "/project/render.pipeline", sentinel.pipeline),
    ):
        show(path)
        check_selected(panels[key])
        panels[key].set_target.assert_called_once_with(asset, name=path, file_path=path)

    model.show_tool("terrain", "Terrain")
    check_selected(panels["tool"])
    panels["tool"].set_target.assert_called_once_with("terrain", label="Terrain")

    model.show_display(display, display.name)
    check_selected(host.display_inspector)
    assert host.display_inspector.controls["name"].text == "Editor"
    assert host.display_inspector.controls["editor_only"].text == "No"

    model.show_viewport(viewport)
    check_selected(host.viewport_inspector)
    choice = host.viewport_inspector.controls["render-target"]
    assert choice.selected_text == "Main"
    choice.selected_index = 0
    assert viewport.render_target is None

    model.show_render_target(target)
    check_selected(host.render_target_inspector)
    assert host.render_target_inspector.controls["pipeline"].selected_text == "(None)"
    host.render_target_inspector.controls["clear-depth-value"].value = 0.25
    assert target.clear_depth_value == 0.25

    assert document.destroy_widget_recursive(host.root.handle)
    assert document.live_widget_count == 0
