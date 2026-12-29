"""Synchronize real prefab instances, their scene metadata and undo history."""

from contextlib import contextmanager
import json
import uuid

import pytest

from termin.editor_core.editor_commands import DeleteEntityCommand, RenameEntityCommand, TransformEditCommand
from termin.editor_core.scene_recipe_adapter import SceneRecipeAdapter
from termin.editor_core.undo_stack import UndoStack
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.geombase import GeneralPose3, Vec3
from termin.inspect import InspectField
from termin.prefab import PrefabAsset, PrefabInstanceState
from termin.scene import Entity, PythonComponent, publish_python_component
from termin.scene_recipe import SceneRecipeService, model


class RecipeReferenceProbe(PythonComponent):
    inspect_fields = {"target": InspectField(path="target", label="Target", kind="entity")}

    def __init__(self, target=None):
        super().__init__()
        self.target = target


@pytest.fixture
def prefabs(scene, resource_manager):
    def make(name):
        root = scene.create_entity(name)
        root.create_child(name + " child")
        asset = PrefabAsset.from_entity(root)
        resource_manager.register_prefab(name, asset)
        return asset

    return make("Cover"), make("Vent")


@pytest.fixture
def open_bridge(player_runtime, resource_manager):
    manager = SceneManager()
    key = SceneKey("Bridge", SceneRole.AUTHORING)

    @contextmanager
    def open_scene(path=None, *, save_to=None):
        scene = manager.load_scene(key, str(path)) if path else manager.create_scene(key)
        stack = UndoStack()
        try:
            adapter = SceneRecipeAdapter(
                scene_provider=lambda: scene, resource_manager=resource_manager, is_play_mode=lambda: False,
                push_undo_command=stack.push, refresh_editor=lambda: None, request_render_update=lambda: None,
            )
            yield scene, stack, SceneRecipeService(adapter).run
            if save_to:
                assert manager.save_scene(key, str(save_to))
        finally:
            stack.clear()
            assert manager.close_scene(key)

    return open_scene


def _recipe(asset, *keys):
    return {
        "version": 1, "namespace": "ba5bd7be-daba-4ae1-89e8-9321ee1a2530",
        "objects": [dict(id=key, prefab=asset.uuid) for key in keys],
    }


def _move(stack, entity, xyz):
    transform = entity.transform
    stack.push(TransformEditCommand(transform, transform.local_pose(), GeneralPose3(lin=Vec3(*xyz))))


@pytest.mark.parametrize("scene_uuid", ["persistent-bridge", ""])
def test_clean_rebuild_preserves_placement_and_prefab_identities(prefabs, open_bridge, tmp_path, scene_uuid):
    cover, _ = prefabs
    recipe = _recipe(cover, "east", "west")
    path = tmp_path / "Bridge.scene"
    path.write_text(json.dumps({"scene": {"uuid": scene_uuid, "entities": []}}), encoding="utf-8")

    def build():
        with open_bridge(path) as (scene, _, run):
            entries = run("sync", recipe)["ledger"]["objects"]
            assert scene.uuid == scene_uuid
            identities = {}
            for key, entry in entries.items():
                root = scene.get_entity(entry["uuid"])
                content, = root.children()
                child, = content.children()
                state = content.get_component(PrefabInstanceState)
                assert state.mapping_valid and content.uuid == entry["content_uuid"]
                assert state.entity_for_source(cover.root_data["uuid"]) == content
                assert state.entity_for_source(cover.root_data["children"][0]["uuid"]) == child
                identities[key] = (root.uuid, content.uuid, child.uuid)
            return identities

    original = build()
    assert build() == original
    assert len(set(original["east"] + original["west"])) == 6


