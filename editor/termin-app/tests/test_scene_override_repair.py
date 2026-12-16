"""Repair unapplied overrides through the same engine, document and undo stack as the editor."""

from contextlib import contextmanager
import json

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.scene_override_repair import OverrideRepair, RepairTarget, describe_issue
from termin.editor_core.undo_stack import UndoStack
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides

LIGHT = FieldAddress("lamp", "LightComponent", "intensity")
PARENT = FieldAddress("balcony", None, "parent")


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


def _light(uid, sid, intensity=2):
    return {"uuid": uid, "name": "Lamp", "components": [
        {"type": "LightComponent", "source_id": sid, "data": {"intensity": intensity}},
    ]}


@pytest.fixture
def city(tmp_path):
    base = tmp_path / "City.generated.scene"

    def regenerate(*nodes):
        data = {"uuid": "city", "entities": [
            {"uuid": "west", "name": "West"}, _light("lamp", "new"), *nodes,
        ]}
        base.write_text(json.dumps({"scene": data}), encoding="utf-8")
        return base.read_bytes()

    regenerate()
    generated, = read_scene_chain(tmp_path, base)
    path = tmp_path / "City.scene"
    document = new_derived_document(tmp_path, path, generated)

    @contextmanager
    def open_scene(layer=None, *, upper=False):
        if layer is not None:
            write_scene_document(document.with_overrides(layer.local))
        target = path
        if upper:
            night = new_derived_document(tmp_path, "Night.scene", document)
            write_scene_document(night)
            target = night.path
        session = SceneEditingSession(read_scene_chain(tmp_path, target))
        native = TcScene.create("city", session.document.uuid)
        try:
            native.load_from_data(session.project())
            session.attach(native)
            yield session, UndoStack()
            session.check_projection()
        finally:
            native.destroy()

    return regenerate, open_scene


def _balcony():
    return SceneOverrides("City").add_entity({
        "name": "Balcony", "uuid": "balcony", "pose": {"position": [1, 2, 3]},
        "children": [{"name": "Rail", "uuid": "rail"}],
    }, "house")


def test_orphan_survives_saves_returns_by_uuid_and_can_be_rebound_or_removed(city):
    regenerate, open_scene = city
    layer = _balcony()
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        assert issue.address == PARENT and "house" in issue.reason
        assert "Balcony" in describe_issue(s, issue)
        assert s.scene.get_entity("balcony") is None
        s.save(s.document.path)
        before = s.document.path.read_bytes()
        s.save(s.document.path)
        assert s.document.path.read_bytes() == before and s.document.overrides == layer.local
        repair = OverrideRepair(s, issue)
        assert RepairTarget(PARENT, "balcony") not in repair.targets()
        assert RepairTarget(PARENT, "rail") not in repair.targets()
        stack.push(repair.rebind_action(RepairTarget(PARENT, "west")))
        assert s.scene.get_entity("balcony").parent.uuid == "west"
        assert s.scene.get_entity("rail").parent.uuid == "balcony"
        assert not s.diagnostics and s.dirty
        stack.undo()
        assert s.scene.get_entity("balcony") is None
        assert s.diagnostics == [issue] and not s.dirty
        stack.redo()
        assert not s.diagnostics
        stack.undo()
        stack.push(repair.remove_action())
        assert not s.diagnostics and s.layer.local == {}
        stack.undo()
        assert s.layer.local == layer.local
    base = regenerate({"name": "Regenerated", "uuid": "house"})
    with open_scene() as (s, _):
        assert not s.diagnostics
        assert s.scene.get_entity("balcony").parent.uuid == "house"
        assert s.scene.get_entity("rail").parent.uuid == "balcony"
        assert s.ancestors[0].read_bytes() == base


