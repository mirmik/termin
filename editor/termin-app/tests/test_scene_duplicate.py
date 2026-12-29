"""References between inherited and local entities survive edits to a derived scene."""

import json

import pytest

from termin.animation_components import AnimationPlayer
from termin.editor_core.editor_commands import DuplicateEntityCommand
from termin.inspect import InspectField
from termin.scene import PythonComponent, publish_python_component
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides


@pytest.fixture(autouse=True)
def branch_links(player_runtime):
    class BranchLinks(PythonComponent):
        inspect_fields = {
            "target": InspectField(path="target", kind="entity"),
            "targets": InspectField(path="targets", kind="list[entity]"),
            "note": InspectField(path="note", kind="string"),
        }

        def __init__(self):
            super().__init__()
            self.target = None
            self.targets = []
            self.note = ""

    publish_python_component(BranchLinks, owner="termin-app-tests")


def _links(kind, target):
    targets = [{"uuid": target}, {"uuid": "outside"}]
    if kind == "AnimationPlayer":
        return {"type": kind, "source_id": f"to-{target}", "data": {"node_targets": targets}}
    return {"type": "BranchLinks", "source_id": f"to-{target}", "data": {
        "target": {"uuid": target},
        "targets": targets,
        "note": target,
    }}


def _city(tmp_path, house):
    base = tmp_path / "Base.scene"
    base.write_text(json.dumps({"scene": {"uuid": "base", "entities": [
        house, {"uuid": "outside", "name": "Outside"},
    ]}}), encoding="utf-8")
    parent, = read_scene_chain(tmp_path, base)
    return new_derived_document(tmp_path, "City.scene", parent)


def test_inherited_link_and_local_backlink_reject_hiding_only_the_child(tmp_path, open_scene_session):
    house = {"uuid": "house", "name": "House", "components": [_links("BranchLinks", "house")]}
    derived = _city(tmp_path, house)
    layer = SceneOverrides("City").add_entity({
        "uuid": "balcony", "name": "Balcony", "components": [_links("BranchLinks", "house")],
    }, "house")
    layer = layer.set(
        FieldAddress("house", "BranchLinks", "target"), {"uuid": "balcony"}, kind="entity", source_id="to-house",
    )
    with open_scene_session(derived.with_overrides(layer.local)) as (session, stack):
        for src, dst in (("house", "balcony"), ("balcony", "house")):
            assert session.scene.get_entity(src).get_python_component("BranchLinks").target.uuid == dst
        with pytest.raises(ValueError, match="missing referenced entity"):
            stack.push(session.suppression_action("balcony", None, True))
        assert not session.dirty and not stack.can_undo
        assert session.scene.get_entity("balcony").parent.uuid == "house"


@pytest.mark.parametrize("kind", ["BranchLinks", "AnimationPlayer"])
def test_duplicate_mixed_branch_remaps_only_visible_internal_references(tmp_path, kind, open_scene_session):
    house = {"uuid": "house", "name": "House", "children": [{"uuid": "hidden", "name": "Hidden"}]}
    derived = _city(tmp_path, house)
    balcony = {"uuid": "balcony", "name": "Balcony", "components": [_links(kind, "house")]}
    patch = {
        "entities": {"house": {"added_components": [_links(kind, "balcony")]}, "hidden": {"suppressed": True}},
        "added_entities": [{"parent": "house", "entity": balcony}],
    }
    write_scene_document(derived.with_overrides(patch))

    def check_branch(scene, root, child):
        for owner, target, note in ((root, child, "balcony"), (child, root, "house")):
            entity = scene.get_entity(owner)
            targets = [scene.get_entity(target), scene.get_entity("outside")]
            if kind == "AnimationPlayer":
                assert entity.get_component(AnimationPlayer).node_targets == targets
            else:
                links = entity.get_python_component("BranchLinks")
                assert links.target == targets[0]
                assert links.targets == targets
                assert links.note == note

    with open_scene_session(derived.path) as (session, stack):
        scene = session.scene
        check_branch(scene, "house", "balcony")
        # A local target cannot disappear from the document while a surviving
        # component still references it, even when both are hidden by the house.
        for hidden in (False, True):
            if hidden:
                stack.push(session.suppression_action("house", None, True))
            before, live = session.layer.local, scene.serialize()
            with pytest.raises(ValueError, match="cannot delete referenced entity 'balcony'"):
                stack.push(session.delete_action("balcony"))
            assert session.layer.local == before and scene.serialize() == live
            if hidden:
                stack.undo()
        duplicate = DuplicateEntityCommand(scene, scene.get_entity("house"))
        stack.push(session.wrap(duplicate))
        root = duplicate.entity.uuid
        child, = duplicate.entity.children()
        child_id = child.uuid
        assert root != child_id
        assert {root, child_id}.isdisjoint({"house", "balcony", "hidden", "outside"})
        check_branch(scene, root, child_id)
        check_branch(scene, "house", "balcony")
        copied = session.layer.local
        assert [item["parent"] for item in copied["added_entities"]] == ["house", None, root]
        stack.undo()
        assert session.layer.local == patch and not session.dirty
        assert scene.get_entity(root) is None and scene.get_entity(child_id) is None
        stack.redo()
        assert session.layer.local == copied
        check_branch(scene, root, child_id)
        stack.push(session.delete_action(root))
        assert session.layer.local == patch and scene.get_entity(root) is None
        stack.undo()
        assert session.layer.local == copied
        check_branch(scene, root, child_id)
        session.save(derived.path)

    with open_scene_session(derived.path) as (reopened, _):
        assert reopened.layer.local == copied
        check_branch(reopened.scene, root, child_id)