def test_sync_rolls_back_deletion_and_creation_on_occupied_prefab_uuid(prefabs, open_bridge):
    cover, _ = prefabs
    recipe = _recipe(cover, "east", "west")
    with open_bridge() as (scene, stack, run):
        occupied = run("sync", recipe)["ledger"]["objects"]["west"]["content_uuid"]
        created = scene.serialize()
        stack.undo()
        assert scene.entity_count() == 0 and not scene.has_metadata_value(model.STATE_KEY)
        stack.redo()
        assert scene.serialize() == created and not run("plan", recipe)["actions"]
        run("sync", _recipe(cover, "before"))
        scene.add(Entity(name="Already present", uuid=occupied))
        before = scene.serialize(), stack.done_commands

        missing = _recipe(cover, "east")
        missing["objects"][0]["prefab"] = str(uuid.uuid4())
        with pytest.raises(ValueError, match="Prefab not available"):
            run("sync", missing)
        assert (scene.serialize(), stack.done_commands) == before

        # Sync removes "before" and creates "east" before instantiating the occupied "west".
        with pytest.raises(RuntimeError, match="already occupies UUID"):
            run("sync", recipe)
        assert (scene.serialize(), stack.done_commands) == before


def test_sync_preserves_saved_unkeyed_prefab_uuids(prefabs, open_bridge, tmp_path, monkeypatch):
    cover, _ = prefabs
    recipe = _recipe(cover, "east")
    path = tmp_path / "Bridge.scene"
    with open_bridge(save_to=path) as (scene, _, run), monkeypatch.context() as legacy:
        scene.uuid = "persistent-bridge"
        # Simulate a scene saved before placements had stable child keys.
        instantiate = cover.instantiate
        legacy.setattr(cover, "instantiate", lambda *, scene, parent, **_: instantiate(scene, parent))
        content = run("sync", recipe)["ledger"]["objects"]["east"]["content_uuid"]
        child = scene.get_entity(content).children()[0].uuid

    with open_bridge(path) as (scene, _, run):
        recipe["objects"][0]["position"] = [5, 0, 0]
        report = run("sync", recipe)
        assert report["applied"] and not run("plan", recipe)["actions"]
        assert report["ledger"]["objects"]["east"]["content_uuid"] == content
        assert scene.get_entity(content).children()[0].uuid == child


def test_sync_keeps_manual_edits_and_resolves_conflicts_atomically(prefabs, open_bridge):
    cover, _ = prefabs
    recipe = _recipe(cover, "east", "west", "north")
    with open_bridge() as (scene, stack, run):
        entries = run("sync", recipe)["ledger"]["objects"]
        east, west, north = (scene.get_entity(entries[key]["uuid"]) for key in ("east", "west", "north"))
        _move(stack, east, (7, 0, 0))
        stack.push(RenameEntityCommand(east, east.name, "South cover"))
        stack.push(DeleteEntityCommand(scene, west))
        recipe["objects"][2]["position"] = [9, 0, 0]
        assert run("sync", recipe)["applied"]
        assert east.name == "South cover" and east.transform.local_position().x == 7
        assert scene.get_entity(entries["west"]["uuid"]) is None and north.transform.local_position().x == 9

        recipe["objects"][0]["position"] = [11, 0, 0]
        recipe["objects"].append(dict(id="extra", prefab=cover.uuid))
        before = scene.serialize()
        assert not run("sync", recipe)["applied"] and scene.serialize() == before
        assert run("sync", recipe, resolutions={"east": {"position": "scene"}})["applied"]
        assert east.transform.local_position().x == 7 and scene.find_entity_by_name("extra") is not None
        assert not run("plan", recipe)["conflicts"]
        recipe["objects"][0]["position"] = [12, 0, 0]
        assert run("sync", recipe, resolutions={"east": {"position": "recipe"}})["applied"]
        assert east.transform.local_position().x == 12

        removed = dict(recipe, objects=[obj for obj in recipe["objects"] if obj["id"] in {"west", "north"}])
        assert not run("sync", removed)["applied"]
        assert run("sync", removed, resolutions={"east": {"existence": "scene"}})["applied"]
        assert scene.get_entity(east.uuid) == east and scene.find_entity_by_name("extra") is None
        assert "east" not in scene.get_metadata_value(model.STATE_KEY)["objects"]
        conflict, = run("plan", recipe)["conflicts"]
        assert (conflict["id"], conflict["field"]) == ("east", "identity")
        stack.undo()
        assert "east" in scene.get_metadata_value(model.STATE_KEY)["objects"]
        assert scene.find_entity_by_name("extra") is not None


