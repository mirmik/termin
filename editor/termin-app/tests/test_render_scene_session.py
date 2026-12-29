from unittest.mock import Mock, call

import pytest

from termin.editor_core.render_scene_session import RenderSceneSession
from termin.editor_core.rendering_model import RenderingModel
from termin.engine import SceneKey, SceneRole
from termin.render import RenderTargetConfig, ViewportConfig, scene_render_mount


KEY = SceneKey("Studio", SceneRole.AUTHORING)


@pytest.fixture
def session(engine, offscreen_display):
    scene = engine.scene_manager.create_scene(KEY)
    mount = scene_render_mount(scene)
    target = RenderTargetConfig()
    target.name = "Color"
    mount.add_render_target_config(target)
    viewport = ViewportConfig()
    viewport.name, viewport.display_name = "Preview", "Main"
    mount.add_viewport_config(viewport)

    display = offscreen_display(name="Main")
    workspace = Mock(displays=[])
    workspace.is_editor_display.return_value = False

    def create_display(name):
        if name == display.name:
            workspace.displays.append(display)
            return display
        return None

    engine.rendering_manager.set_display_factory(create_display)
    events = Mock()
    session = RenderSceneSession(
        engine.scene_manager, RenderingModel(engine.rendering_manager), workspace,
        sync_viewports=events.sync, request_render=events.render,
    )
    yield session, scene, display, workspace, events
    engine.rendering_manager.set_display_factory(None)
    engine.rendering_manager.detach_scene_full(scene)
    engine.rendering_manager.remove_display(display)
    display.destroy()


def test_session_restores_only_configured_targets_and_saves_live_edits(session, engine):
    render, scene, display, workspace, events = session
    assert render.attach(KEY)
    viewport, = display.viewports
    target, = engine.render_topology.render_targets(scene)
    assert viewport.render_target is None
    configured_display, configured_view = workspace.configure_viewport_input.call_args.args
    assert configured_display.handle == display.handle
    assert configured_view.handle == viewport.handle
    assert events.mock_calls == [call.sync(), call.render()]

    viewport.render_target = target
    target.name = "Renamed"
    assert render.detach(KEY)
    assert not viewport.is_valid() and not target.alive
    mount = scene_render_mount(scene)
    view_config, = mount.viewport_configs
    target_config, = mount.render_target_configs
    assert view_config.render_target_name == target_config.name == "Renamed"
    workspace.remove_display.assert_called_once_with(display)
    assert events.mock_calls == [call.sync(), call.render()] * 2


@pytest.mark.parametrize("failure, message", [("display", "failed to attach"), ("input", "input failed")])
def test_failed_attach_leaves_no_render_state_or_notifications(session, engine, failure, message):
    render, scene, display, workspace, events = session
    if failure == "display":
        # Native rollback already removed the first viewport when the second display fails.
        extra = ViewportConfig()
        extra.display_name = "Unavailable"
        scene_render_mount(scene).add_viewport_config(extra)
    else:
        # A tab opened by the user before the attempt must survive an input setup failure.
        workspace.displays.append(display)
        engine.rendering_manager.add_display(display)
        workspace.configure_viewport_input.side_effect = RuntimeError("input failed")
    with pytest.raises(RuntimeError, match=message):
        render.attach(KEY)
    assert not engine.render_topology.is_attached(scene)
    assert not display.viewports and not engine.render_topology.render_targets(scene)
    if failure == "display":
        workspace.remove_display.assert_called_once_with(display)
    else:
        workspace.remove_display.assert_not_called()
    assert not events.mock_calls


def test_reconcile_requires_an_engine_attachment_and_drops_empty_pages(session, engine, offscreen_display):
    render, scene, display, workspace, events = session
    with pytest.raises(ValueError, match="does not exist"):
        render.attach(SceneKey("Missing", SceneRole.AUTHORING))
    with pytest.raises(RuntimeError, match="has no render attachment"):
        render.reconcile_attached_scene(scene)
    assert not events.mock_calls

    unused = offscreen_display(name="Old")
    try:
        workspace.displays.append(unused)
        viewport, = engine.rendering_manager.attach_scene(scene)
        render.reconcile_attached_scene(scene)
        assert workspace.configure_viewport_input.call_args.args[1].handle == viewport.handle
        workspace.remove_display.assert_called_once_with(unused)
        assert events.mock_calls == [call.sync(), call.render()]
    finally:
        unused.destroy()
