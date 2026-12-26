import os
import subprocess
import sys
import textwrap
import uuid

import pytest

from termin.animation import TcAnimationClip
from termin.animation_components import AnimationPlayer
from termin.base import log
from termin.geombase import Vec3
from termin.scene import Entity


def test_scene_roundtrip_defers_rig_and_clip_until_used():
    program = textwrap.dedent("""
        from termin.animation import TcAnimationClip
        from termin.animation._animation_native import tc_animation_declare, tc_animation_is_loaded
        from termin.animation_components import AnimationPlayer
        from termin.base import clear_resource_loader, set_resource_loader
        from termin.bootstrap import bootstrap_player
        from termin.geombase import Mat44, Quat, Vec3
        from termin.inspect import InspectRegistry
        from termin.scene import TcScene
        from termin.skeleton import TcSkeleton
        from termin.skeleton._skeleton_native import tc_skeleton_declare
        from termin.skeleton_components import SkeletonController

        bootstrap_player()
        scene = TcScene.create("lazy character")
        requested = []
        def load(uuid):
            requested.append(uuid)
            if uuid == "lazy/walk":
                clip = TcAnimationClip.from_uuid(uuid)
                clip.set_channels([{"target_name": "Character", "translation_keys": [(0., Vec3(1., 2., 3.))],
                                    "rotation_keys": [], "scale_keys": []}])
                return True
            if uuid == "lazy/rig":
                TcSkeleton.from_uuid(uuid).set_bones([{
                    "name": "root", "parent_index": -1, "inverse_bind_matrix": Mat44.identity(),
                    "bind_translation": Vec3.zero(), "bind_rotation": Quat.identity(), "bind_scale": Vec3(1., 1., 1.),
                }])
                return True
            return False
        set_resource_loader(load)
        try:
            data = {"entities": [
                {"uuid": "f24a2380-bd24-44ce-878b-c40850c41991", "name": "Character", "components": [{"type": "AnimationPlayer", "data": {
                    "clips": [{"uuid": "lazy/walk", "name": "Walk"}], "_current_clip_name": "Walk",
                }}]},
                {"uuid": "cb484416-733a-4a26-9232-fb01a5a188a1", "name": "Rig", "components": [{"type": "SkeletonController", "data": {
                    "skeleton": {"uuid": "lazy/rig", "name": "Rig"},
                }}]},
                {"uuid": "a5c1eaa8-9787-4af0-b44f-3854797a1eb9", "name": "Invalid", "components": [
                    {"type": "AnimationPlayer", "data": {"clips": [{"uuid": "x" * 64}]}},
                ]},
            ]}
            assert scene.load_from_data(data) == 3
            saved = scene.serialize()["entities"]
            names = {e["name"]: e["components"][0]["data"] for e in saved}
            assert names["Character"]["clips"][0]["uuid"] == "lazy/walk"
            assert names["Invalid"]["clips"] == []
            assert names["Rig"]["skeleton"]["uuid"] == "lazy/rig"
            assert not TcSkeleton.deserialize({"uuid": "x" * 64}).is_valid
            clip = tc_animation_declare("lazy/walk", "Walk")
            rig = tc_skeleton_declare("lazy/rig", "Rig")
            assert not tc_animation_is_loaded(clip) and not rig.is_loaded
            character = scene.find_entity_by_name("Character")
            player = character.get_component(AnimationPlayer)
            player.node_targets = [character]
            assert player.current.uuid == "lazy/walk"
            inspect = InspectRegistry.instance()
            inspect.set(player, "_current_clip_name", "")
            assert player.current is None
            inspect.set(player, "_current_clip_name", "Walk")
            assert player.current.uuid == "lazy/walk"
            controller = scene.find_entity_by_name("Rig").get_component(SkeletonController)
            controller.bone_entities = [character]
            assert requested == []
            player.update_bones_at_time(0.0)
            assert tuple(character.transform.global_position) == (1., 2., 3.)
            assert requested == ["lazy/walk"]
            assert controller.skeleton_instance.bone_count() == 1
            assert rig.bones[0]["name"] == "root" and clip.channel_count == 1
            assert requested == ["lazy/walk", "lazy/rig"]
        finally:
            clear_resource_loader()
            scene.destroy()
    """)
    subprocess.run(
        [sys.executable, "--termin-overlay", os.environ["TERMIN_PYTHON_OVERLAY"], "-c", program],
        check=True,
    )


