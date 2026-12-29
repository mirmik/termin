import os
from pathlib import Path
from unittest.mock import Mock, call

import numpy as np
import pytest

from termin.base import Key
from termin.editor.run_editor import _parse_editor_args
from termin.editor_core.menu_bar_model import build_editor_menu_inventory
from termin.editor_native import ui_host
from termin.editor_native.editor_composition import EditorComposition
from termin.editor_native.editor_session import EditorSessionStage
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.shell import NativeMenuActivationRoute, build_native_editor_shell
from termin.editor_native.ui_host import EditorWindowRegistry, resolve_native_ui_font
from termin.gui_native import CommandKind, DrawCommandType, DrawList, KeyCode, PaintContext, Rect, StyleRole


@pytest.fixture
def host(make_ui_host):
    return make_ui_host()


@pytest.mark.parametrize("offscreen", [True, False])
def test_console_close_keeps_main_content_alive_until_platform_shutdown(make_ui_host, offscreen):
    host = make_ui_host(offscreen=offscreen)
    target = host.composition if offscreen else host.adapter
    stage = EditorSessionStage("platform")
    stage.add_cleanup("release main content", host.close)
    composition = EditorComposition(host, None, host.window, None, not offscreen)
    composition.bind_main_window_close(stage)

    host.close()
    host.close()
    if offscreen:
        target.request_close.assert_called()
    else:
        host.window.set_should_close.assert_called_with(True)
    target.close.assert_not_called()
    stage.close()
    host.close()
    target.close.assert_called_once_with()


def test_editor_window_registry_routes_renders_and_closes_secondary_windows(host, request):
    windows = host.window_manager
    windows.create_window.return_value = 2
    windows.pump_events.return_value = 1
    registry = EditorWindowRegistry(windows, 1, host)
    request.addfinalizer(registry.close)
    host.apply_font_size(19)
    closed = Mock()
    secondary = registry.create_window("Debugger", 800, 600, on_close=closed)
    content = secondary.content
    assert content.graphics is host.graphics
    assert content.document.theme.role(StyleRole.Label).base.font_size == 19
    assert ui_host.GuiWindowAdapter.call_args.kwargs["enable_text_input"] is False
    assert registry.service_platform_events() == 1
    windows.pump_events.assert_called_once_with()
    for adapter in (host.adapter, content.adapter):
        adapter.consume_pending_events.assert_not_called()
        adapter.close.assert_not_called()

    assert registry.poll_events() == (True, 1)
    secondary.request_render_update()
    content.adapter.request_repaint.assert_called_once_with()
    content.adapter.render_ready = True
    assert registry.render_requested() == 1
    content.adapter.render_frame.assert_called_once_with()
    host.adapter.render_frame.assert_not_called()

    content.adapter.should_close = True
    assert registry.poll_events() == (True, 1)
    assert secondary.closed and not registry.windows
    closed.assert_called_once_with()
    content.adapter.close.assert_called_once_with()
    windows.destroy_window.assert_called_once_with(2)
    assert not content.document.valid
    host.adapter.should_close = True
    assert registry.poll_events() == (False, 1)
    registry.close()
    host.adapter.close.assert_called_once_with()
    windows.close.assert_called_once_with()


def test_native_menu_activation_route_filters_local_command_id_collisions():
    menu, routed = Mock(), Mock()
    route = NativeMenuActivationRoute(menu, 1)
    assert route.connect_activated(routed) is menu.connect_activated.return_value
    activate = menu.connect_activated.call_args.args[0]
    activate(0, 1, "file-command")
    activate(1, 1, "edit-command")
    routed.assert_called_once_with(1, 1, "edit-command")


def test_native_ui_key_codes_match_canonical_platform_values():
    platform = {key.name.replace("_", ""): key.value for key in Key}
    native = {code.name.upper(): code.value for code in KeyCode}
    shared = native.keys() & platform.keys()
    assert {"UNKNOWN", "ESCAPE", "BACKSPACE", "DELETE", "LEFT", "F12", "S"} <= shared
    for name in shared:
        assert native[name] == platform[name], name


def test_native_ui_event_policy_intercepts_file_drop_without_owning_event_dispatch(host):
    drop = Mock(return_value=True)
    host.event_policy.file_drop_handler = drop
    assert host._intercept_event({
        "type": "file_drop", "path": "/tmp/scene.glb", "x": 20.0, "y": 30.0, "mods": 1,
    })
    drop.assert_called_once_with("/tmp/scene.glb", 20.0, 30.0, 1)


def test_native_ui_event_policy_consumes_enabled_shortcut_and_ignores_repeats(host):
    shell = build_native_editor_shell(host.document)
    host.event_policy.shortcut_dispatcher = shell.menu_bar.dispatch_shortcut
    activated = Mock()
    shell.menu_route("edit").connect_activated(activated)
    key = {"type": "key_down", "key": Key.Z.value, "mods": 2}
    assert not host._intercept_event(key)
    shell.edit_menu_model.set_enabled(shell.undo_command, True)
    assert host._intercept_event(key)
    assert not host._intercept_event({**key, "repeat": True})
    activated.assert_called_once()
    assert activated.call_args.args[1] == shell.undo_command


