"""Exercise the installed SDK against a real deferred pipeline and HUD."""

from contextlib import closing
from pathlib import Path
import sys

import numpy as np

from termin.engine import FrameGraphDebugger
from termin.geombase import Vec3
from termin.image import write_exr_file
from termin.player import PlayerRuntime
from termin.stdlib import sync_stdlib


def check(player):
    from controlled_probe import ControlledProbe, RenderCountProbe

    player.wait_for_resources()
    camera = player.camera.entity
    updates = camera.get_component(ControlledProbe)
    renders = camera.get_component(RenderCountProbe)
    before = len(updates.updates), updates.fixed, updates.late
    count = renders.draws
    target, = player.capture_targets()
    assert target.renderable and "Main Target" in target.label
    passes = {p.name: p for p in target.passes}
    after_ui = passes["UIWidgets"].outputs["output_res"]
    before_ui = passes["ColorGrading"].outputs["output_res"]
    assert after_ui in target.resources and before_ui in target.resources
    with closing(FrameGraphDebugger(player.rendering_manager)) as debug:
        assert any({before_ui, after_ui}.issubset(names) for names in debug.alias_groups().values())
    assert renders.draws == count
    frame = player.capture_stages({
        "base": ("Standard G-buffer", "base_ao_res"),
        "depth": ("Standard G-buffer", "depth_res"),
        "lit": ("Deferred Lighting", "output_res"),
        "hdr": ("Bloom", "output_res"),
        "before": ("ColorGrading", "output_res"),
        "after": after_ui,
    }, target=target)
    assert renders.draws == count + 1, (count, renders.draws)
    assert (len(updates.updates), updates.fixed, updates.late) == before
    assert frame.target == target.label and frame.resources["before"] == before_ui
    stages = frame.stages
    for name, image in stages.items():
        assert image.dtype == np.float32 and image.flags.owndata
        assert image.shape == ((200, 320) if name == "depth" else (200, 320, 4))
        assert np.isfinite(image).all()
    assert np.ptp(stages["depth"]) > 0
    assert not np.array_equal(stages["base"], stages["lit"])
    assert not np.array_equal(stages["lit"], stages["hdr"])
    assert stages["hdr"][:, :, :3].max() > 1
    assert stages["before"][:, :, :3].max() <= 1
    assert stages["before"][8, 8, 0] < 0.99
    np.testing.assert_array_equal(stages["after"][8, 8, :3], [1, 0, 0])
    np.testing.assert_array_equal(frame.display[8, 8, :3], [1, 0, 0])
    assert frame.display.shape == (200, 320, 4) and frame.display.flags.owndata
    assert not np.shares_memory(frame.display, stages["after"])

    # A previous successful capture of the same symbol must not mask a skip.
    ui = player.viewport.render_target.pipeline.get_pass("UIWidgets")
    ui.passthrough = True
    try:
        player.capture_stages({"after": ("UIWidgets", "output_res")})
    except RuntimeError as error:
        assert "passthrough" in str(error), error
    else:
        raise AssertionError("Skipped UI pass was captured")
    finally:
        ui.passthrough = False

    original = stages["base"].copy()
    camera.transform.set_local_position(Vec3(80, 0, 0))
    second = player.capture_stages(
        {"base": frame.resources["base"], "duplicate": ("Standard G-buffer", "base_ao_res")},
        target=target.label, include_display=False,
    )
    assert second.display is None and not np.array_equal(original, second.stages["base"])
    np.testing.assert_array_equal(second.stages["base"], second.stages["duplicate"])
    assert not np.shares_memory(second.stages["base"], second.stages["duplicate"])
    assert renders.draws == count + 2
    assert (len(updates.updates), updates.fixed, updates.late) == before
    return frame, original


project = Path(sys.argv[1])
sync_stdlib(project)
with PlayerRuntime.controlled(project, "Scenes/Main.scene", size=(320, 200)) as game:
    frame, original = check(game)
np.testing.assert_array_equal(frame.stages["base"], original)
write_exr_file("bloom.exr", frame.stages["hdr"])
print("STAGES OK", flush=True)
