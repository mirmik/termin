"""Вторая часть опыта с watch.py. Печатает полосы попаданий для снимка Main."""

import json
from itertools import groupby


def record_hits(watch, view, start_y, end_y):
    _, _, width, height = view.pixel_rect
    lines = []
    for y in range(start_y, min(height, end_y)):
        names = (watch.aim(view, x, y) for x in range(width))
        x = 0
        row = []
        for name, run in groupby(names):
            end = x + sum(1 for _ in run)
            if name is not None:
                row.append([x, end, name])
            x = end
        lines.append(row)
    return lines


def main_view(workspace):
    found = [
        view for display in workspace.displays if display.name == "Main"
        for view in display.viewports if view.name == "MainViewport"
    ]
    if len(found) != 1 or tuple(found[0].pixel_rect) != (111, 66, 669, 396):
        raise RuntimeError("Нужен игровой вид пристани с прямоугольником (111, 66, 669, 396)")
    return found[0]


# display_workspace задаёт редактор, harbor сохраняется после запуска watch.py.
view = main_view(globals()["display_workspace"])
print(json.dumps(record_hits(globals()["harbor"], view, 0, 396)))
