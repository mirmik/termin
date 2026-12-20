"""Cloning a visible subtree of a derived scene must preserve reference identity."""

import json

import pytest

from termin.animation_components import AnimationPlayer
from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.editor_commands import DuplicateEntityCommand
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.inspect import InspectField
from termin.scene import PythonComponent, TcScene, publish_python_component
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()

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
    yield
    shutdown_player()


def _links(kind, target):
    targets = [{"uuid": target}, {"uuid": "outside"}]
    if kind == "AnimationPlayer":
        return {"type": kind, "source_id": f"to-{target}", "data": {"node_targets": targets}}
    return {"type": "BranchLinks", "source_id": f"to-{target}", "data": {
        "target": {"uuid": target},
        "targets": targets,
        "note": target,
    }}


@pytest.mark.parametrize("kind", ["BranchLinks", "AnimationPlayer"])
def test_duplicate_mixed_branch_remaps_only_visible_internal_references(tmp_path, kind):
    house = {"uuid": "house", "name": "House", "children": [{"uuid": "hidden", "name": "Hidden"}]}
    base = tmp_path / "Base.scene"
    base.write_text(json.dumps({"scene": {"uuid": "base", "entities": [
        house, {"uuid": "outside", "name": "Outside"},
    ]}}))
    parent, = read_scene_chain(tmp_path, base)
    derived = new_derived_document(tmp_path, "City.scene", parent)
    balcony = {"uuid": "balcony", "name": "Balcony", "components": [_links(kind, "house")]}
    patch = {
        "entities": {"house": {"added_components": [_links(kind, "balcony")]}, "hidden": {"suppressed": True}},
        "added_entities": [{"parent": "house", "entity": balcony}],
    }
    write_scene_document(derived.with_overrides(patch))
    session = SceneEditingSession(read_scene_chain(tmp_path, derived.path))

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

    scene = TcScene.create("city", derived.uuid)
    try:
        scene.load_from_data(session.project())
        session.attach(scene)
        check_branch(scene, "house", "balcony")
        stack = UndoStack()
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
    finally:
        scene.destroy()

    reopened = SceneEditingSession(read_scene_chain(tmp_path, derived.path))
    assert reopened.layer.local == copied
    scene = TcScene.create("reopened", derived.uuid)
    try:
        scene.load_from_data(reopened.project())
        check_branch(scene, root, child_id)
    finally:
        scene.destroy()
