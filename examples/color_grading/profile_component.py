"""G selects dusk, N restores neutral. The native component owns the camera profile."""

from termin.base import Action, Key, log
from termin.geombase import Vec3
from termin.input import InputComponent
from termin.render_passes import ColorGradingComponent, TONEMAP_ACES, TONEMAP_NONE


class CameraGrade(InputComponent):
    def on_key(self, event):
        if event.action != Action.PRESS or event.key not in (Key.G, Key.N):
            return
        grade = self.entity.get_component(ColorGradingComponent)
        if grade is None:
            log.error("[CameraGrade] Missing ColorGradingComponent on the camera")
            return
        event.handled = True
        dusk = event.key == Key.G
        grade.method = TONEMAP_ACES if dusk else TONEMAP_NONE
        grade.exposure_ev = -1.5 if dusk else 0.0
        grade.contrast = 1.1 if dusk else 1.0
        grade.saturation = 0.65 if dusk else 1.0
        grade.gain = Vec3(0.65, 0.85, 1.25) if dusk else Vec3(1, 1, 1)
