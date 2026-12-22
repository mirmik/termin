"""Сохранить каждую страницу Graphics в двух кодировках из одной текстуры."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import sys
import sysconfig

import numpy as np
import termin.graphics
from termin.gui_native import OffscreenGuiComposition
from termin.image import write_png_rgba8_file


def srgb8(pixels):
    """Перевод RGB перед квантованием. Альфа остаётся линейной."""
    rgba = np.clip(pixels, 0, 1)
    rgb = rgba[..., :3]
    rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.rint(rgba * 255).astype(np.uint8)


def capture(section, font):
    with OffscreenGuiComposition(
        width=1280, height=820, font_path=str(font),
        continuous_rendering=False, application_graphics_domain=True,
    ) as app:
        content = section.build(app)
        try:
            for _ in range(3):
                app.request_repaint()
                if not app.render_frame():
                    raise RuntimeError(f"Ошибка отрисовки {section.name}")
            app.wait_idle()
            return app.read_frame_rgba_float(), content.facts
        finally:
            content.cleanup()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="новый каталог для PNG и отчёта")
    parser.add_argument("--example", type=Path, default=Path("examples/graphics-showcase"))
    args = parser.parse_args()
    sys.path.insert(0, str(args.example.resolve(strict=True)))
    from graphics_showcase.runner import _frame_metrics, _rgba8
    from graphics_showcase.sections import import_profile_surface, sdk_font_path, section_registry

    if not termin.graphics.configure_default_shader_runtime("graphics-profile-showcase"):
        raise RuntimeError("Не удалось настроить шейдеры Graphics")
    imports = import_profile_surface()
    font = sdk_font_path()
    folder = args.directory.resolve()
    folder.mkdir(parents=True)
    frames = []
    for section in section_registry():
        pixels, facts = capture(section, font)
        image = folder / (section.name + ".png")
        preview = folder / (section.name + ".srgb.png")
        metrics = _frame_metrics(pixels)
        write_png_rgba8_file(image, _rgba8(pixels))
        write_png_rgba8_file(preview, srgb8(pixels))
        digest = sha256(image.read_bytes()).hexdigest()
        print(section.name, metrics["changed_pixels"], digest, flush=True)
        frames.append({
            "name": section.name,
            "image": image.name,
            "sha256": digest,
            "preview": preview.name,
            "preview_sha256": sha256(preview.read_bytes()).hexdigest(),
            "measurements": metrics,
            "facts": facts,
        })

    forbidden = ("termin.engine", "termin.display", "termin.runtime")
    unexpected = sorted(
        name for name in sys.modules
        if name in forbidden or name.startswith(tuple(root + "." for root in forbidden))
    )
    if unexpected:
        raise RuntimeError(f"Неожиданные модули в Graphics: {unexpected}")
    result = {
        "abi": sysconfig.get_config_var("SOABI"),
        "gil": sys._is_gil_enabled(),
        "imports": imports,
        "sections": frames,
    }
    report = folder / "gallery.json"
    report.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