def test_completed_scene_render_requests_ui_presentation(host):
    from termin.editor_native.native_bootstrap import complete_editor_scene_render

    events = Mock()
    events.attach_mock(host.adapter.request_repaint, "present")
    complete_editor_scene_render(events.viewport, host)
    assert events.mock_calls == [call.viewport.after_render(), call.present()]


def test_font_override_precedence_and_missing_files(monkeypatch, tmp_path):
    explicit, environment = tmp_path / "chosen.ttf", tmp_path / "env.ttf"
    monkeypatch.setenv("TERMIN_UI_FONT", str(environment))
    with pytest.raises(FileNotFoundError, match="TERMIN_UI_FONT"):
        resolve_native_ui_font()
    environment.touch()
    assert resolve_native_ui_font() == environment
    with pytest.raises(FileNotFoundError, match="missing file"):
        resolve_native_ui_font(explicit)
    explicit.touch()
    assert resolve_native_ui_font(explicit) == explicit


def test_native_ui_font_follows_runtime_sdk_outside_checkout(monkeypatch, tmp_path):
    monkeypatch.delenv("TERMIN_UI_FONT", raising=False)
    monkeypatch.chdir(tmp_path)
    relative = Path("share/termin/fonts/DroidSans.ttf")
    installed = Path(os.environ["TERMIN_SDK"]).resolve() / relative
    assert installed.is_file() and resolve_native_ui_font() == installed

    relocated = tmp_path / "runtime-sdk"
    (relocated / relative).parent.mkdir(parents=True)
    (relocated / relative).touch()
    monkeypatch.setenv("TERMIN_SDK", str(relocated))
    assert resolve_native_ui_font() == relocated / relative


@pytest.fixture
def shell(text_document):
    return build_native_editor_shell(text_document)


def test_native_editor_shell_has_stable_headless_root_and_chrome(shell, text_document):
    document = text_document
    assert shell.root.stable_id == "editor.root"
    assert shell.central.stable_id == "editor.central"
    assert shell.workspace_host.stable_id == "editor.workspace-host"
    assert shell.inspector_host.stable_id == "editor.inspector-host"
    assert shell.profiler_host.stable_id == "editor.profiler-host"
    for side, splitter in (("main", shell.main_splitter), ("left", shell.left_splitter),
                           ("right", shell.right_splitter)):
        assert splitter.widget.stable_id == f"editor.{side}-splitter"
    for name, tabs, pages in (
        ("navigation", shell.navigation_tabs, [
            ("Scene", "hierarchy", shell.hierarchy_host), ("Rendering", "rendering", shell.rendering_host),
        ]),
        ("bottom", shell.bottom_tabs, [
            ("Project", "project", shell.project_host), ("Console", "console", shell.console_host),
            ("Python Console", "python-console", shell.python_console_host),
        ]),
    ):
        assert tabs.widget.stable_id == f"editor.{name}-tabs"
        assert tabs.page_count == len(pages)
        for i, (title, key, page) in enumerate(pages):
            assert page.stable_id == f"editor.{key}-host"
            assert tabs.page_title(i) == title and tabs.page_handle(i) == page.handle

    def layout(width, height):
        document.layout_roots(Rect(0, 0, width, height))
        workspace = shell.workspace_host.bounds
        play, pause = shell.tool_bar.item_rects
        assert (play.x + pause.x + pause.width) / 2 == pytest.approx(workspace.x + workspace.width / 2)
        assert shell.hierarchy_host.bounds.x < workspace.x < shell.inspector_host.bounds.x
        assert shell.project_host.bounds.y > workspace.y
        assert shell.project_host.bounds.width == pytest.approx(shell.central.bounds.width)

    layout(1280, 720)
    assert shell.tool_bar.widget.bounds.height == pytest.approx(EDITOR_UI_METRICS.toolbar)
    assert shell.toolbar_model.command(shell.toolbar_play_command).data.icon_id == ""
    assert shell.status_bar.displayed_text == "Ready | Native editor host"
    draw_list = DrawList()
    document.paint(PaintContext(draw_list))
    assert shell.status_bar.displayed_text in {
        command.text for command in draw_list.commands if command.type == DrawCommandType.Text
    }

    layout(2048, 1152)
    navigation_width = shell.navigation_tabs.widget.bounds.width
    bottom_height = shell.bottom_tabs.widget.bounds.height
    assert navigation_width == pytest.approx(225.0, abs=3.0)
    assert shell.inspector_host.bounds.width == pytest.approx(360.0, abs=1.0)
    assert bottom_height == pytest.approx(306.0, abs=4.0)
    shell.left_splitter.split_fraction = 0.30
    shell.main_splitter.split_fraction = 0.55
    layout(2048, 1152)
    assert shell.navigation_tabs.widget.bounds.width > navigation_width
    assert shell.bottom_tabs.widget.bounds.height > bottom_height


