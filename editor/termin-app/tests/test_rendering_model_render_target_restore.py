from termin.editor_core.rendering_model import RenderingModel
from termin.engine import SceneKey, SceneRole
from termin.render import RenderTargetConfig, scene_render_mount
from termin.render.render_target_config import deserialize_render_target_config, serialize_render_target_config
from termin.render_framework import render_target_new


def test_target_settings_survive_scene_save_and_reattachment(engine):
    model = RenderingModel(engine.rendering_manager)
    scene = engine.scene_manager.create_scene(SceneKey("Studio", SceneRole.AUTHORING))
    expected = {
        "name": "Headset", "kind": "xr_stereo", "width": 320, "height": 200,
        "color_format": "rgba8", "color_encoding": "srgb", "depth_format": "depth24",
        "clear_color": [0.125, 0.25, 0.5, 1.0], "clear_depth": 0.5, "layer_mask": "0x7",
        "pipeline_params": {"input_texture": "FovTarget", "mask": "file:texture-uuid-noise"},
    }
    mount = scene_render_mount(scene)
    mount.add_render_target_config(deserialize_render_target_config(expected))
    # A scene may only supply textures and have no display of its own.
    assert model.attach_scene(scene) == []
    live, = engine.render_topology.render_targets(scene)
    assert model.is_scene_attached(scene)
    assert model.attach_scene(scene) == []
    assert live.alive and live.kind == "xr_stereo"
    assert (live.width, live.height) == (320, 200)
    assert (live.color_format, live.color_encoding, live.depth_format) == ("rgba8", "srgb", "depth24")
    assert live.clear_color_enabled and list(live.clear_linear_color) == expected["clear_color"]
    assert live.clear_depth_enabled and live.clear_depth_value == 0.5
    assert live.pipeline_params == expected["pipeline_params"] and live.layer_mask == 7

    model.sync_render_target_configs_to_scene(scene)
    assert model.detach_scene(scene) == set()
    assert not live.alive
    restored = engine.scene_manager.create_scene(SceneKey("Restored", SceneRole.AUTHORING))
    restored.load_from_data(scene.serialize())
    config, = scene_render_mount(restored).render_target_configs
    assert serialize_render_target_config(config) == expected


def test_sync_and_remove_target_respect_scene_and_viewport_ownership(engine, offscreen_display):
    model = RenderingModel(engine.rendering_manager)
    scene = engine.scene_manager.create_scene(SceneKey("Studio", SceneRole.AUTHORING))
    other = engine.scene_manager.create_scene(SceneKey("Other", SceneRole.AUTHORING))
    mount = scene_render_mount(scene)
    mount.add_render_target_config(RenderTargetConfig())
    display = offscreen_display(name="Main")
    model.manager.add_display(display, "Main")
    external = render_target_new("External")
    external.scene = scene
    try:
        for owner in (other, scene):
            target = render_target_new("Shared")
            target.scene = owner
            model.manager.register_managed_render_target(target)
        preview = display.create_viewport(scene, None, name="Preview")
        preview.render_target = external
        views = [display.create_viewport(scene, None, name=name) for name in ("Left", "Right")]
        for viewport in views:
            viewport.render_target = target

        model.sync_render_target_configs_to_scene(scene)
        config, = mount.render_target_configs
        assert config.name == "Shared"
        model.remove_render_target(target, scene)
        assert not target.alive and not mount.render_target_configs
        assert all(viewport.render_target is None for viewport in views)
        assert preview.render_target.name == "External"
        remaining, = model.manager.managed_render_targets
        assert remaining.scene.equal(other)
    finally:
        model.detach_scene(other)
        model.manager.remove_display(display)
        display.destroy()
        external.free()
