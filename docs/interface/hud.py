"""Смена масштаба шрифта в одном экземпляре интерфейса Android Render Showcase."""

from pathlib import Path
import sys

from termin.gui_native import (
    DrawCommandType, DrawList, DrawListRenderer, PaintContext,
    PhysicalInsets, Point, PointerEvent, PointerEventType,
    PresentationMetrics, Size, UiScriptLoader,
)


def main(source: Path) -> None:
    font = Path(sys.executable).resolve().parents[1] / "share/termin/fonts/DroidSans.ttf"
    renderer = DrawListRenderer()
    if not renderer.set_default_font_path(str(font), 14):
        raise RuntimeError(f"Не удалось загрузить {font}")

    loaded = UiScriptLoader().load_string(source.read_text(encoding="utf-8"))
    try:
        doc = loaded.document
        renderer.bind_text_measurer(doc)
        button = loaded.named("action")
        button.active = True
        handle = button.widget.handle
        for scale in (1, 1.3, 1.5, 1):
            metrics = PresentationMetrics(
                2, scale, Size(720, 1280), PhysicalInsets(8, 24, 12, 40)
            )
            doc.presentation_metrics = metrics
            doc.layout_roots(doc.presentation_layout_rect)
            assert loaded.named("action").widget.handle == handle and button.active

            commands = DrawList()
            doc.paint_roots(PaintContext(commands))
            lines = [cmd.text for cmd in commands.commands if cmd.type == DrawCommandType.Text]
            point = metrics.physical_to_logical_point(Point(200, 200))
            hit = doc.hit_test(point.x, point.y)
            name = next(name for name in ("action", "hint")
                        if loaded.named(name).widget.handle == hit)

            event = PointerEvent()
            event.x, event.y = point.x, point.y
            event.type = PointerEventType.Down
            result = doc.dispatch_pointer_event(event)
            event.type = PointerEventType.Up
            doc.dispatch_pointer_event(event)
            box = button.widget.bounds
            print(f"{scale:3}   y = {box.y:g} … {box.y + box.height:g}   {name}   {result}")
            print("  ", " / ".join(lines))
    finally:
        loaded.close()


if __name__ == "__main__":
    main(Path(sys.argv[1]))
