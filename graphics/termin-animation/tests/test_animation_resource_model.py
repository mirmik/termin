import uuid

import pytest

from termin.animation import clip_from_glb
from termin.animation._animation_native import (
    TcAnimationClip,
    tc_animation_declare,
    tc_animation_ensure_loaded,
    tc_animation_is_loaded,
)
from termin.base import clear_resource_loader, set_resource_loader
from termin.glb.loader import GLBAnimationClip, GLBAnimationTrack


def _glb_clip(name: str = "Walk") -> GLBAnimationClip:
    track = GLBAnimationTrack(
        node_index=0,
        node_name="Root",
        path="translation",
        interpolation="linear",
        components=3,
        times=[0.0, 1.0],
        values=[[0.0, 0.0, 0.0], [1.0, 0.0, 0.0]],
    )
    return GLBAnimationClip(name=name, tracks=[track], duration=1.0)


def test_clip_from_glb_fills_declared_animation_uuid() -> None:
    animation_uuid = str(uuid.uuid4())
    declared = tc_animation_declare(animation_uuid, "Walk")

    assert declared.is_valid
    assert not tc_animation_is_loaded(declared)

    clip = clip_from_glb(_glb_clip(), animation_uuid)

    assert clip.is_valid
    assert clip.uuid == animation_uuid
    assert tc_animation_is_loaded(clip)
    assert clip.track_count == 1
    assert TcAnimationClip.from_uuid(animation_uuid).uuid == animation_uuid


def test_declared_animation_process_loader_populates_same_resource() -> None:
    animation_uuid = str(uuid.uuid4())
    declared = tc_animation_declare(animation_uuid, "Walk")

    def load_animation(resource_uuid: str) -> bool:
        assert resource_uuid == animation_uuid
        clip = clip_from_glb(_glb_clip(), resource_uuid)
        return clip.is_valid

    set_resource_loader(load_animation)
    try:
        assert tc_animation_ensure_loaded(declared)
        assert declared.uuid == animation_uuid
        assert tc_animation_is_loaded(declared)
        assert declared.track_count == 1
    finally:
        clear_resource_loader()


@pytest.mark.parametrize("first_edit", ["tps", "loop"])
def test_first_edit_loads_once_and_is_visible_to_other_owners(first_edit) -> None:
    uid = str(uuid.uuid4())
    owner = tc_animation_declare(uid, "Cold")
    other = TcAnimationClip.from_uuid(uid)
    calls = []

    def load(resource_uuid):
        calls.append(resource_uuid)
        return TcAnimationClip.publish_tracks("Loaded", resource_uuid, 13.0, False, []).is_valid

    set_resource_loader(load)
    try:
        if first_edit == "tps":
            assert owner.set_tps(7.0) is None
            assert calls == [uid]
            assert other.tps == 7.0 and other.loop is False
        else:
            assert owner.set_loop(True) is None
            assert calls == [uid]
            assert other.tps == 13.0 and other.loop is True
        version = other.version
        other.set_tps(5.0)
        other.set_loop(True)
        assert owner.tps == 5.0 and owner.loop
        assert owner.version == version
        assert calls == [uid]
    finally:
        clear_resource_loader()


def test_cold_edit_reports_loader_failure_and_validates_before_loading() -> None:
    uid = str(uuid.uuid4())
    clip = tc_animation_declare(uid, "Unavailable")
    calls = []

    def fail(resource_uuid):
        calls.append(resource_uuid)
        return False

    set_resource_loader(fail)
    try:
        with pytest.raises(ValueError, match="finite and positive"):
            clip.set_tps(0.0)
        assert not calls
        with pytest.raises(RuntimeError, match="set_tps"):
            clip.set_tps(7.0)
        with pytest.raises(RuntimeError, match="set_loop"):
            clip.set_loop(True)
        assert calls == [uid, uid]
        assert not tc_animation_is_loaded(clip)
    finally:
        clear_resource_loader()
