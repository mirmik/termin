"""Compare single-widget captures to the exact same composed display."""

from pathlib import Path
import sys

import numpy as np

from termin.gui_native import PresentationMetrics, Size
from termin.image import decode_rgba8_file
from termin.player import PlayerRuntime
from termin.player.screenshot import capture_player_screenshot
from termin.stdlib import sync_stdlib
from termin.ui_components import UIComponent


def reject(player, name, reason):
    try:
        player.capture_widget(name, "unexpected.png")
    except ValueError as exc:
        assert reason in str(exc), exc
        assert not Path("unexpected.png").exists()
    else:
        raise AssertionError(f"Unexpected capture of {name!r}")


def check(player, width, height):
    from controlled_probe import ControlledProbe, RenderCountProbe

    player.wait_for_resources()
    camera = player.camera.entity
    updates = camera.get_component(ControlledProbe)
    renders = camera.get_component(RenderCountProbe)
    doc = camera.get_component(UIComponent).document
    root = doc.ref(doc.root_at(0))
    marker, cover, partial, outside = root.children
    player.viewport.rect = (0.25, 0.125, 0.5, 0.75)
    density = 1 if width == 320 else 2
    metrics = PresentationMetrics.identity(Size(width, height))
    metrics.density_scale = density
    doc.presentation_metrics = metrics
    player.render()
    left, top, vw, vh = player.viewport.pixel_rect
    assert (left, top, vw, vh) == (width // 4, height // 8, width // 2, 3 * height // 4)
    state = len(updates.updates), updates.fixed, updates.late, renders.draws
    capture_player_screenshot(player, output_path="full.png")
    full = decode_rgba8_file("full.png").to_numpy()
    assert full.shape == (height, width, 4)
    crop = player.capture_widget("marker", "images/marker")
    assert crop == Path("images/marker.png")
    img = decode_rgba8_file(crop).to_numpy()
    expected = full[top:top + 24 * density, left:left + 32 * density]
    np.testing.assert_array_equal(img, expected)
    np.testing.assert_array_equal(img[2, 2, :3], [255, 0, 0])
    np.testing.assert_array_equal(img[8 * density, 24 * density, :3], [0, 255, 0])
    assert player.capture_widget(marker, "ref.png").read_bytes() == crop.read_bytes()
    path = player.capture_widget("partial", "partial.png", document=doc, viewport=player.viewport)
    part = decode_rgba8_file(path).to_numpy()
    np.testing.assert_array_equal(part, full[top + 28 * density:top + 36 * density, left:left + 7 * density])
    reject(player, "absent", "not found")
    reject(player, "outside", "fully clipped")
    assert (len(updates.updates), updates.fixed, updates.late, renders.draws) == state

    cover.name = "marker"
    partial.visible = False
    player.render()
    reject(player, "marker", "Ambiguous")
    reject(player, "partial", "hidden")
    assert player.capture_widget(marker, "specific.png").read_bytes() == crop.read_bytes()
    root.opacity = 0
    player.render()
    reject(player, marker, "hidden")


project = Path(sys.argv[1])
size = int(sys.argv[2]), int(sys.argv[3])
sync_stdlib(project)
with PlayerRuntime.controlled(project, "Scenes/Main.scene", size=size) as game:
    check(game, *size)
print("WIDGETS OK", flush=True)
