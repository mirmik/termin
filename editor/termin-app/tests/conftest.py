from contextlib import ExitStack, contextmanager
from functools import partial
from pathlib import Path
import subprocess
from unittest.mock import Mock

import pytest


@pytest.fixture
def build_templates(tmp_path):
    from termin.editor_native.build_profiles_window import default_build_profile_templates

    root = tmp_path / "Project"
    scene = Path("Scenes/Main.scene")
    (root / scene).parent.mkdir(parents=True)
    (root / scene).write_text("{}", encoding="utf-8")
    (root / "Project.terminproj").write_text('{"name": "Project"}', encoding="utf-8")
    return default_build_profile_templates(root, scene)


@pytest.fixture
def build_store(build_templates):
    from termin.editor_core.build_profiles_model import BuildProfileStorePersistence

    root = build_templates[0].profile.project_root
    return BuildProfileStorePersistence(root, root / "project_settings" / "build_profiles.json")


@pytest.fixture
def recent_projects(tmp_path, monkeypatch):
    from termin.launcher import recent

    monkeypatch.setattr(recent, "CONFIG_DIR", str(tmp_path))
    monkeypatch.setattr(recent, "RECENT_FILE", str(tmp_path / "recent.json"))
    return recent.RecentProjects()


@pytest.fixture
def player_runtime():
    from termin.bootstrap import bootstrap_player, shutdown_player

    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def engine():
    from termin.bootstrap import bootstrap_runtime
    from termin.engine import EngineCore

    bootstrap_runtime()
    engine = EngineCore()
    yield engine
    assert engine.shutdown()


@pytest.fixture
def resource_manager():
    from termin.default_assets.resource_manager import DefaultResourceManager

    manager = DefaultResourceManager()
    yield manager
    manager.clear_runtime_state()


@pytest.fixture
def scene(player_runtime):
    from termin.scene import TcScene

    scene = TcScene.create("editor-test")
    yield scene
    scene.destroy()


@pytest.fixture
def edit_layer():
    """Reopen a saved layer and check the live scene against its document before closing."""
    from termin.editor_core.scene_editing_session import SceneEditingSession
    from termin.editor_core.undo_stack import UndoStack
    from termin.scene import TcScene
    from termin.scene.scene_document import read_scene_chain

    @contextmanager
    def open_session(root, path, *, get_prefab_by_uuid=None):
        session = SceneEditingSession(read_scene_chain(root, path), get_prefab_by_uuid=get_prefab_by_uuid)
        scene = TcScene.create(session.document.path.stem, session.document.uuid)
        try:
            scene.load_from_data(session.project())
            session.attach(scene)
            yield session, UndoStack()
            session.check_projection()
        finally:
            scene.destroy()

    return open_session


@pytest.fixture
def open_scene_session(player_runtime, tmp_path, edit_layer):
    return partial(edit_layer, tmp_path)


@pytest.fixture
def run_termin():
    from termin.shader_tools import resolve_sdk_tool

    cli = resolve_sdk_tool("termin", Path(__file__))
    assert cli is not None

    def run(root, *args, status=0):
        result = subprocess.run([cli, *args], cwd=root, capture_output=True, text=True, timeout=60)
        assert result.returncode == status, result.stdout + result.stderr
        return result

    return run


@pytest.fixture
def load_preview():
    from termin.engine import SceneKey, SceneRole
    from termin.project.scene_paths import project_scene_identity
    from termin.scene_preview._worker import _load_scene

    @contextmanager
    def load(services, path):
        root = services.project_root
        identity = project_scene_identity(root, path)
        key = SceneKey(identity, SceneRole.AUTHORING)
        with ExitStack() as cleanup:
            scene = _load_scene(services, root, identity, services.resource_manager, cleanup)
            assert services.scene_manager.get_scene_path(key) == str(root / identity)
            yield scene
        assert not services.scene_manager.has_scene(key)

    return load


@pytest.fixture
def editor_scene(scene):
    from termin.editor_core.resource_loader import register_editor_builtin_resources

    register_editor_builtin_resources(Mock(register_builtin_meshes=Mock(return_value=[])))
    return scene


@pytest.fixture
def surface_factory():
    class Surface:
        def __init__(self, width, height):
            self.size = (width, height)

        def framebuffer_size(self):
            return self.size

        def resize(self, width, height):
            self.size = (width, height)
            return True

        def get_tgfx_color_tex_id(self):
            return 17

        def graphics_domain_key(self):
            return 1

    return Surface


@pytest.fixture
def offscreen_display(monkeypatch, surface_factory):
    """Keep the native display and input path without allocating a GPU surface."""
    from termin.display import Display

    def create(device=None, width=1280, height=720, **options):
        return Display.from_surface(surface_factory(width, height), **options)

    monkeypatch.setattr(Display, "offscreen", create)
    return create


@pytest.fixture
def viewport_display(scene, offscreen_display, request):
    from termin.render_framework import render_target_new

    target = render_target_new("Main")
    request.addfinalizer(target.free)
    display = offscreen_display(name="Editor")
    request.addfinalizer(display.destroy)
    viewport = display.create_viewport(scene, None, name="Game")
    viewport.render_target = target
    return display


