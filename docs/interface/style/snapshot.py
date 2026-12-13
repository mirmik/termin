"""Выгрузить тему документа и снять три состояния кнопки в Termin Graphics."""

import argparse
import json
from pathlib import Path

from termin.gui_native import (
    OffscreenGuiComposition, PointerEvent, PointerEventType, SrgbColor,
    StyleField, StyleOverride, StyleOverrideFlag, StyleRole, StyleState,
    Theme,
)


def rgba(color):
    return [round(c, 6) for c in (color.r, color.g, color.b, color.a)]


def values(style, fields=StyleField.All):
    data = {
        StyleField.Background: rgba(style.background),
        StyleField.Foreground: rgba(style.foreground),
        StyleField.Border: rgba(style.border),
        StyleField.Accent: rgba(style.accent),
        StyleField.BorderWidth: style.border_width,
        StyleField.CornerRadius: style.corner_radius,
        StyleField.FontSize: style.font_size,
        StyleField.FontRole: style.font_role.name,
        StyleField.PaddingLeft: style.padding_left,
        StyleField.PaddingTop: style.padding_top,
        StyleField.PaddingRight: style.padding_right,
        StyleField.PaddingBottom: style.padding_bottom,
        StyleField.Spacing: style.spacing,
        StyleField.MinWidth: style.min_width,
        StyleField.MinHeight: style.min_height,
    }
    return {field.name: value for field, value in data.items() if field & fields}


def colors(inherit):
    override = StyleOverride()
    override.fields = StyleField.Background
    if inherit:
        override.flags = int(StyleOverrideFlag.Inherit)
        override.value.background = SrgbColor(0.13, 0.37, 0.41, 1)
    else:
        override.value.background = SrgbColor(0.48, 0.22, 0.12, 1)
    return override


def states(role):
    return (
        (StyleState.Hovered, role.hovered),
        (StyleState.Pressed, role.pressed),
        (StyleState.Focused, role.focused),
        (StyleState.Checked, role.checked),
        (StyleState.Disabled, role.disabled),
    )


def snapshot():
    theme = Theme()
    result = {}
    for role in StyleRole:
        style = theme.role(role)
        layers = {"base": values(style.base)}
        for state, override in states(style):
            layers[state.name] = values(override.value, override.fields)
        result[role.name] = layers
    return dict(roles=result, parent=values(colors(True).value, StyleField.Background),
                local=values(colors(False).value, StyleField.Background))


def frames(directory, inherited):
    import numpy as np
    from termin.image import write_png_rgba8_file

    screen = OffscreenGuiComposition(width=184, height=44, continuous_rendering=False)
    try:
        doc = screen.document
        row = doc.create_hstack()
        button = doc.create_button("Зажечь маяк").widget
        doc.add_root(row.handle)
        row.add_child(button)
        if inherited:
            row.widget.style_override = colors(True)
        prefix = "parent" if inherited else "theme"
        for name, kind in (("idle", None), ("hover", PointerEventType.Move),
                           ("down", PointerEventType.Down)):
            if kind is not None:
                event = PointerEvent()
                event.type, event.x, event.y = kind, 120, 18
                doc.dispatch_pointer_event(event)
            if not screen.render_frame():
                raise RuntimeError(f"Не получен кадр {prefix}/{name}")
            pixels = np.clip(screen.read_frame_rgba_float(), 0, 1)
            rgb = pixels[..., :3]
            rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
            np.testing.assert_allclose(pixels[18, 12], rgba(button.resolve_style().background),
                                       atol=0.001)
            pixels8 = np.rint(pixels * 255).astype(np.uint8)
            write_png_rgba8_file(directory / f"{prefix}-{name}.png", pixels8)
    finally:
        screen.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--images", action="store_true", help="Отрисовать также шесть кадров")
    args = parser.parse_args()
    args.directory.mkdir(parents=True, exist_ok=True)
    data = json.dumps(snapshot(), ensure_ascii=False, separators=(",", ":"))
    (args.directory / "theme.js").write_text(
        'document.getElementById("native-theme").snapshot = ' + data + ";\n",
        encoding="utf-8",
    )
    if args.images:
        frames(args.directory, False)
        frames(args.directory, True)
