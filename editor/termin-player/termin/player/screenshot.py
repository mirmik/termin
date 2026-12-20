"""Screenshot helpers for the packaged/player runtime."""

from __future__ import annotations

import tempfile
from pathlib import Path
from typing import TYPE_CHECKING

from termin.graphics.mcp import capture_surface_screenshot

if TYPE_CHECKING:
    from termin.player.runtime import PlayerRuntime


def capture_player_screenshot(
    runtime: "PlayerRuntime",
    *,
    output_path: str | None = None,
    include_image: bool = False,
    region: tuple[int, int, int, int] | None = None,
) -> dict[str, object]:
    """Save the current display or its half-open (left, top, right, bottom) pixel region."""
    render_engine = runtime.rendering_manager.render_engine
    if render_engine is None:
        raise RuntimeError("No render engine is available")
    render_engine.ensure_tgfx2()
    device = render_engine.tgfx2_device
    if device is None:
        raise RuntimeError("No tgfx2 device is available")

    return capture_surface_screenshot(
        runtime.display,
        device,
        source_is_linear=True,
        region=region,
        output_path=output_path,
        include_image=include_image,
        default_dir=Path(tempfile.gettempdir()) / "termin-player-screenshots",
        default_prefix="termin-player",
        log_prefix="PlayerScreenshot",
    )