def test_animation_player_applies_non_bone_node_channel():
    node = Entity(name="Armature")
    clip = TcAnimationClip.create("RootMove", "pytest-animation-node-target")
    clip.set_tps(1.0)
    clip.set_loop(False)
    clip.set_channels([
        {
            "target_name": "Armature",
            "translation_keys": [
                (0.0, Vec3(0.0, 0.0, 0.0)),
                (1.0, Vec3(1.0, 2.0, 3.0)),
            ],
            "rotation_keys": [],
            "scale_keys": [],
        }
    ])

    player = AnimationPlayer()
    player.node_targets = [node]
    player.add_clip(clip)
    player.set_current("RootMove")
    player.update_bones_at_time(1.0)

    assert tuple(node.transform.global_position) == pytest.approx((1.0, 2.0, 3.0))


def test_animation_player_applies_bulk_track_by_exact_node_index():
    first = Entity(name="Duplicate")
    target = Entity(name="Duplicate")
    clip = TcAnimationClip.create("BulkNodeMove", "pytest-animation-bulk-node-target")
    clip.set_tps(1.0)
    clip.set_loop(False)
    clip.set_tracks([
        {
            "target_node_index": 2,
            "path": "translation",
            "interpolation": "step",
            "components": 3,
            "times": [0.0, 1.0],
            "values": [1.0, 2.0, 3.0, 7.0, 8.0, 9.0],
        },
        {
            "target_node_index": 2,
            "path": "scale",
            "interpolation": "linear",
            "components": 3,
            "times": [0.0, 1.0],
            "values": [1.0, 2.0, 3.0, 3.0, 6.0, 9.0],
        },
    ])

    player = AnimationPlayer()
    player.node_targets = [first, None, target]
    assert player.node_targets[1] is None
    player.add_clip(clip)
    player.set_current("BulkNodeMove")
    player.update_bones_at_time(0.5)

    assert tuple(first.transform.global_position) == pytest.approx((0.0, 0.0, 0.0))
    assert tuple(target.transform.global_position) == pytest.approx((1.0, 2.0, 3.0))
    assert tuple(target.transform.local_scale()) == pytest.approx((2.0, 4.0, 6.0))


def test_animation_player_refreshes_same_count_channel_target_after_replacement():
    first = Entity(name="First")
    second = Entity(name="Second")
    clip = TcAnimationClip.create("Retarget", "pytest-animation-channel-retarget")
    clip.set_tps(1.0)
    clip.set_loop(False)
    clip.set_channels([
        {
            "target_name": "First",
            "translation_keys": [(0.0, Vec3(1.0, 0.0, 0.0))],
            "rotation_keys": [],
            "scale_keys": [],
        }
    ])

    player = AnimationPlayer()
    player.node_targets = [first, second]
    player.add_clip(clip)
    player.set_current("Retarget")
    player.update_bones_at_time(0.0)
    assert tuple(first.transform.global_position) == pytest.approx((1.0, 0.0, 0.0))

    clip.set_channels([
        {
            "target_name": "Second",
            "translation_keys": [(0.0, Vec3(4.0, 5.0, 6.0))],
            "rotation_keys": [],
            "scale_keys": [],
        }
    ])
    player.update_bones_at_time(0.0)

    assert tuple(first.transform.global_position) == pytest.approx((1.0, 0.0, 0.0))
    assert tuple(second.transform.global_position) == pytest.approx((4.0, 5.0, 6.0))


def test_animation_player_resizes_channel_buffer_after_bulk_to_legacy_replacement():
    target = Entity(name="Target")
    clip = TcAnimationClip.create("RepresentationSwitch", "pytest-animation-representation-switch")
    clip.set_tps(1.0)
    clip.set_loop(False)
    clip.set_tracks([
        {
            "target_node_index": 0,
            "path": "translation",
            "interpolation": "step",
            "components": 3,
            "times": [0.0],
            "values": [1.0, 2.0, 3.0],
        }
    ])

    player = AnimationPlayer()
    player.node_targets = [target]
    player.add_clip(clip)
    player.set_current("RepresentationSwitch")
    player.update_bones_at_time(0.0)
    assert tuple(target.transform.global_position) == pytest.approx((1.0, 2.0, 3.0))

    clip.set_channels([
        {
            "target_name": "Target",
            "translation_keys": [(0.0, Vec3(7.0, 8.0, 9.0))],
            "rotation_keys": [],
            "scale_keys": [],
        }
    ])
    player.update_bones_at_time(0.0)

    assert tuple(target.transform.global_position) == pytest.approx((7.0, 8.0, 9.0))


