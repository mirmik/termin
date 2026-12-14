"""Exercise the display router, viewport managers and Python scene handlers together."""
import os
from pathlib import Path
import subprocess
import sys


def _check_mouse(display, probe):
    # The first move into the left half is part of the drag on the right.
    assert display.dispatch_pointer_button(620, 140, 0, 1, 0)
    assert display.dispatch_pointer_move(370, 140)
    assert display.dispatch_wheel(360, 150, 0, -1, 0)
    assert probe.events == [
        ("move", "right", 220, 140, 0, 0),
        ("button", "right", 220, 140, 0, 1),
        ("move", "right", -30, 140, -250, 0),
        ("move", "right", -40, 150, -10, 10),
        ("wheel", "right", -40, 150, 0, -1),
    ]
    probe.events.clear()
    assert display.dispatch_pointer_button(353, 148, 1, 1, 0)
    assert display.dispatch_pointer_button(340, 148, 0, 0, 0)
    assert display.dispatch_pointer_move(335, 144)
    assert display.dispatch_pointer_button(-10, 160, 1, 0, 0)
    assert display.dispatch_wheel(250, 130, 1, 2, 0)
    assert display.dispatch_pointer_move(256, 127)
    assert display.dispatch_key(65, 0, 1, 0)
    assert probe.events == [
        ("move", "right", -47, 148, -7, -2),
        ("button", "right", -47, 148, 1, 1),
        ("move", "right", -60, 148, -13, 0),
        ("button", "right", -60, 148, 0, 0),
        ("move", "right", -65, 144, -5, -4),
        ("move", "right", -410, 160, -345, 16),
        ("button", "right", -410, 160, 1, 0),
        ("move", "left", 250, 130, 0, 0),
        ("wheel", "left", 250, 130, 1, 2),
        ("move", "left", 256, 127, 6, -3),
        ("key", "right", 65),
    ]


def _check_focus(display, manager, views, probe, observer):
    from termin.display import _input_manager_on_pointer
    from termin.input import INPUT_SOURCE_RUNTIME, InputFocusEvent, TextEvent

    # The default keyboard recipient needs a reset even before the first click.
    assert display.dispatch_key(87, 0, 1, 0)
    assert probe.held == {87}
    assert display.dispatch_pointer_button(620, 140, 0, 1, 0)
    assert not probe.held
    assert probe.focus == observer.focus == [("left", INPUT_SOURCE_RUNTIME)]
    assert isinstance(probe.last_focus, InputFocusEvent)
    assert display.dispatch_key(65, 0, 1, 0)
    assert display.dispatch_text_utf8("Ж🙂")
    assert display.dispatch_text(ord("猫"))
    assert [e.text for e in probe.texts] == ["Ж🙂", "猫"]
    assert all(isinstance(e, TextEvent) and e.viewport.name == "right"
               and e.source == INPUT_SOURCE_RUNTIME for e in probe.texts)
    assert not observer.texts  # The first handler consumed the text.

    def touch(pid, phase, x):
        _input_manager_on_pointer(display.tc_input_manager_ptr, pid, 1, phase, x, 70, 1.0)

    touch(7, 0, 680)
    probe.events.clear()
    assert display.dispatch_focus_lost()
    assert not probe.held
    assert probe.events == [("lost", "left"), ("pointer", "right", 7, 3, 0), ("lost", "right")]
    assert probe.focus == observer.focus
    assert display.dispatch_pointer_move(10, 100)
    assert probe.events[-1] == ("move", "left", 10, 100, 0, 0)
    # Losing focus dropped the left button. A right click cannot revive it.
    assert display.dispatch_pointer_button(10, 100, 1, 1, 0)
    assert display.dispatch_pointer_button(10, 100, 1, 0, 0)
    assert display.dispatch_pointer_move(450, 155)
    assert probe.events[-1] == ("move", "right", 50, 155, 0, 0)

    # Moving keyboard focus between contacts must not cancel the first contact.
    touch(8, 0, 600)
    touch(9, 0, 100)
    touch(8, 1, 300)
    assert probe.events[-1] == ("pointer", "right", 8, 1, -300)
    touch(8, 2, 300)
    touch(9, 2, 100)
    assert display.dispatch_key(87, 0, 1, 0)
    assert probe.held == {87}
    probe.events.clear()
    display.remove_viewport(views[0])
    assert manager.remove_viewport(*views[0]._viewport_handle())
    assert probe.events == [("lost", "left")]
    assert not probe.held
    assert display.dispatch_key(65, 0, 1, 0)
    assert probe.events[-1] == ("key", "right", 65)


