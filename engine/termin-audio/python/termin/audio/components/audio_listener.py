"""AudioListener component for receiving spatial audio."""

from __future__ import annotations

from termin.audio.audio_engine import AudioEngine
from termin.scene import PythonComponent
from termin.inspect import InspectField


class AudioListener(PythonComponent):
    """
    Component that represents the audio listener in the scene.

    Usually attached to the camera or player entity. There should typically be
    only one active AudioListener in a scene.
    """

    component_category = "Audio"

    inspect_fields = {
        "volume": InspectField(
            path="volume",
            label="Master Volume",
            kind="float",
            min=0.0,
            max=1.0,
            step=0.01,
        ),
    }

    def __init__(self, volume: float = 1.0):
        super().__init__(enabled=True)
        self.volume: float = volume
        self._last_volume: float | None = None

    def on_scene_active(self) -> None:
        self._apply_to_engine(AudioEngine(), force_volume=True)

    def start(self) -> None:
        super().start()
        self._apply_to_engine(AudioEngine(), force_volume=True)

    def update(self, dt: float) -> None:
        self._apply_to_engine(AudioEngine())

    def _apply_to_engine(self, engine: AudioEngine, *, force_volume: bool = False) -> None:
        if not engine.is_initialized:
            self._last_volume = None
            return
        if force_volume or self.volume != self._last_volume:
            engine.set_master_volume(self.volume)
            self._last_volume = self.volume
        if self.entity is None:
            return
        transform = self.entity.transform
        position = transform.global_position
        forward = transform.forward()
        engine.set_listener_position(position.x, position.y, position.z)
        engine.set_listener_direction(forward.x, forward.y, forward.z)