def _callback_clip(bulk, prefix):
    clip = TcAnimationClip.create(prefix, str(uuid.uuid4()))
    clip.set_tps(1.0)
    clip.set_loop(False)
    _set_callback_clip_payload(clip, bulk)
    return clip


def _set_callback_clip_payload(clip, bulk):
    if bulk:
        clip.set_tracks([
            {"target_node_index": index, "path": "translation", "interpolation": "step",
             "components": 3, "times": [0.0], "values": [1.0, 2.0, 3.0]}
            for index in (99, 0)
        ])
    else:
        clip.set_channels([
            {"target_name": name, "translation_keys": [(0.0, Vec3(1.0, 2.0, 3.0))],
             "rotation_keys": [], "scale_keys": []}
            for name in ("Missing", "Target")
        ])


@pytest.mark.parametrize("bulk", [False, True])
def test_animation_mapping_survives_registry_growth_from_log_callback(bulk):
    target = Entity(name="Target")
    clip = _callback_clip(bulk, "MappingGrowth")
    player = AnimationPlayer()
    player.node_targets = [target]
    player.add_clip(clip)
    retained = []
    invoked = False

    def grow_registry(_level, message):
        nonlocal invoked
        if invoked or "_build_channel_mapping" not in message:
            return
        invoked = True
        for _ in range(4096):
            retained.append(TcAnimationClip.create("Growth", str(uuid.uuid4())))

    log.set_callback(grow_registry)
    try:
        player.set_current("MappingGrowth")
        player.update_bones_at_time(0.0)
    finally:
        log.set_callback(None)
    assert invoked
    assert tuple(target.transform.global_position) == pytest.approx((1.0, 2.0, 3.0))


@pytest.mark.parametrize("bulk", [False, True])
def test_animation_mapping_does_not_commit_a_payload_replaced_by_log_callback(bulk):
    target = Entity(name="Target")
    replacement_target = Entity(name="Replacement")
    clip = _callback_clip(bulk, "MappingReplacement")
    player = AnimationPlayer()
    player.node_targets = [target, replacement_target]
    player.add_clip(clip)
    player.set_current("MappingReplacement")
    # Trigger a mapping rebuild inside the next update, before its sample.
    _set_callback_clip_payload(clip, bulk)
    invoked = False

    def replace_payload(_level, message):
        nonlocal invoked
        if invoked or "_build_channel_mapping" not in message:
            return
        invoked = True
        if bulk:
            clip.set_tracks([
                {"target_node_index": 1, "path": "translation", "interpolation": "step",
                 "components": 3, "times": [0.0], "values": [7.0, 8.0, 9.0]}
                for _ in range(2)
            ])
        else:
            clip.set_channels([
                {"target_name": "Replacement", "translation_keys": [(0.0, Vec3(7.0, 8.0, 9.0))],
                 "rotation_keys": [], "scale_keys": []}
                for _ in range(2)
            ])

    log.set_callback(replace_payload)
    try:
        player.update_bones_at_time(0.0)
    finally:
        log.set_callback(None)
    assert invoked
    assert tuple(target.transform.global_position) == pytest.approx((0.0, 0.0, 0.0))
    assert tuple(replacement_target.transform.global_position) == pytest.approx((0.0, 0.0, 0.0))
    player.update_bones_at_time(0.0)
    assert tuple(replacement_target.transform.global_position) == pytest.approx((7.0, 8.0, 9.0))


def test_playlist_edits_keep_selection_by_name_and_accept_new_clips():
    player = AnimationPlayer()
    first = TcAnimationClip.create("First", str(uuid.uuid4()))
    second = TcAnimationClip.create("Second", str(uuid.uuid4()))
    player.add_clip(first)
    player.play("First")
    player.add_clip(second)
    player.play("Second")
    assert player.current.uuid == second.uuid
    assert player.clips_map == {"First": 0, "Second": 1}

    selected = player.current
    player.time = 0.75
    player.clips = [second, first]
    assert player.clips_map == {"Second": 0, "First": 1}
    assert player.current.uuid == second.uuid
    assert player.time == 0.75
    player.clips = [first]
    assert player.current is None
    assert player.clips_map == {"First": 0}
    assert selected.uuid == second.uuid