def _run(case):
    import termin.bootstrap
    from termin.display import BasicDisplayInputManager, Display
    from termin.engine import EngineCore
    from termin.graphics import backend_is_compiled
    from termin.input import INPUT_SOURCE_EDITOR, InputComponent
    from termin.scene import TcScene
    from termin.viewport import Viewport

    class Probe(InputComponent):
        def __init__(self):
            super().__init__()
            self.events = []
            self.focus = []
            self.texts = []
            self.held = set()

        def on_mouse_move(self, e):
            self.events.append(("move", e.viewport.name, e.x, e.y, e.dx, e.dy))

        def on_mouse_button(self, e):
            self.events.append(("button", e.viewport.name, e.x, e.y, e.button, e.action))

        def on_scroll(self, e):
            self.events.append(("wheel", e.viewport.name, e.x, e.y, e.xoffset, e.yoffset))

        def on_key(self, e):
            self.events.append(("key", e.viewport.name, e.key))
            if e.action:
                self.held.add(e.key)
            else:
                self.held.discard(e.key)

        def on_pointer(self, e):
            self.events.append(("pointer", e.viewport.name, e.pointer_id, e.phase, e.dx))

        def on_text(self, e):
            self.texts.append(e)
            e.handled = True

        def on_focus_lost(self, e):
            self.last_focus = e
            self.events.append(("lost", e.viewport.name))
            self.focus.append((e.viewport.name, e.source))
            self.held.clear()

    if not backend_is_compiled("vulkan"):
        sys.exit(77)
    termin.bootstrap.bootstrap_player()
    engine = EngineCore()
    renderer = engine.rendering_manager.render_engine
    renderer.ensure_tgfx2()
    if renderer.tgfx2_device is None:
        engine.shutdown()
        termin.bootstrap.shutdown_player()
        sys.exit(77)
    display = Display.offscreen(renderer.tgfx2_device, 800, 400)
    scene = TcScene.create("input-test")
    manager = BasicDisplayInputManager(display.handle)
    views = []
    try:
        probe, observer, filtered = Probe(), Probe(), Probe()
        probe.input_priority = 10
        filtered.input_source_mask = INPUT_SOURCE_EDITOR
        for name, handler in (("primary", probe), ("observer", observer), ("editor", filtered)):
            scene.create_entity(name).add_component(handler)
        for name, x in (("left", 0.0), ("right", 0.5)):
            view = Viewport(name, scene, rect=(x, 0.0, 0.5, 1.0))
            views.append(view)
            display.add_viewport(view)
            assert manager.add_viewport(*view._viewport_handle())
        if case == "mouse":
            _check_mouse(display, probe)
        else:
            _check_focus(display, manager, views, probe, observer)
        assert not filtered.events and not filtered.texts
    finally:
        manager.close()
        display.destroy()
        for view in views:
            if view.is_valid():
                view.destroy()
        scene.destroy()
        engine.shutdown()
        termin.bootstrap.shutdown_player()


def _run_isolated(case):
    import pytest

    result = subprocess.run(
        [sys.executable, "-B", str(Path(__file__).resolve()), case],
        env={**os.environ, "TERMIN_BACKEND": "vulkan"},
        capture_output=True, text=True, timeout=60, check=False,
    )
    if result.returncode == 77:
        pytest.skip("Offscreen Vulkan device unavailable")
    assert result.returncode == 0, result.stdout + result.stderr


def test_mouse_capture_across_viewports():
    _run_isolated("mouse")


def test_keyboard_focus_text_and_pointer_cancellation():
    _run_isolated("focus")


if __name__ == "__main__":
    _run(sys.argv[1])
