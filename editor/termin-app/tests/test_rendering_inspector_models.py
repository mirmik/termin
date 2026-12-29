import json
from unittest.mock import Mock
from uuid import uuid4

import pytest

from termin.default_assets.render.texture_asset import TextureAsset
from termin.display import Display
from termin.editor_core.rendering_inspector_models import (
    DisplayInspectorController,
    RenderTargetInspectorController,
    ViewportInspectorController,
)
from termin.editor_core.rendering_model import RenderingModel
from termin.engine import SceneKey, SceneRole
from termin.render import scene_render_mount
from termin.render_components import CameraComponent
from termin.render_framework import RenderPipeline, render_target_new
from termin.scene import TcScene


def test_registration_controls_display_role_and_saved_viewports(engine, offscreen_display):
    manager = engine.rendering_manager
    scene = engine.scene_manager.create_scene(SceneKey("Level", SceneRole.AUTHORING), [])
    # The mutable editor_only flag deliberately disagrees with each registration.
    editor = offscreen_display(name="Editor")
    game = offscreen_display(name="Game", editor_only=True)
    manager.add_editor_display(editor)
    manager.add_display(game)
    try:
        editor.create_viewport(scene, None, name="Editor")
        game.create_viewport(scene, None, name="Main")
        changed = Mock()
        inspector = DisplayInspectorController(editor_displays=lambda: manager.editor_displays, changed=changed)
        assert inspector.set_target(Display.from_handle(*editor.handle)).editor_only
        snapshot = inspector.set_target(game)
        assert not snapshot.editor_only and snapshot.name == "Game"
        assert snapshot.surface_type == "display-owned" and snapshot.size == (1280, 720)
        assert snapshot.debug_identity == str(game.handle)
        inspector.set_name("Preview")
        changed.assert_called_once_with()

        RenderingModel(manager).sync_viewport_configs_to_scene(scene)
        restored = engine.scene_manager.create_scene(SceneKey("Restored", SceneRole.AUTHORING), [])
        restored.load_from_data(scene.serialize())
        config, = scene_render_mount(restored).viewport_configs
        assert (config.display_name, config.name) == ("Preview", "Main")
    finally:
        manager.remove_display(game)
        manager.remove_editor_display(editor)
        game.destroy()
        editor.destroy()


def test_viewport_edits_survive_moving_to_another_display(viewport_display, scene, offscreen_display, request):
    viewport, = viewport_display.viewports
    other_scene = TcScene.create("Other")
    request.addfinalizer(other_scene.destroy)
    target = render_target_new("Second")
    request.addfinalizer(target.free)
    other_display = offscreen_display(name="Preview")
    request.addfinalizer(other_display.destroy)
    targets = viewport.render_target, target

    def move(view, source, destination):
        source.remove_viewport(view)
        destination.add_viewport(view)

    inspector = ViewportInspectorController(
        displays=lambda _: (viewport_display, other_display), scenes=lambda: (scene, other_scene),
        render_targets=lambda: targets, owner_display=lambda _: None, move_viewport=move,
        can_move_viewport=lambda _: True,
    )
    snapshot = inspector.set_target(viewport)
    assert (snapshot.display_index, snapshot.scene_index) == (0, 0)
    assert (snapshot.input_mode_index, snapshot.render_target_index) == (1, 1)
    inspector.set_scene(1)
    inspector.set_input_mode(2)
    inspector.set_block_input_in_editor(True)
    inspector.set_rect((0.1, 0.2, 0.7, 0.8))
    inspector.set_depth(5)
    inspector.set_render_target(2)
    assert inspector.set_display(1).display_index == 1

    moved, = other_display.viewports
    assert not viewport_display.viewports and moved._viewport_handle() == viewport._viewport_handle()
    assert moved.scene.equal(other_scene)
    assert moved.input_mode == "editor" and moved.block_input_in_editor
    assert moved.rect == pytest.approx((0.1, 0.2, 0.7, 0.8))
    assert moved.depth == 5 and moved.render_target.name == "Second"


def test_render_target_only_instantiates_the_selected_pipeline(scene, resource_manager, tmp_path, request):
    path = tmp_path / "Post.pipeline"
    path.write_text(json.dumps({
        "passes": [], "pipeline_specs": [{"resource": "source", "resource_type": "external_rt"}],
    }))
    asset = resource_manager.get_or_create_runtime_asset(
        "pipeline", "Post", source_path=str(path), uuid=str(uuid4()),
    )
    asset.bind_resource_manager(resource_manager)
    texture = TextureAsset(name="Noise")
    resource_manager.register_texture_asset(texture.name, texture)
    scene.create_entity("Camera").add_component(CameraComponent())
    default = RenderPipeline("Default")
    request.addfinalizer(default.destroy)
    target = render_target_new("Main")
    request.addfinalizer(target.free)
    target.scene = scene
    inspector = RenderTargetInspectorController(
        resource_manager, scenes=lambda: (scene,), layer_names=tuple, create_default_pipeline=lambda: default,
    )
    snapshot = inspector.set_target(target)
    assert snapshot.scene_index == 1 and snapshot.sources[1].label == "Camera"
    assert inspector.set_source(1).source_index == 1
    assert target.camera.entity.name == "Camera"
    assert not asset.is_loaded
    snapshot = inspector.set_pipeline(2)
    request.addfinalizer(target.pipeline.destroy)
    assert snapshot.pipeline_index == 2 and target.pipeline.name == "Post"
    parameter, = snapshot.pipeline_parameters
    assert parameter.slot == "source"
    file_index = next(i for i, choice in enumerate(parameter.choices) if choice.value == ("file", texture.uuid))
    inspector.set_pipeline_parameter("source", file_index)
    assert target.pipeline_params == {"source": f"file:{texture.uuid}"}
    assert inspector.set_pipeline(1).pipeline_index == 1
    assert target.pipeline.name == "Default"

    # The catalog can change between opening the combo box and choosing an item.
    resource_manager.unregister_runtime_asset("pipeline", "Post")
    assert inspector.set_pipeline(2).pipeline_index == 1
    assert target.pipeline.name == "Default"