@pytest.fixture
def document():
    from termin.gui_native import PresentationMetrics, Size, tc_ui_document_create, tc_ui_document_destroy

    doc = tc_ui_document_create()
    try:
        doc.presentation_metrics = PresentationMetrics.identity(Size(1280, 720))
        yield doc
    finally:
        tc_ui_document_destroy(doc)


@pytest.fixture
def extension_context(document):
    from termin.editor_native.component_extensions import NativeComponentExtensionContext

    return NativeComponentExtensionContext(
        engine=None, document=document, request_render=Mock(), resource_manager=None,
    )


@pytest.fixture
def text_renderer():
    """Keep the text measurer alive through layout and painting."""
    from termin.editor_native.ui_host import resolve_native_ui_font
    from termin.gui_native import DrawListRenderer

    renderer = DrawListRenderer()
    try:
        assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
        yield renderer
    finally:
        renderer.release_gpu()


@pytest.fixture
def text_document(document, text_renderer):
    text_renderer.bind_text_measurer(document)
    return document


@pytest.fixture
def request_ui_render():
    return Mock()


@pytest.fixture
def open_dialog(text_document, request_ui_render):
    """Reopen an editor dialog and check that it releases its overlay and widgets."""
    from termin.gui_native import Rect

    dialogs = []

    def show(build, model, *, close_action="close", **options):
        dialog = build(
            text_document, model, viewport=lambda: Rect(0, 0, 1000, 700),
            request_render=request_ui_render, **options,
        )
        dialogs.append(dialog)
        assert dialog.show()
        assert dialog.dialog.activate(close_action)
        assert dialog.show()
        return dialog

    yield show
    for dialog in reversed(dialogs):
        dialog.close()
    request_ui_render.assert_called()
    assert text_document.overlay_count == text_document.live_widget_count == 0


@pytest.fixture
def editor_viewport(editor_scene, text_document, request_ui_render, offscreen_display):
    from termin.editor_native.editor_viewport import NativeEditorViewport

    viewport = NativeEditorViewport.create(
        text_document, text_document.create_vstack("parent"), device=None,
        rendering_manager=Mock(), scene=editor_scene, request_ui_render=request_ui_render,
    )
    yield viewport
    viewport.close()


@pytest.fixture
def click_widget():
    from termin.gui_native import EventResult, PointerEvent, PointerEventType

    def click(widget, bounds=None):
        if bounds is None:
            bounds = widget.bounds_in_document
        event = PointerEvent()
        event.x = bounds.x + bounds.width * 0.5
        event.y = bounds.y + bounds.height * 0.5
        for phase in (PointerEventType.Down, PointerEventType.Up):
            event.type = phase
            assert widget.dispatch_pointer_event(event) == EventResult.Handled, phase

    return click


@pytest.fixture
def click_label(text_document, click_widget):
    """Click the topmost control with this visible label, including modal actions."""
    from termin.gui_native import DrawCommandType, DrawList, PaintContext, Rect

    def click(label):
        draw = DrawList()
        text_document.paint(PaintContext(draw))
        for command in reversed(draw.commands):
            if command.type == DrawCommandType.Text and command.text == label:
                click_widget(text_document, Rect(command.p0.x, command.p0.y, 0, 0))
                return
        pytest.fail(f"No visible control labelled {label!r}")

    return click


@pytest.fixture
def debug_menu(text_document):
    """Dispatch a Debug command without a default shortcut through the editor menu."""
    from termin.editor_native.shell import build_native_editor_shell
    from termin.gui_native import KeyCode

    shell = build_native_editor_shell(text_document)

    def activate(command_id, connect=None, tool=None):
        if connect is not None:
            connect(shell.menu_route("debug"), command_id, tool)
        command = shell.debug_menu_model.command(command_id).data
        command.shortcut = "F12"
        shell.debug_menu_model.update(command_id, command)
        assert shell.menu_bar.dispatch_shortcut(KeyCode.F12.value, 0)

    return shell, activate


@pytest.fixture
def editor_windows(make_ui_host):
    from termin.editor_native.ui_host import EditorWindowRegistry

    host = make_ui_host()
    registry = EditorWindowRegistry(host.window_manager, host.window_handle, host)
    yield registry
    registry.close()


@pytest.fixture
def make_ui_host(document, monkeypatch, request):
    """Run the editor's content lifecycle without an OS window or a GPU."""
    from termin.editor_native import editor_composition, ui_host

    def create(*, offscreen=False):
        if offscreen:
            composition = Mock(document=document)
            monkeypatch.setattr(editor_composition, "OffscreenGuiComposition", lambda **kw: composition)
            monkeypatch.setattr(editor_composition, "Tgfx2Context", Mock())
            config = editor_composition.EditorCompositionConfig(mode="offscreen")
            host = editor_composition.OffscreenEditorContent(config)
        else:
            adapter = ui_host.GuiWindowAdapter

            def create_adapter(*args, **kwargs):
                return Mock(spec=adapter, should_close=False, render_ready=False, repaint_requested=False)

            monkeypatch.setattr(ui_host, "GuiWindowAdapter", Mock(side_effect=create_adapter))
            host = ui_host.NativeWidgetContent(Mock(), 1, document, graphics=Mock())
        request.addfinalizer(host.close)
        return host

    return create
