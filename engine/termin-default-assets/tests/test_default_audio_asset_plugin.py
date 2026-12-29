import struct
import wave
from pathlib import Path

from termin.audio import TcAudioClip
from termin.default_assets.audio.asset import AudioClipAsset


def test_audio_clip_asset_from_file_uses_path_stem() -> None:
    asset = AudioClipAsset.from_file("/tmp/impact.wav")

    assert asset.name == "impact"
    assert asset.source_path == Path("/tmp/impact.wav")


def test_audio_clip_asset_declares_canonical_native_resource() -> None:
    asset = AudioClipAsset(name="impact", uuid="audio-uuid")

    by_uuid = TcAudioClip.from_uuid("audio-uuid")

    assert by_uuid.is_valid
    assert by_uuid.uuid == asset.uuid
    assert by_uuid.name == asset.name
    assert by_uuid.serialize() == {
        "type": "uuid",
        "uuid": "audio-uuid",
        "name": "impact",
    }


def test_audio_clip_asset_decodes_wav_into_native_pcm(tmp_path: Path) -> None:
    path = tmp_path / "impulse.wav"
    with wave.open(str(path), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(8_000)
        output.writeframes(struct.pack("<4h", 0, 12_000, -12_000, 0))

    asset = AudioClipAsset.from_file(path, uuid="audio-wav-decode")

    assert asset.ensure_loaded()
    assert asset.clip.is_loaded
    assert asset.clip.sample_rate == 8_000
    assert asset.clip.channels == 1
    assert asset.clip.frame_count == 4


def test_audio_handle_lookup_decodes_ogg_on_first_pcm_query(plugin_manager) -> None:
    path = Path(__file__).resolve().parents[2] / "termin-audio" / "tests" / "fixtures" / "tone.ogg"
    asset = AudioClipAsset.from_file(path, uuid="audio-lookup-pcm")
    plugin_manager.register_audio_clip_asset("tone", asset)
    clip = plugin_manager.get_audio_clip("tone")
    assert clip.uuid == plugin_manager.get_audio_clip_by_uuid(asset.uuid).uuid == asset.uuid
    assert plugin_manager.get_audio_clip_asset("tone") is asset
    assert not asset.is_loaded and not clip.is_loaded
    assert clip.frame_count == 400
    assert asset.is_loaded and clip.is_loaded
    assert clip.sample_rate == 8_000 and clip.channels == 1
    version = clip.version
    assert asset.ensure_loaded() and clip.version == version
