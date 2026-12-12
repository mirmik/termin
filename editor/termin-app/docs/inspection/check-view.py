"""Проверка цепочки от имени области до обычной CameraComponent в termin inspect."""

import argparse
import json
import sys


def single(rows, key, required, label):
    if not isinstance(required, str) or not required:
        raise ValueError(f"{label} без {key}")
    if not isinstance(rows, list) or not all(isinstance(row, dict) for row in rows):
        raise ValueError(f"{label}. Ожидался список объектов")
    found = [row for row in rows if row.get(key) == required]
    if len(found) != 1:
        raise ValueError(f"{label} {required!r}, совпадений {len(found)}, ожидалось одно")
    return found[0]


def check(report, viewport_name):
    if not report["ok"]:
        raise ValueError(report["error"])
    if "viewports" not in report or "render_targets" not in report:
        raise ValueError("Нужен вывод termin inspect для сцены")
    if len(report["entities"]) != report["matched"]:
        raise ValueError("Список сущностей усечён. Повторите запрос без --limit")

    view = single(report["viewports"], "name", viewport_name, "Область")
    link = view.get("render_target")
    if not isinstance(link, dict):
        raise ValueError(f"{viewport_name} не ссылается на именованную цель")
    target = single(report["render_targets"], "name", link.get("name"), "Цель")
    if target.get("kind", "texture_2d") != "texture_2d":
        raise ValueError("Проверка рассчитана на цель texture_2d")
    owner = single(report["entities"], "uuid", target.get("camera_uuid"), "Сущность камеры")
    names = [entry["type"] if isinstance(entry, dict) else entry for entry in owner["components"]]
    if "CameraComponent" not in names:
        raise ValueError(f"У {owner['path']} нет стандартной CameraComponent")
    return f"{viewport_name} → {target['name']} → {owner['path']} ({owner['uuid']})"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("viewport", nargs="?", default="MainViewport")
    args = parser.parse_args()
    try:
        report = json.loads(sys.stdin.buffer.read())
        print(check(report, args.viewport))
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"Проверить вид не удалось. {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
