"""Loaded only in the Player test, alongside the unmodified example component."""

import traceback

import numpy as np

from termin.base import Key
from termin.player import active_runtime, request_quit
from termin.render_framework import render_target_new
from termin.render_passes import ColorGradingComponent, TONEMAP_ACES, TONEMAP_NONE
from termin.scene import PythonComponent


def read_previous_frame(runtime):
    device = runtime.rendering_manager.render_engine.tgfx2_device
    width, height = runtime.display.get_size()
    pixels = np.empty((height, width, 4), dtype=np.float32)
    device.wait_idle()
    assert device.read_texture_rgba_float(runtime.display.color_tex, pixels)
    assert np.isfinite(pixels).all()
    # Compare the sky. The cube at the center can finish loading asynchronously.
    return pixels[:height // 8, :, :3]


def press(runtime, key):
    runtime.display.dispatch_key(int(key), 0, 1, 0)
    runtime.display.dispatch_key(int(key), 0, 0, 0)


class GradingProbe(PythonComponent):
    def __init__(self):
        super().__init__()
        self.frame = 0
        self.replacement = None
        self.second_target = None

    def restore(self, runtime):
        if self.second_target is not None:
            runtime.rendering_manager.unregister_managed_render_target(self.second_target)
            self.second_target.pipeline = None
            self.second_target.free()
            self.second_target = None
        if self.replacement is not None:
            runtime.rendering_manager.render_engine.tgfx2_device.wait_idle()
            runtime.viewport.render_target.pipeline = self.original
            self.replacement.destroy()
            self.replacement = None

    def update(self, dt):
        runtime = active_runtime()
        if runtime is None or runtime.viewport is None:
            return
        try:
            self.check(runtime)
        except Exception:
            traceback.print_exc()
            self.restore(runtime)
            request_quit(3)

    def check(self, runtime):
        self.frame += 1
        target = runtime.viewport.render_target
        current = target.pipeline
        ref = current.get_pass("ColorGrading")
        grade = self.entity.get_component(ColorGradingComponent)
        assert ref.get_field("method") == TONEMAP_ACES
        assert ref.get_field("exposure_ev") == 0.0
        if self.frame == 10:
            assert grade.method == TONEMAP_NONE
            self.original = current
            self.neutral = read_previous_frame(runtime)
            assert np.ptp(self.neutral) > 0.05
            press(runtime, Key.G)
        elif self.frame == 12:
            # One update to apply the key, then read the very next rendered frame.
            assert grade.exposure_ev == -1.5
            self.dusk = read_previous_frame(runtime)
            assert np.max(np.abs(self.dusk - self.neutral)) > 0.05
            self.replacement = runtime.rendering_manager.create_pipeline("Default")
            other = self.replacement.get_pass("ColorGrading")
            assert other.get_field("exposure_ev") == 0.0
            assert other.get_field("method") == TONEMAP_ACES
            target.pipeline = self.replacement
        elif self.frame == 14:
            # The replacement has to acquire the active profile without another key.
            assert grade.exposure_ev == -1.5
            assert ref.to_python().effective_settings.exposure_ev == -1.5
            assert self.original.get_pass("ColorGrading").to_python().effective_settings.exposure_ev == 0
            np.testing.assert_allclose(read_previous_frame(runtime), self.dusk, atol=0.002)
            press(runtime, Key.N)
        elif self.frame == 16:
            assert grade.exposure_ev == 0.0
            assert grade.method == TONEMAP_NONE
            assert self.original.get_pass("ColorGrading").get_field("exposure_ev") == 0.0
            np.testing.assert_allclose(read_previous_frame(runtime), self.neutral, atol=0.002)
            grade.enabled = False
        elif self.frame == 18:
            self.default = read_previous_frame(runtime)
            assert np.max(np.abs(self.default - self.neutral)) > 0.05
            grade.enabled = True
            grade.target_name = "Different camera target"
        elif self.frame == 20:
            np.testing.assert_allclose(read_previous_frame(runtime), self.default, atol=0.002)
            grade.target_name = target.name
            grade.pass_name = "Missing"
        elif self.frame == 22:
            np.testing.assert_allclose(read_previous_frame(runtime), self.default, atol=0.002)
            grade.pass_name = "ColorGrading"
        elif self.frame == 24:
            np.testing.assert_allclose(read_previous_frame(runtime), self.neutral, atol=0.002)
            # A second destination on the same camera must not inherit the
            # profile implicitly. Both destinations use the same graph asset.
            second = self.second_target = render_target_new("Second")
            second.enabled = False
            second.scene = runtime.scene
            second.camera = target.camera
            second.pipeline = self.original
            runtime.rendering_manager.register_managed_render_target(second)
            grade.target_name = ""
        elif self.frame == 26:
            np.testing.assert_allclose(read_previous_frame(runtime), self.default, atol=0.002)
            grade.target_name = "Second"
        elif self.frame == 28:
            assert self.original.get_pass("ColorGrading").to_python().effective_settings.method == TONEMAP_NONE
            assert ref.to_python().effective_settings.method == TONEMAP_ACES
            grade.target_name = target.name
        elif self.frame == 30:
            np.testing.assert_allclose(read_previous_frame(runtime), self.neutral, atol=0.002)
            assert self.original.get_pass("ColorGrading").to_python().effective_settings.method == TONEMAP_ACES
            self.restore(runtime)
            print("GRADING neutral -> dusk -> recreated dusk -> neutral", flush=True)
            request_quit()