def test_replace_preserves_wrapper_references_and_protects_content(prefabs, open_bridge, tmp_path):
    publish_python_component(RecipeReferenceProbe, owner="recipe-sync-verification")
    cover, vent = prefabs
    recipe = _recipe(cover, "east", "west")
    path = tmp_path / "Bridge.scene"
    with open_bridge(save_to=path) as (scene, stack, run):
        entries = run("sync", recipe)["ledger"]["objects"]
        east = scene.get_entity(entries["east"]["uuid"])
        east.name = "South cover"
        _move(stack, east, (12, 0, 0))
        reference = RecipeReferenceProbe(east)
        scene.create_entity("watcher").add_component(reference)
        east.add_component(RecipeReferenceProbe(scene.get_entity(entries["west"]["uuid"])))
        before = scene.serialize()
        assert run("replace", recipe, selector=east.name, prefab=vent.uuid)["applied"]
        assert reference.target == east and east.uuid == entries["east"]["uuid"]
        assert east.get_component(RecipeReferenceProbe).target.uuid == entries["west"]["uuid"]
        assert east.name == "South cover" and east.transform.local_position().x == 12
        assert run("list", recipe)["east"]["spec"]["prefab"] == vent.uuid
        stack.undo()
        assert scene.serialize() == before
        stack.redo()
        content, = east.children()
        reference.target = content
        assert not run("replace", recipe, selector="east", prefab=cover.uuid)["applied"]
        reference.target = east
        stack.push(RenameEntityCommand(content, content.name, "manual edit"))
        assert not run("replace", recipe, selector="east", prefab=cover.uuid)["applied"]
        stack.undo()

    with open_bridge(path) as (_, _, run):
        plan = run("plan", recipe)
        assert not plan["conflicts"] and not plan["actions"]
        current = run("list", recipe)["east"]
        assert current["spec"]["prefab"] == vent.uuid and not current["replacement_blocks"]


def test_reset_only_selected_transforms_and_preserve_name_override(prefabs, open_bridge):
    cover, _ = prefabs
    recipe = _recipe(cover, "east", "west")
    with open_bridge() as (scene, stack, run):
        ledger = run("sync", recipe)["ledger"]
        east, west = (scene.get_entity(ledger["objects"][key]["uuid"]) for key in ("east", "west"))
        content, = east.children()
        child, = content.children()
        for entity, xyz in ((east, (2, 3, 0)), (west, (5, 6, 0)), (child, (0, 14, 0))):
            _move(stack, entity, xyz)
        stack.push(RenameEntityCommand(child, child.name, "Custom inner name"))
        before = scene.serialize()
        recipe["objects"][1]["position"] = [99, 0, 0]  # Unrelated conflict must stay unresolved.
        result = run("reset-transform", recipe, selector="east")
        assert result["applied"] and len(result["actions"]) == 1
        assert list(east.transform.local_position()) == list(child.transform.local_position()) == [0, 0, 0]
        assert child.name == "Custom inner name" and list(west.transform.local_position()) == [5, 6, 0]
        assert content.get_component(PrefabInstanceState).property_override_count == 1
        assert scene.get_metadata_value(model.STATE_KEY) == ledger
        after = scene.serialize()
        stack.undo()
        assert scene.serialize() == before
        stack.redo()
        assert scene.serialize() == after
        assert not run("reset-transform", recipe, selector="east")["actions"]