def test_replacing_node_targets_rebinds_an_already_sampled_track():
    first = Entity(name="Panel")
    second = Entity(name="Panel")
    clip = TcAnimationClip.publish_tracks("Slide", str(uuid.uuid4()), 1.0, False, [
        {
            "target_node_index": 1,
            "path": "translation",
            "interpolation": "linear",
            "components": 3,
            "times": [0.0, 1.0],
            "values": [0.0, 0.0, 0.0, 4.0, 0.0, 0.0],
        },
    ])
    player = AnimationPlayer()
    player.node_targets = [None, first]
    player.clips = [clip]
    player.set_current("Slide")
    player.update_bones_at_time(0.25)
    player.node_targets = [None, second]
    player.update_bones_at_time(1.0)

    assert first.transform.local_position().x == pytest.approx(1.0)
    assert second.transform.local_position().x == pytest.approx(4.0)


def test_weight_tracks_follow_source_nodes_and_release_previous_overrides():
    from termin.mesh.components import MeshComponent
    from termin.scene import TcScene

    scene = TcScene.create("Morph playback")
    try:
        root = scene.create_entity("Root")
        first = scene.create_entity("Face")
        second = scene.create_entity("Face")
        eyes = scene.create_entity("Eyes")
        face_a, face_b, eyelids = MeshComponent(), MeshComponent(), MeshComponent()
        face_a.morph_weights = [0.125, 0.25]
        first.add_component(face_a)
        second.add_component(face_b)
        eyes.add_component(eyelids)

        # A channel can be played even before its mesh has been loaded.
        pose = {
            "target_node_index": 1, "path": "weights", "interpolation": "linear",
            "components": 2, "times": [0.0, 4.0], "values": [0.0, 1.0, 1.0, 0.0],
        }
        blink = {
            "target_node_index": 3, "path": "weights", "interpolation": "step",
            "components": 1, "times": [0.0, 2.0], "values": [0.0, 1.0],
        }
        move = {
            "target_node_index": 1, "path": "translation", "interpolation": "linear",
            "components": 3, "times": [0.0, 4.0], "values": [0.0, 0.0, 0.0, 4.0, 0.0, 0.0],
        }
        smile = TcAnimationClip.publish_tracks("Smile", str(uuid.uuid4()), 2.0, True, [pose, blink, move])
        idle = TcAnimationClip.publish_tracks("Idle", str(uuid.uuid4()), 2.0, True, [move])
        player = AnimationPlayer()
        root.add_component(player)
        player.node_targets = [second, first, None, eyes]
        player.clips = [smile, idle]
        player.play("Smile")

        for t in (1.5, 3.5, -0.5):
            player.update_bones_at_time(t)
            assert face_a.animated_morph_weights == pytest.approx([0.75, 0.25])
            assert face_b.animated_morph_weights == []
            assert eyelids.animated_morph_weights == [1.0]
            assert first.transform.local_position().x == pytest.approx(3.0)
        player.update_bones_at_time(0.5)
        player.stop()
        player.start()  # A manually posed imported model can enter the scene paused.
        assert face_a.animated_morph_weights == pytest.approx([0.25, 0.75])
        assert eyelids.animated_morph_weights == [0.0]
        player.play("Idle")
        assert face_a.animated_morph_weights == []
        assert face_a.morph_weights == pytest.approx([0.125, 0.25])
        assert eyelids.animated_morph_weights == []

        player.set_current("Smile")
        player.update_bones_at_time(1.0)
        assert face_a.animated_morph_weights == pytest.approx([0.5, 0.5])
        player.node_targets = [first, second, None, eyes]
        assert face_a.animated_morph_weights == []
        player.update_bones_at_time(1.5)
        assert face_b.animated_morph_weights == pytest.approx([0.75, 0.25])
        smile.set_tracks([move])
        player.update_bones_at_time(1.0)
        assert face_b.animated_morph_weights == []
        assert eyelids.animated_morph_weights == []
        assert second.transform.local_position().x == pytest.approx(2.0)
    finally:
        scene.destroy()
