from pathlib import Path

from termin.audio import AudioEngine, TcAudioClip
from termin.editor_core.audio_debugger_model import AudioDebuggerController
from termin.editor_core.editor_commands import RenameEntityCommand
from termin.editor_core.undo_history_model import UndoHistoryController
from termin.editor_core.undo_stack import UndoStack
from termin.editor_native.diagnostic_dialogs import (
    build_native_audio_debugger_dialog,
    build_native_undo_history_dialog,
)


def test_undo_history_moves_command_to_redo_on_refresh(scene, open_dialog, click_label):
    entity = scene.create_entity("First")
    stack = UndoStack()
    stack.push(RenameEntityCommand(entity, "First", "Second", text="rename"))
    stack.push(RenameEntityCommand(entity, "Second", "Third", text=""))
    dialog = open_dialog(build_native_undo_history_dialog, UndoHistoryController(stack))
    assert dialog.done_model.text.splitlines() == ["[undo #0] rename", "[undo #1] RenameEntityCommand"]
    assert not dialog.undone_model.text

    stack.undo()
    click_label("Refresh")
    assert dialog.done_model.text == "[undo #0] rename"
    assert dialog.undone_model.text == "[redo #0] RenameEntityCommand"


def test_audio_debugger_keeps_paused_voices_until_stopped(player_runtime, open_dialog, click_label, request):
    engine = AudioEngine()
    dialog = open_dialog(build_native_audio_debugger_dialog, AudioDebuggerController(engine))
    assert "Not initialized" in dialog.status.text and not dialog.channels_model.text

    assert engine.initialize(no_device=True)
    request.addfinalizer(engine.shutdown)
    tone = Path(__file__).resolve().parents[3] / "engine/termin-audio/tests/fixtures/tone.ogg"
    clip = TcAudioClip.declare("debugger-tone", "tone", str(tone))
    assert clip.ensure_loaded()
    voice = engine.create_voice(clip)
    request.addfinalizer(voice.destroy)
    voice.looping = True
    voice.set_position(0, 3, 0)
    engine.set_master_volume(0.75)
    assert voice.start()
    click_label("Refresh")
    assert f"Master: 75% | Channels: 1 / {engine.num_channels}" in dialog.status.text
    assert "Playing" in dialog.channels_model.text

    assert voice.pause()
    channel, = dialog.refresh().channels
    assert channel.paused and (channel.angle, channel.distance) == (90, 3)
    assert f"Ch {channel.channel}  Paused" in dialog.channels_model.text
    voice.stop()
    click_label("Refresh")
    assert not dialog.channels_model.text
