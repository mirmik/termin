from types import SimpleNamespace

import pytest

import termin_assets
from termin.base import log
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.glb_adapters.asset import GLBAsset
from termin.glb_adapters.scene_animation_repair import repair_glb_animation_player_clip_refs as repair


def _register_glb(rm, name, animations):
    asset = GLBAsset(name=name, uuid=f"{name}-glb")
    asset.set_resource_manager(rm)
    asset.parse_spec({
        "uuid": asset.uuid,
        "resources": {
            "skeletons": {"skeleton": f"{name}-skeleton"},
            "animations": animations,
        },
    })
    return asset


def test_repair_uses_sibling_skeleton_owner_for_shared_clip_names():
    rm = DefaultResourceManager()
    _register_glb(rm, "Arthur", {"Idle": "arthur-idle", "Walk": "arthur-walk", "ArthurOnly": "arthur-only"})
    _register_glb(rm, "Guard", {"Idle": "guard-idle", "Walk": "guard-walk"})
    player = {
        "node_targets": [{"uuid": "already-complete"}],
        "clips": [
            {"uuid": "arthur-idle", "name": "Idle", "type": "uuid"},
            {"uuid": "arthur-walk", "name": "Walk", "type": "uuid"},
            {"uuid": "arthur-only", "name": "ArthurOnly", "type": "uuid"},
        ],
    }
    scene = {"entities": [{
        "name": "Renamed",
        "components": [
            {"type": "SkeletonController", "data": {"skeleton": {"uuid": "Guard-skeleton"}}},
            {"type": "AnimationPlayer", "data": player},
        ],
    }]}

    assert repair(scene, rm) == 2
    assert [clip["uuid"] for clip in player["clips"]] == ["guard-idle", "guard-walk", "arthur-only"]
    assert repair(scene, rm) == 0


def test_repair_reports_missing_resource_manager(monkeypatch):
    warnings = []
    monkeypatch.setattr(termin_assets, "get_resource_manager", lambda: None)
    monkeypatch.setattr(log, "warn", warnings.append)

    assert repair({"entities": []}) == 0
    assert any("ResourceManager unavailable" in message for message in warnings)


@pytest.fixture
def character():
    rm = DefaultResourceManager()
    asset = _register_glb(rm, "Character", {})
    asset.set_runtime_data(SimpleNamespace(
        nodes=[
            SimpleNamespace(name="Armature", children=[1, 2]),
            SimpleNamespace(name="Hip", children=[3]),
            SimpleNamespace(name="Mesh", children=[]),
            SimpleNamespace(name="Hand", children=[]),
        ],
        root_nodes=[0],
        skins=[SimpleNamespace(joint_node_indices=[1, 3])],
    ), loaded=True)

    skeleton = {
        "skeleton": {"uuid": "Character-skeleton"},
        "bone_entities": [{"uuid": "hip"}, {"uuid": "hand"}],
    }
    player = {"clips": []}
    root = {
        "name": "Armature", "uuid": "root",
        "children": [
            {"name": "Hip", "uuid": "hip", "children": [{"name": "Hand", "uuid": "hand"}]},
            {"name": "Mesh", "uuid": "mesh"},
        ],
    }
    wrapper = {
        "name": "Character", "uuid": "model", "children": [root],
        "components": [
            {"type": "SkeletonController", "data": skeleton},
            {"type": "AnimationPlayer", "data": player},
        ],
    }
    return rm, wrapper, player, skeleton


@pytest.mark.parametrize("initial, omitted, expected", [
    (None, None, ["root", "hip", "mesh", "hand"]),
    ([], None, ["root", "hip", "mesh", "hand"]),
    ([], "armature", [None, "hip", "mesh", "hand"]),
    ([], "mesh", ["root", "hip", None, "hand"]),
], ids=["missing-table", "empty-table", "promoted-children", "omitted-leaf"])
def test_repair_keeps_glb_node_indices_including_holes(character, initial, omitted, expected):
    rm, wrapper, player, _ = character
    if initial is not None:
        player["node_targets"] = initial
    root, = wrapper["children"]
    if omitted == "armature":
        wrapper["children"] = root["children"]
    elif omitted == "mesh":
        root["children"].pop()

    assert repair({"entities": [wrapper]}, rm) == 1
    assert player["node_targets"] == [{"uuid": uuid} if uuid else {} for uuid in expected]


def test_repair_keeps_existing_node_targets_unchanged(character):
    rm, wrapper, player, _ = character
    player["node_targets"] = [{"uuid": "preserved"}]

    assert repair({"entities": [wrapper]}, rm) == 0
    assert player["node_targets"] == [{"uuid": "preserved"}]


@pytest.mark.parametrize("error", ["duplicate-child", "missing-bone"])
def test_repair_rejects_ambiguous_hierarchy_without_partial_update(character, monkeypatch, error):
    rm, wrapper, player, skeleton = character
    player["node_targets"] = []
    if error == "duplicate-child":
        wrapper["children"][0]["children"].append({"uuid": "mesh-duplicate", "name": "Mesh"})
        message = "at most one unused child named 'Mesh'"
    else:
        skeleton["bone_entities"].pop()
        message = "bone_entities count does not match skin joint count"
    errors = []
    monkeypatch.setattr(log, "error", errors.append)

    assert repair({"entities": [wrapper]}, rm) == 0
    assert player["node_targets"] == []
    assert any(message in error for error in errors)
