import os
from pathlib import Path
import subprocess
import sys
import textwrap

from termin.audio.components.audio_source import AudioSource
from termin.audio import TcAudioClip


def test_audio_source_inspector_uses_serialized_handle_values():
    source = AudioSource()
    source.clip = TcAudioClip.declare("audio-inspector-uuid", "impact")
    field = source.inspect_fields["clip"]

    assert field.kind == "audio_clip_handle"
    assert field.get_value(source) == {"uuid": "audio-inspector-uuid", "name": "impact"}

    field.set_value(source, {"uuid": "audio-inspector-uuid", "name": "impact"})
    assert isinstance(source.clip, TcAudioClip)
    assert source.clip.uuid == "audio-inspector-uuid"

    field.set_value(source, None)
    assert source.clip is None


def test_audio_source_inspector_rejects_name_only_references():
    source = AudioSource()
    field = source.inspect_fields["clip"]

    field.set_value(source, {"uuid": None, "name": "impact"})

    assert source.clip is None


def test_audio_clip_reference_rejects_truncated_uuids():
    assert not TcAudioClip.deserialize({"uuid": "x" * 64}).is_valid
    assert not TcAudioClip.deserialize({"uuid": "a\0b"}).is_valid


def test_audio_follows_execution_and_preserves_manual_pause():
    program = textwrap.dedent("""
        import sys
        from termin.audio import AudioEngine, AudioListener, AudioSource, TcAudioClip
        from termin.bootstrap import bootstrap_player
        from termin.engine import SceneMode
        from termin.scene import TcScene

        bootstrap_player()
        engine = AudioEngine()
        assert not engine.is_initialized
        scene = TcScene.create("cold audio")
        try:
            owner = scene.create_entity("audio")
            source = AudioSource(play_on_awake=True, loop=True)
            source.inspect_fields["clip"].set_value(source, {"uuid": "cold-tone", "name": "tone"})
            assert source.clip.uuid == "cold-tone" and not source.clip.is_loaded
            clip = TcAudioClip.declare("cold-tone", "tone", sys.argv[1])
            source.active_in_editor = True
            owner.add_component(source)
            owner.add_component(AudioListener(volume=0.25))
            saved = scene.serialize()["entities"][0]["components"]
            clip_ref = next(c["data"]["clip"] for c in saved if c["type"] == "AudioSource")
            assert clip_ref == {"uuid": "cold-tone", "name": "tone"}
            assert not clip.is_loaded and not engine.is_initialized
            assert engine.initialize(no_device=True)
            assert abs(engine.get_master_volume() - 1.0) < 1e-5
            scene.set_mode(SceneMode.STOP)
            scene.editor_update(0.01)
            assert abs(engine.get_master_volume() - 0.25) < 1e-5
            assert not clip.is_loaded and not source.is_playing
            scene.set_mode(SceneMode.PLAY)
            scene.update(0.01)
            assert clip.is_loaded and source.is_playing
            scene.set_mode(SceneMode.STOP)
            assert source.is_paused
            scene.set_mode(SceneMode.PLAY)
            assert source.is_playing
            source.pause()
            scene.set_mode(SceneMode.STOP)
            scene.set_mode(SceneMode.PLAY)
            assert source.is_paused
            source.resume()
            scene.set_mode(SceneMode.INACTIVE)
            assert not source.is_playing and not source.is_paused
            scene.set_mode(SceneMode.PLAY)
            scene.update(0.01)
            assert not source.is_playing
            late = AudioSource(clip=clip, play_on_awake=True, loop=True)
            owner.add_component(late)
            scene.update(0.01)
            assert late.is_playing
            owner.remove_component(late)
            assert not late.is_playing
        finally:
            scene.destroy()
            engine.shutdown()
    """)
    fixture = Path(__file__).parent / "fixtures" / "tone.ogg"
    subprocess.run(
        [sys.executable, "--termin-overlay", os.environ["TERMIN_PYTHON_OVERLAY"], "-c", program, str(fixture)],
        check=True,
    )