def test_replacement_is_never_matched_by_type_without_explicit_rebind(city):
    regenerate, open_scene = city
    base = regenerate(_light("other", "other-id", 8))
    layer = SceneOverrides("City").set(LIGHT, 42.0, kind="double", source_id="old")
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        assert "source_id" in issue.reason and "old" in issue.reason and "new" in issue.reason
        ref = s.scene.get_entity("lamp").get_tc_component("LightComponent")
        assert ref.require_field("intensity") == 2
        assert not s.can_edit_scalar(LIGHT)
        repair = OverrideRepair(s, issue)
        with pytest.raises(ValueError, match="cannot be rebound"):
            repair.rebind_action(RepairTarget(LIGHT, source_id="old"))
        stack.push(repair.rebind_action(RepairTarget(LIGHT, source_id="new")))
        assert ref.require_field("intensity") == 42 and not s.diagnostics
        assert s.can_edit_scalar(LIGHT)
        stack.undo()
        assert s.diagnostics == [issue] and ref.require_field("intensity") == 2
        assert s.layer.local == layer.local
        stack.push(repair.remove_action())
        assert not s.diagnostics and s.layer.local == {} and ref.require_field("intensity") == 2
        stack.undo()
        target = FieldAddress("other", "LightComponent", "intensity")
        stack.push(repair.rebind_action(RepairTarget(target, source_id="other-id")))
        assert s.scene.get_entity("other").get_tc_component("LightComponent").require_field("intensity") == 42
        assert ref.require_field("intensity") == 2
        s.save(s.document.path)
        assert s.ancestors[0].read_bytes() == base
    with open_scene() as (s, _):
        assert s.scene.get_entity("other").get_tc_component("LightComponent").require_field("intensity") == 42
        assert not s.diagnostics


def test_incompatible_kind_preserves_pin_and_no_implicit_conversion(city):
    regenerate, open_scene = city
    other = _light("other", "other-id")
    other["components"][0]["data"]["max_distance"] = 100.0
    regenerate(other)
    layer = SceneOverrides("City").set(LIGHT, 9.0, source_id="new", kind="float")
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        assert "incompatible kind" in issue.reason and "float" in issue.reason and "double" in issue.reason
        assert s._kind("LightComponent", "max_distance") == "float"
        repair = OverrideRepair(s, issue)
        assert repair.targets() == []
        with pytest.raises(ValueError):
            repair.rebind_action(RepairTarget(LIGHT, source_id="new"))
        s.save(s.document.path)
        assert s.document.overrides == layer.local
        stack.push(repair.remove_action())
        assert not s.diagnostics
        stack.undo()
        assert s.diagnostics == [issue]
        assert s.scene.get_entity("lamp").get_tc_component("LightComponent").require_field("intensity") == 2


def test_only_a_retired_path_can_be_mapped_to_a_different_scalar_of_the_same_kind(city):
    _, open_scene = city
    former = FieldAddress("lamp", "LightComponent", "brightness")
    layer = SceneOverrides("City").set(former, 3.5, source_id="new", kind="double")
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        assert "unknown component field" in issue.reason
        repair = OverrideRepair(s, issue)
        target = RepairTarget(LIGHT, source_id="new")
        assert repair.targets() == [target]
        stack.push(repair.rebind_action(target))
        assert not s.diagnostics and s.layer.contains(LIGHT) and not s.layer.contains(former)
        ref = s.scene.get_entity("lamp").get_tc_component("LightComponent")
        assert ref.require_field("intensity") == 3.5
        stack.undo()
        assert ref.require_field("intensity") == 2 and s.diagnostics == [issue]


def test_inherited_issues_read_only_and_save_as_tracks_owner_across_undo(city, tmp_path):
    _, open_scene = city
    with open_scene(_balcony(), upper=True) as (s, _):
        issue, = s.diagnostics
        city_path = tmp_path / "City.scene"
        before = city_path.read_bytes()
        assert issue.source == str(city_path)
        assert "read only" in describe_issue(s, issue)
        with pytest.raises(ValueError, match="owning scene"):
            OverrideRepair(s, issue)
        s.save(s.document.path)
        assert city_path.read_bytes() == before
    with open_scene() as (s, stack):
        issue, = s.diagnostics
        repair = OverrideRepair(s, issue)
        stack.push(repair.remove_action())
        fork = tmp_path / "Fork.scene"
        s.save(fork)
        stack.undo()
        new_issue, = s.diagnostics
        assert new_issue.source == str(fork)
        with pytest.raises(ValueError, match="owning scene"):
            repair.remove_action()
        stack.push(OverrideRepair(s, new_issue).rebind_action(RepairTarget(PARENT, "west")))
        assert not s.diagnostics