def test_native_editor_shell_projects_prefab_editing_chrome(shell):
    def check(editing):
        assert shell.prefab_tool_bar.widget.visible is editing
        assert shell.toolbar_model.command(shell.toolbar_play_command).data.enabled is not editing

    check(False)
    shell.set_prefab_editing(True, "Guard")
    check(True)
    assert shell.prefab_toolbar_model.command(shell.prefab_label_command).data.label == "Editing Prefab: Guard"
    shell.set_prefab_editing(False)
    check(False)


def test_native_shell_projects_the_canonical_menu_inventory(debug_menu):
    shell, activate = debug_menu
    for entry, spec in zip(shell.menu_bar.entries, build_editor_menu_inventory(), strict=True):
        assert (entry.stable_id, entry.label) == (spec.name.lower(), spec.name)
        if entry.stable_id == "file":
            commands = {command.data.stable_id for command in entry.menu.commands}
            assert commands.isdisjoint({"new-project", "open-project", "load-components"})
        for index, item in enumerate(spec.items, start=1):
            command = entry.menu.command(index).data
            if item is None:
                assert command.kind == CommandKind.Separator
            else:
                assert (command.label, command.shortcut) == (item.label, item.shortcut or "")
    game = shell.game_menu_model
    assert game.command(shell.build_profiles_command).data.label == "Build Profiles..."
    assert game.command(shell.install_selected_profile_command).data.label == "Install Selected Profile"
    frustums = shell.camera_frustums_command
    assert shell.debug_menu_model.command(frustums).data.checkable
    for checked in (True, False):
        activate(frustums)
        assert shell.debug_menu_model.command(frustums).data.checked is checked


@pytest.mark.parametrize("args, composition, frames, size, backend", [
    ([], "windowed", 0, (1280, 720), "vulkan"),
    (["--headless"], "offscreen", 1, (1280, 720), "vulkan"),
    (["--offscreen-size", "640x360", "--offscreen-backend", "d3d11", "--frames", "3"],
     "offscreen", 3, (640, 360), "d3d11"),
])
def test_editor_cli_launch_mode(monkeypatch, args, composition, frames, size, backend):
    monkeypatch.setattr("sys.argv", ["termin_editor", *args])
    options = _parse_editor_args()
    assert options.exit_code is None
    assert (options.composition, options.frames) == (composition, frames)
    assert ((options.width, options.height), options.backend) == (size, backend)


@pytest.mark.parametrize("args, message", [
    (["--ui=native"], "only supported frontend"),
    (["--offscreen-size", "640-by-360"], "WIDTHxHEIGHT"),
])
def test_editor_cli_rejects_invalid_options(monkeypatch, capsys, args, message):
    monkeypatch.setattr("sys.argv", ["termin_editor", *args])
    assert _parse_editor_args().exit_code == 1
    assert message in capsys.readouterr().out


def test_native_ui_host_pre_render_runs_before_document_paint(host):
    before_paint = host.adapter.set_before_frame_callback.call_args.args[0]
    contexts = []

    def render_frame():
        before_paint()
        assert contexts == [host.context]
        return True

    def pre_render(context):
        contexts.append(context)
        host.request_render_update()

    host.adapter.render_frame.side_effect = render_frame
    host.add_pre_render_callback(pre_render)
    assert host.render()
    host.adapter.request_repaint.assert_called_once_with()


@pytest.mark.parametrize("offscreen", [True, False])
def test_preview_uploads_once_and_releases_live_widget_texture(make_ui_host, offscreen):
    from termin.graphics import TextureEncoding

    host = make_ui_host(offscreen=offscreen)
    if not offscreen:
        host.adapter.render_frame.side_effect = host.adapter.set_before_frame_callback.call_args.args[0]
    image = Mock(handle=host.document.create_image_widget().handle)
    upload = host.context.create_texture_rgba8
    for channels, options, size in [(3, {}, (128, 64)), (4, {"max_dimension": None}, (384, 192))]:
        upload.reset_mock()
        host.context.destroy_texture.reset_mock()
        image.reset_mock()
        pixels = np.full((192, 384, channels), [12, 34, 56, 78][:channels], dtype=np.uint8)
        release = host.register_image_preview(image, pixels, **options)
        host.render()
        host.render()
        upload.assert_called_once()
        width, height, rgba, encoding = upload.call_args.args
        assert (width, height) == size
        assert encoding == TextureEncoding.SRGB
        assert rgba.shape == (height, width, 4)
        assert np.all(rgba == [12, 34, 56, 255 if channels == 3 else 78])
        texture, intrinsic = image.set_texture.call_args.args
        assert texture is upload.return_value
        assert (intrinsic.width, intrinsic.height) == size
        release()
        release()
        image.clear_texture.assert_called_once_with()
        host.context.destroy_texture.assert_called_once_with(texture)


def test_native_ui_host_applies_font_size_to_all_theme_roles(host):
    host.apply_font_size(18.0)
    for role in StyleRole:
        assert host.document.theme.role(role).base.font_size == 18.0
    host.adapter.request_repaint.assert_called_once_with()
