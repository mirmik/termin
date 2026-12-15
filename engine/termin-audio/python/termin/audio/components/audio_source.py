"""AudioSource component for playing audio clips."""

from __future__ import annotations

from typing import TYPE_CHECKING

from termin.scene import PythonComponent
from termin.inspect import InspectField
from termin.base import log
from termin.audio import AudioEngine, TcAudioClip, TcAudioVoice

if TYPE_CHECKING:
    from termin.audio.components.audio_listener import AudioListener


def _inspect_audio_clip(component: "AudioSource") -> dict[str, str | None] | None:
    clip = component.clip
    if clip is None or not clip.is_valid:
        return None
    return {"uuid": clip.uuid, "name": clip.name}


def _set_inspect_audio_clip(component: "AudioSource", value: dict[str, str | None] | None) -> None:
    if value is None:
        component.set_clip(None)
        return
    uuid = value.get("uuid")
    if uuid:
        clip = TcAudioClip.deserialize(value)
        if clip.is_valid:
            component.set_clip(clip)
            return
        log.error(f"[AudioSource] Failed to declare audio clip UUID '{uuid}'")
    elif value.get("name"):
        log.error("[AudioSource] Refusing name-only audio clip reference; UUID is required")
    component.set_clip(None)


class AudioSource(PythonComponent):
    """
    Component for playing audio clips.

    Supports 2D and 3D spatial audio with distance attenuation.
    """

    component_category = "Audio"

    inspect_fields = {
        "clip": InspectField(
            path="clip",
            label="Audio Clip",
            kind="audio_clip_handle",
            getter=_inspect_audio_clip,
            setter=_set_inspect_audio_clip,
        ),
        "play": InspectField(
            label="Play",
            kind="button",
            action=lambda source: source.play(),
            is_serializable=False,
        ),
        "stop": InspectField(
            label="Stop",
            kind="button",
            action=lambda source: source.stop(),
            is_serializable=False,
        ),
        "volume": InspectField(
            path="volume",
            label="Volume",
            kind="float",
            min=0.0,
            max=1.0,
            step=0.01,
        ),
        "pitch": InspectField(
            path="pitch",
            label="Pitch",
            kind="float",
            min=0.1,
            max=3.0,
            step=0.01,
        ),
        "loop": InspectField(
            path="loop",
            label="Loop",
            kind="bool",
        ),
        "play_on_awake": InspectField(
            path="play_on_awake",
            label="Play On Awake",
            kind="bool",
        ),
        "spatial_blend": InspectField(
            path="spatial_blend",
            label="Spatial Blend",
            kind="float",
            min=0.0,
            max=1.0,
            step=0.01,
        ),
        "min_distance": InspectField(
            path="min_distance",
            label="Min Distance",
            kind="float",
            min=0.0,
            max=100.0,
            step=0.1,
        ),
        "max_distance": InspectField(
            path="max_distance",
            label="Max Distance",
            kind="float",
            min=0.1,
            max=500.0,
            step=1.0,
        ),
    }

    def __init__(
        self,
        clip: TcAudioClip | None = None,
        volume: float = 1.0,
        pitch: float = 1.0,
        loop: bool = False,
        play_on_awake: bool = False,
        spatial_blend: float = 0.0,
        min_distance: float = 1.0,
        max_distance: float = 50.0,
    ):
        super().__init__(enabled=True)

        self.clip: TcAudioClip | None = clip
        self.volume: float = volume
        self.pitch: float = pitch
        self.loop: bool = loop
        self.play_on_awake: bool = play_on_awake
        self.spatial_blend: float = spatial_blend
        self.min_distance: float = min_distance
        self.max_distance: float = max_distance

        self._voice: TcAudioVoice | None = None
        self._mode_subscription = None
        self._paused_by_scene = False
        self._enabled_editor_updates = False
        self._awaiting_first_play = True

    def set_clip(self, clip: TcAudioClip | None) -> None:
        """Replace the recording, preserving playback or pause from frame zero."""
        playing = self.is_playing
        paused = self.is_paused
        paused_by_scene = self._paused_by_scene
        self.stop()
        self.clip = clip
        if clip is not None and (playing or paused):
            self._start_voice(paused=paused)
            self._paused_by_scene = paused_by_scene and self.is_paused

    def on_scene_inactive(self) -> None:
        self.stop()

    def on_removed(self) -> None:
        self.stop()
        self._awaiting_first_play = True

    def start(self) -> None:
        super().start()
        self._play_on_first_game_tick()

    def _play_on_first_game_tick(self) -> None:
        scene = self.scene
        if self._awaiting_first_play and scene is not None and scene.is_playing:
            self._awaiting_first_play = False
            if self.play_on_awake and self.clip is not None and self._voice is None:
                self.play()

    def _on_scene_mode_changed(self, _event) -> None:
        scene = self.scene
        voice = self._voice
        if scene is None or voice is None:
            return
        if scene.is_playing:
            if self._paused_by_scene:
                self.resume()
        elif voice.is_playing:
            self._paused_by_scene = voice.pause()

    def play(self) -> None:
        """Start playing the audio clip."""
        self._start_voice(paused=False)

    def _start_voice(self, *, paused: bool) -> None:
        if self.clip is None:
            return

        if not self.clip.is_valid or not self.clip.ensure_loaded():
            return

        engine = AudioEngine()
        opening_engine = not engine.is_initialized
        if opening_engine and not engine.initialize():
            return

        if self._voice is not None:
            self.stop()

        voice = engine.create_voice(self.clip)
        if not voice.is_valid:
            log.error(f"[AudioSource] Failed to create voice for clip '{self.clip.uuid}'")
            return
        voice.looping = self.loop
        voice.volume = self.volume
        voice.pitch = self.pitch
        voice.set_spatialization(self.spatial_blend > 0.0)
        voice.set_distance_range(self.min_distance, self.max_distance)
        if opening_engine or self.spatial_blend > 0.0:
            listener = self._find_audio_listener()
            if listener is not None:
                listener._apply_to_engine(engine, force_volume=opening_engine)
                if self.spatial_blend > 0.0:
                    self._update_spatial_audio(listener, voice)
        # A newly created voice can be paused before it reaches the mixer.
        ready = voice.pause() if paused else voice.start()
        if not ready:
            log.error(f"[AudioSource] Failed to prepare voice for clip '{self.clip.uuid}'")
            voice.destroy()
            return
        self._voice = voice
        scene = self.scene
        if scene is not None:
            # Keep previews responsive to edits and release finished voices
            # without ticking every idle source in the editor.
            if not scene.is_playing and not self.active_in_editor:
                self.active_in_editor = True
                self._enabled_editor_updates = True
            self._mode_subscription = scene.subscribe_event("tc.scene.mode_changed", self._on_scene_mode_changed)

    def stop(self, fade_out_ms: int = 0) -> None:
        """Stop playback."""
        if self._voice is None:
            return
        self._voice.stop(fade_out_ms)
        if fade_out_ms == 0:
            self._release_voice()

    def _release_voice(self) -> None:
        if self._enabled_editor_updates:
            self.active_in_editor = False
            self._enabled_editor_updates = False
        if self._mode_subscription is not None:
            self._mode_subscription.unsubscribe()
            self._mode_subscription = None
        self._voice.destroy()
        self._voice = None
        self._paused_by_scene = False

    def pause(self) -> None:
        """Pause playback."""
        self._paused_by_scene = False
        if self._voice is not None and self._voice.is_playing:
            self._voice.pause()

    def resume(self) -> None:
        """Resume paused playback."""
        self._paused_by_scene = False
        if self._voice is not None and self._voice.is_paused:
            self._voice.resume()

    @property
    def is_playing(self) -> bool:
        """Check if audio is currently playing."""
        return self._voice is not None and self._voice.is_playing

    @property
    def is_paused(self) -> bool:
        """Check if audio is paused."""
        return self._voice is not None and self._voice.is_paused

    def update(self, dt: float) -> None:
        """Update spatial audio positioning."""
        if self._awaiting_first_play:
            self._play_on_first_game_tick()
        voice = self._voice
        if voice is None:
            return

        if not voice.is_playing and not voice.is_paused:
            self._release_voice()
            return

        voice.volume = self.volume
        voice.pitch = self.pitch
        voice.looping = self.loop
        voice.set_spatialization(self.spatial_blend > 0.0)
        voice.set_distance_range(self.min_distance, self.max_distance)

        if self.spatial_blend <= 0.0:
            return

        listener = self._find_audio_listener()
        if listener is None:
            return

        self._update_spatial_audio(listener, voice)

    def _find_audio_listener(self) -> "AudioListener | None":
        """Find the AudioListener in the scene."""
        if self.entity is None:
            return None
        scene = self.entity.scene
        if scene is None:
            return None

        from termin.audio.components.audio_listener import AudioListener

        for entity in scene.get_all_entities():
            listener = entity.get_component(AudioListener)
            if listener is not None and listener.enabled:
                return listener
        return None

    def _update_spatial_audio(
        self,
        listener: "AudioListener",
        voice: TcAudioVoice,
    ) -> None:
        """Update 3D audio positioning based on listener."""
        if self.entity is None or listener.entity is None:
            return

        source_pos = self.entity.transform.global_position
        listener_pos = listener.entity.transform.global_position

        blended_position = listener_pos + (source_pos - listener_pos) * self.spatial_blend
        voice.set_position(blended_position.x, blended_position.y, blended_position.z)