def test_missing_entity_can_target_suppressed_but_never_replace_an_existing_pin(city):
    regenerate, open_scene = city
    regenerate({"uuid": "hidden", "name": "Hidden"})
    lost = FieldAddress("lost", None, "transform.position")
    hidden = FieldAddress("hidden", None, "transform.position")
    pinned = FieldAddress("west", None, "transform.position")
    suppression = FieldAddress("hidden", None, "suppressed")
    layer = SceneOverrides("City").set(lost, [3, 0, 0]).set(pinned, [0, 0, 0]).set(suppression, True)
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        repair = OverrideRepair(s, issue)
        assert "Suppressed" in repair.target_label(RepairTarget(hidden))
        assert RepairTarget(pinned) not in repair.targets()
        stack.push(repair.rebind_action(RepairTarget(hidden)))
        assert s.scene.get_entity("hidden") is None and not s.diagnostics
        assert s.view.document.value(hidden) == [3, 0, 0] and s.layer.contains(pinned)
        stack.push(s.suppression_action("hidden", None, None))
        assert s.scene.get_entity("hidden").transform.local_pose().lin.x == 3
        stack.undo()
        stack.undo()
        assert s.layer.local == layer.local


def test_unapplied_component_addition_and_missing_order_anchor(city):
    _, open_scene = city
    layer = SceneOverrides("City").add_component("gone", _light("gone", "local")["components"][0])
    order = FieldAddress.after("west")
    layer = layer.set(order, "lost-anchor")
    with open_scene(layer) as (s, stack):
        issues = {d.address.field: d for d in s.diagnostics}
        addition = OverrideRepair(s, issues["added_components"])
        target = RepairTarget(FieldAddress("west", "LightComponent", "added_components"))
        assert addition.targets() == [target]
        stack.push(addition.rebind_action(target))
        assert s.scene.get_entity("west").get_tc_component("LightComponent").source_id == "local"
        stack.undo()
        stack.push(addition.remove_action())
        assert len(s.diagnostics) == 1
        stack.undo()
        ordering = OverrideRepair(s, issues["after"])
        stack.push(ordering.rebind_action(RepairTarget(order, "lamp")))
        assert [node.uuid for node in s.scene.root_entities] == ["lamp", "west"]
        stack.undo()
        assert [node.uuid for node in s.scene.root_entities] == ["west", "lamp"]
        assert s.layer.local == layer.local


def test_rebinding_a_lost_anchor_moves_the_whole_chain_without_replacing_entities(city):
    regenerate, open_scene = city
    regenerate({"uuid": "follower", "name": "Follower"}, {"uuid": "east", "name": "East"})
    address = FieldAddress.after("west")
    layer = SceneOverrides("City").set(address, "gone").set(FieldAddress.after("follower"), "west")
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        repair = OverrideRepair(s, issue)
        assert RepairTarget(address, "follower") not in repair.targets()
        assert RepairTarget(address, "west") not in repair.targets()
        follower = s.scene.get_entity("follower")
        before = [e.uuid for e in s.scene.root_entities]
        stack.push(repair.rebind_action(RepairTarget(address, "east")))
        assert [e.uuid for e in s.scene.root_entities] == ["lamp", "east", "west", "follower"]
        assert not s.diagnostics and follower.valid()
        stack.undo()
        assert [e.uuid for e in s.scene.root_entities] == before
        assert s.diagnostics == [issue] and follower.valid()
        stack.redo()
        assert not s.diagnostics and follower.valid()


