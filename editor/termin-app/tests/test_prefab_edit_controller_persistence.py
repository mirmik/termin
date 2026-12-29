import pytest

from termin.editor_core.prefab_edit_controller import PrefabEditController
from termin.engine import SceneKey, SceneManager, SceneMode, SceneRole
from termin.inspect import InspectField
from termin.prefab.persistence import PrefabPersistence, load_document
from termin.scene import PythonComponent, publish_python_component


EDITOR = SceneKey("City.scene", SceneRole.AUTHORING)
PREFAB = SceneKey("prefab", SceneRole.AUTHORING)


@pytest.fixture
def editor(player_runtime, resource_manager):
    manager = SceneManager()
    manager.create_scene(EDITOR)
    manager.set_mode(EDITOR, SceneMode.STOP)
    yield manager, PrefabEditController(manager, resource_manager, get_editor_scene_name=lambda: EDITOR.identity)
    for entry in manager.scene_entries():
        manager.close_scene(entry.key)


def test_prefab_editor_preserves_hierarchy_and_internal_references(editor, tmp_path):
    class PrefabLink(PythonComponent):
        inspect_fields = {"target": InspectField(path="target", kind="entity")}
        target = None

    publish_python_component(PrefabLink, owner="termin-app-tests")
    manager, controller = editor
    author = SceneKey("source", SceneRole.AUTHORING)
    root = manager.create_scene(author).create_entity("[Root]")
    child = root.create_child("Child")
    child.create_child("Grandchild")
    link = PrefabLink()
    link.target = child
    root.add_component(link)
    root_id, child_id, link_id = root.uuid, child.uuid, link.source_id
    path = tmp_path / "Nested.prefab"
    PrefabPersistence().save(root, path, uuid="asset")
    manager.close_scene(author)

    assert controller.open_prefab(path)
    assert manager.get_mode(EDITOR) == SceneMode.INACTIVE
    assert controller.root_entity.uuid == root_id
    loaded_child = controller.root_entity.find_child("Child")
    assert loaded_child.uuid == child_id and loaded_child.find_child("Grandchild").valid()
    loaded_link = controller.root_entity.get_python_component("PrefabLink")
    assert loaded_link.source_id == link_id and loaded_link.target == loaded_child

    loaded_child.name = "Renamed"
    assert controller.save()
    controller.exit()
    assert not manager.has_scene(PREFAB)
    assert manager.get_mode(EDITOR) == SceneMode.STOP
    saved = load_document(path)
    assert (saved.version, saved.uuid) == ("3.0", "asset")
    saved_child, = saved.data["root"]["children"]
    assert (saved_child["name"], saved_child["uuid"]) == ("Renamed", child_id)
    saved_link, = saved.data["root"]["components"]
    assert (saved_link["source_id"], saved_link["data"]["target"]["uuid"]) == (link_id, child_id)


def test_failed_prefab_load_leaves_editor_scene_untouched(editor, tmp_path):
    manager, controller = editor
    path = tmp_path / "Legacy.prefab"
    path.write_text('{"version":"2.0","uuid":"legacy","root":{}}', encoding="utf-8")
    assert not controller.open_prefab(path)
    assert not controller.is_editing and controller.root_entity is None
    assert not manager.has_scene(PREFAB)
    assert manager.get_mode(EDITOR) == SceneMode.STOP
