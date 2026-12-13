"""Снимок штатного диалога SpaceMouse и результаты поиска в каждой точке."""

import json
from pathlib import Path
import sys

import numpy as np

from termin.editor_core.spacemouse_controller import SpaceMouseController
from termin.editor_core.spacemouse_settings_model import SpaceMouseSettingsController
from termin.editor_native.spacemouse_settings_dialog import build_native_spacemouse_settings_dialog
from termin.gui_native import (
    DrawCommandType, DrawList, EventResult, OffscreenGuiComposition, PaintContext,
    PointerEvent, PointerEventType, Rect,
)
from termin.image import write_png_rgba8_file

WIDTH, HEIGHT = 540, 680
POINT = (174, 335)


def image(screen, path):
    if not screen.render_frame():
        raise RuntimeError(f"Нет кадра для {path}")
    rgba = np.clip(screen.read_frame_rgba_float(), 0, 1)
    rgb = rgba[..., :3]
    rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    write_png_rgba8_file(path, np.rint(rgba * 255).astype(np.uint8))


def nodes(doc):
    result = {}
    for entry in doc.inspect_snapshot()["widgets"]:
        handle = entry["handle"]
        ref = doc.ref(handle)
        box = ref.bounds_in_document
        pref = ref.preferred_size
        parent = entry["parent"]
        name = ref.debug_name
        if entry["type_name"] == "termin.gui.Label":
            commands = DrawList()
            ref.paint(PaintContext(commands))
            name = " ".join(c.text for c in commands.commands if c.type == DrawCommandType.Text)
        result[handle.index] = dict(
            name=name, type=entry["type_name"], role=ref.style_role.name,
            parent=parent.index if parent is not None else None,
            bounds=[box.x, box.y, box.width, box.height],
            preferred=[pref.width, pref.height],
        )
    return result


def scan(doc, widgets):
    # Внутри полосы все строки равны. Левые и верхние границы включены.
    bands = []
    for y in range(HEIGHT):
        runs = []
        for x in range(WIDTH):
            handle = doc.hit_test(x + 0.5, y + 0.5)
            key = handle.index if handle.index in widgets else None
            if not runs or runs[-1][1] != key:
                runs.append([x, key])
        if not bands or bands[-1][1] != runs:
            bands.append([y, runs])
    return bands


def measure(directory):
    screen = OffscreenGuiComposition(width=WIDTH, height=HEIGHT, continuous_rendering=False)
    doc = screen.document
    try:
        device = SpaceMouseController()
        panel = build_native_spacemouse_settings_dialog(
            doc, SpaceMouseSettingsController(device),
            viewport=lambda: Rect(0, 0, WIDTH, HEIGHT), request_render=screen.request_repaint,
        )
        try:
            if not panel.show():
                raise RuntimeError("Не удалось открыть настройки SpaceMouse")
            image(screen, directory / "before.png")
            widgets = nodes(doc)
            bands = scan(doc, widgets)

            event = PointerEvent()
            event.x, event.y = POINT
            assert doc.hit_test(*POINT) == panel.inversions[0].handle
            assert not device.invert_x
            for kind in (PointerEventType.Down, PointerEventType.Up):
                event.type = kind
                result = doc.dispatch_pointer_event(event)
                assert result == EventResult.Handled
            image(screen, directory / "after.png")
            assert device.invert_x and panel.inversions[0].checked
            assert widgets == nodes(doc) and bands == scan(doc, widgets)
            return dict(size=[WIDTH, HEIGHT], point=POINT, widgets=widgets, bands=bands)
        finally:
            panel.close()
    finally:
        screen.close()


if __name__ == "__main__":
    target = Path(sys.argv[1])
    target.mkdir(parents=True, exist_ok=True)
    data = json.dumps(measure(target), ensure_ascii=False, separators=(",", ":"))
    (target / "bounds.js").write_text(
        'document.getElementById("editor-measures").snapshot = ' + data + ";\n",
        encoding="utf-8",
    )