def test_stale_repair_and_unrecorded_changes_cannot_overwrite_the_scene(city):
    _, open_scene = city
    with open_scene(_balcony()) as (s, stack):
        repair = OverrideRepair(s, s.diagnostics[0])
        command = repair.rebind_action(RepairTarget(PARENT, "west"))
        s.scene.get_entity("west").name = "Outside history"
        with pytest.raises(ValueError, match="Unrecorded"):
            stack.push(command)
        assert len(stack) == 0 and not s.dirty and s.scene.get_entity("balcony") is None
        s.scene.get_entity("west").name = "West"
        stack.push(s.field_action("west", None, "transform.position", reset=False))
        with pytest.raises(ValueError, match="changed"):
            repair.remove_action()
        assert len(stack) == 1 and len(s.diagnostics) == 1


def test_replacement_groups_fields_only_when_all_types_match_and_restores_them_together(city):
    regenerate, open_scene = city
    replacement = _light("east", "new-east")
    replacement["components"][0]["data"]["range"] = 4.0
    regenerate(replacement)
    brightness = FieldAddress("east", "LightComponent", "intensity")
    radius = FieldAddress("east", "LightComponent", "range")
    layer = SceneOverrides("City").set(brightness, 12.0, kind="double", source_id="old")
    layer = layer.set(radius, 8.0, kind="double", source_id="old")
    with open_scene(layer) as (s, stack):
        assert len(s.diagnostics) == 2
        repair = OverrideRepair(s, next(issue for issue in s.diagnostics if issue.address == brightness))
        target = RepairTarget(brightness, source_id="new-east", related_fields=("range",))
        assert target in repair.targets() and "rebind together" in repair.target_label(target)
        assert RepairTarget(brightness, source_id="new-east") not in repair.targets()
        stack.push(repair.rebind_action(target))
        ref = s.scene.get_entity("east").get_tc_component("LightComponent")
        assert ref.require_field("intensity") == 12 and ref.require_field("range") == 8
        assert not s.diagnostics
        stack.undo()
        assert ref.require_field("intensity") == 2 and ref.require_field("range") == 4
        assert len(s.diagnostics) == 2 and s.layer.local == layer.local
    wrong = layer.set(radius, 8, kind="int", source_id="old")
    with open_scene(wrong) as (s, _):
        repair = OverrideRepair(s, next(issue for issue in s.diagnostics if issue.address == brightness))
        assert not any(t.address.entity == "east" for t in repair.targets())


def test_replacement_is_visible_until_suppression_is_explicitly_rebound(city):
    _, open_scene = city
    address = FieldAddress("lamp", "LightComponent", "suppressed")
    layer = SceneOverrides("City").set(address, True, source_id="old")
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        lamp = s.scene.get_entity("lamp")
        assert lamp.get_tc_component("LightComponent").source_id == "new"
        repair = OverrideRepair(s, issue)
        stack.push(repair.rebind_action(RepairTarget(address, source_id="new")))
        assert lamp.get_tc_component("LightComponent") is None
        assert not s.diagnostics and s.view.suppression("lamp", "LightComponent").own
        stack.undo()
        assert lamp.get_tc_component("LightComponent").source_id == "new"
        assert s.layer.local == layer.local and s.diagnostics == [issue]


def test_replaced_component_order_is_rebound_to_new_id_only_after_confirmation(city):
    regenerate, open_scene = city
    node = _light("east", "new-east")
    node["components"].append({"type": "MeshComponent", "source_id": "mesh", "data": {}})
    regenerate(node)
    address = FieldAddress.after("east", "LightComponent")
    layer = SceneOverrides("City").set(address, "mesh", source_id="old-east")
    with open_scene(layer) as (s, stack):
        issue, = s.diagnostics
        repair = OverrideRepair(s, issue)
        target = RepairTarget(address, "mesh", "new-east")
        assert "new-east" in repair.target_label(target)
        stack.push(repair.rebind_action(target))
        east = s.scene.get_entity("east")
        assert [ref.source_id for ref in east.tc_components] == ["mesh", "new-east"]
        assert not s.diagnostics
        stack.undo()
        assert [ref.source_id for ref in east.tc_components] == ["new-east", "mesh"]
        assert s.layer.local == layer.local and s.diagnostics == [issue]
