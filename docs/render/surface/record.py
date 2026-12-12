"""Одна высота, четыре представления в RetainedChart3D."""

import argparse
import os
from pathlib import Path

import numpy as np
from termin.graphics import FontTextureAtlas, Tgfx2Context
from termin.gui_native import OffscreenGuiComposition
from termin.image import write_png_rgba8_file
from termin.plot import RetainedChart3D, SrgbColor, SurfaceColorMap


WIDTH, HEIGHT = 896, 512


def srgb8(pixels):
    rgba = np.clip(pixels, 0, 1)
    rgb = rgba[..., :3]
    rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.rint(rgba * 255).astype(np.uint8)


def record(host, font, n, folder):
    axis = np.linspace(-10, 10, n)
    x, y = np.meshgrid(axis, axis)
    z = np.sinc(np.hypot(x, y) / np.pi)
    points = x.ravel(), y.ravel(), z.ravel(), n, n
    chart = RetainedChart3D()
    chart.set_axis_scale(1, 1, 5)
    chart.set_surface_shading(True, 0.45)
    chart.set_axis_labels("x", "y", "z")
    chart.background_color = SrgbColor(0.06, 0.10, 0.16, 1)
    line = SrgbColor(1, 0.77, 0.42, 1)
    sheet = chart.add_surface(*points, colormap=SurfaceColorMap.Viridis)
    chart.set_isometric_camera()
    chart.fit_camera()
    ctx = Tgfx2Context.from_runtime(host.graphics)
    data = np.empty((HEIGHT, WIDTH, 4), dtype=np.float32)

    def photograph(mode):
        print(f"{n} × {n} · {mode}", flush=True)
        texture = chart.render(host.graphics, font, WIDTH, HEIGHT)
        host.wait_idle()
        if not ctx.device.read_texture_rgba_float(texture, data):
            raise RuntimeError(f"Ошибка чтения текстуры {mode}")
        write_png_rgba8_file(folder / f"{n}-{mode}.png", srgb8(data))

    try:
        photograph("fill")
        step = max(1, (n - 1) // 8)
        if not chart.set_surface_grid(sheet, True, step, step, line, 1.4):
            raise RuntimeError("Не удалось включить сетку на поверхности")
        photograph("grid")
        if not chart.set_surface_grid(sheet, False, step, step, line):
            raise RuntimeError("Не удалось скрыть сетку на поверхности")
        chart.add_surface(*points, wireframe=True, color=line)
        photograph("both")
        if not chart.destroy_item(sheet):
            raise RuntimeError("Не удалось убрать заливку")
        photograph("wire")
    finally:
        chart.release_gpu()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("samples", type=int, nargs="*", default=[9, 25, 79, 80])
    args = parser.parse_args()
    args.directory.mkdir(parents=True)
    font_file = Path(os.environ["TERMIN_SDK"]) / "share/termin/fonts/DroidSans.ttf"
    with OffscreenGuiComposition(
        width=WIDTH, height=HEIGHT, continuous_rendering=False,
        application_graphics_domain=True,
    ) as host:
        font = FontTextureAtlas(str(font_file))
        try:
            for n in args.samples:
                record(host, font, n, args.directory)
        finally:
            font.release_gpu()


if __name__ == "__main__":
    main()
