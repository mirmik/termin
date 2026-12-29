from types import SimpleNamespace
from unittest.mock import Mock

import pytest


@pytest.fixture
def player_runtime():
    from termin.bootstrap import bootstrap_player, shutdown_player

    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def scene(player_runtime):
    from termin.scene import TcScene

    scene = TcScene.create("editor-test")
    yield scene
    scene.destroy()


@pytest.fixture
def viewport_display(scene, request):
    from termin.render_framework import render_target_new
    from termin.viewport import Viewport

    target = render_target_new("Main")
    request.addfinalizer(target.free)
    viewport = Viewport("Game", scene, render_target=target)
    request.addfinalizer(viewport.destroy)
    return SimpleNamespace(
        name="Editor", handle=(10, 1), get_size=lambda: (1280, 720), viewports=[viewport],
    )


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
def text_document(document):
    """Keep the text measurer alive through layout and painting."""
    from termin.editor_native.ui_host import resolve_native_ui_font
    from termin.gui_native import DrawListRenderer

    renderer = DrawListRenderer()
    try:
        assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
        renderer.bind_text_measurer(document)
        yield document
    finally:
        renderer.release_gpu()


@pytest.fixture
def click_widget():
    from termin.gui_native import EventResult, PointerEvent, PointerEventType

    def click(widget):
        bounds = widget.bounds
        event = PointerEvent()
        event.x = bounds.x + bounds.width * 0.5
        event.y = bounds.y + bounds.height * 0.5
        for phase in (PointerEventType.Down, PointerEventType.Up):
            event.type = phase
            assert widget.dispatch_pointer_event(event) == EventResult.Handled, phase

    return click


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
