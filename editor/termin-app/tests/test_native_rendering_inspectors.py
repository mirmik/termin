from types import SimpleNamespace
from unittest.mock import Mock, sentinel

import pytest

from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.inspector_model import InspectorModel
from termin.editor_core.rendering_inspector_models import (
    DisplayInspectorController,
    RenderTargetInspectorController,
    ViewportInspectorController,
)
from termin.editor_native.rendering_inspectors import build_native_rendering_inspectors
from termin.gui_native import Rect


@pytest.fixture
def inspectors(scene, viewport_display, text_document, request_ui_render):
    document = text_document
    display = viewport_display
    target = display.viewports[0].render_target

    resources = Mock(spec=DefaultResourceManager)
    resources.get_material.return_value = sentinel.material
    resources.get_runtime_asset.return_value = sentinel.glb
    resources.get_pipeline_asset.return_value = SimpleNamespace(data=sentinel.pipeline)
    resources.list_pipeline_names.return_value = []
    panels = {
        key: Mock(root=document.create_vstack(key))
        for key in ("entity", "material", "texture", "mesh", "glb", "pipeline", "tool")
    }
    host = build_native_rendering_inspectors(
        document, model=InspectorModel(resources), request_render=request_ui_render,
        show_layer_mask_dialog=lambda mask, names, select: select(0x0F),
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

    yield host, panels
    assert document.destroy_widget_recursive(host.root.handle)
    assert document.live_widget_count == 0


def test_native_inspector_host_switches_rendering_object_panels(inspectors, scene, viewport_display, request_ui_render):
    host, panels = inspectors
    model = host.model
    display = viewport_display
    viewport, = display.viewports
    target = viewport.render_target

    def check_selected(panel):
        assert panel.root.visible
        assert sum(child.visible for child in host.root.children) == 1
        request_ui_render.assert_called()
        request_ui_render.reset_mock()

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


def test_render_target_controls_edit_size_format_and_clear_values(
    inspectors, viewport_display, text_document, click_widget,
):
    host, _ = inspectors
    target = viewport_display.viewports[0].render_target
    target.dynamic_resolution = True
    host.show_render_target(target)
    controls = host.render_target_inspector.controls
    assert "size" not in controls
    controls["dynamic-resolution"].checked = False
    controls["size"][0].value = 800
    controls["size"][1].value = 600
    controls["color-format"].selected_index = 1
    controls["depth-format"].selected_index = 1
    controls["clear-color-enabled"].checked = True
    hdr = (0.1, 0.2, 1.5, 0.75)
    for channel, value in enumerate(hdr):
        controls["clear-linear-color"][channel].value = value
    controls["clear-depth-enabled"].checked = True
    controls["clear-depth-value"].value = 0.25
    text_document.layout_roots(Rect(0, 0, 800, 900))
    click_widget(controls["layer-mask"].widget)

    assert not target.dynamic_resolution and (target.width, target.height) == (800, 600)
    assert (target.color_format, target.depth_format) == ("rgba8", "depth24")
    assert target.clear_color_enabled and target.clear_depth_enabled
    color = target.clear_linear_color
    assert (color.r, color.g, color.b, color.a) == pytest.approx(hdr)
    assert target.clear_depth_value == 0.25 and target.layer_mask == 0x0F
