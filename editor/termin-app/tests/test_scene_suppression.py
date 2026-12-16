"""Edit the full authoring graph while only visible objects have native instances."""

from contextlib import contextmanager
import json

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress

POS = FieldAddress("tree", None, "transform.position")
LIGHT = FieldAddress("lamp", "LightComponent", "intensity")


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def city(tmp_path):
    base = tmp_path / "A.scene"
    data = {"uuid": "city", "entities": [
        {"uuid": "before", "name": "Before"},
        {"uuid": "tree", "name": "Tree", "enabled": False, "pose": {"position": [1, 0, 0]},
         "children": [{"uuid": "crown", "name": "Crown"}, {"uuid": "trunk", "name": "Trunk"}]},
        {"uuid": "lamp", "name": "Lamp", "components": [
            {"type": "LightComponent", "source_id": "light", "data": {"intensity": 2}},
            {"type": "MeshComponent", "source_id": "mesh", "data": {}},
            {"type": "MeshRenderer", "source_id": "renderer", "data": {}},
        ]},
    ]}
    base.write_text(json.dumps({"scene": data}))
    parent, = read_scene_chain(tmp_path, base)
    for name in "BCD":
        parent = new_derived_document(tmp_path, f"{name}.scene", parent)
        write_scene_document(parent)

    @contextmanager
    def open_layer(name):
        s = SceneEditingSession(read_scene_chain(tmp_path, f"{name}.scene"))
        scene = TcScene.create(name, s.document.uuid)
        try:
            scene.load_from_data(s.project())
            s.attach(scene)
            yield s, UndoStack()
            s.check_projection()
        finally:
            scene.destroy()

    return open_layer


def test_suppression_round_trip_hidden_changes_and_history(city):
    with city("B") as (s, stack):
        tree = s.scene.get_entity("tree")
        lamp = s.scene.get_entity("lamp")
        stack.push(s.edit_fields({POS: [2, 0, 0]}, "Move"))
        stack.push(s.suppression_action("tree", None, True))
        assert not tree.valid() and lamp.valid()
        assert s.scene.get_entity("crown") is None
        stack.undo()
        assert [node.uuid for node in s.scene.root_entities] == ["before", "tree", "lamp"]
        assert not s.scene.get_entity("tree").enabled
        stack.redo()
        stack.push(s.suppression_action("lamp", "LightComponent", True))
        assert [r.source_type for r in lamp.tc_components] == ["MeshComponent", "MeshRenderer"]
        stack.undo()
        assert [r.source_type for r in lamp.tc_components] == ["LightComponent", "MeshComponent", "MeshRenderer"]
        stack.redo()
        s.save(s.document.path)

    with city("C") as (s, stack):
        assert s.view.suppression("tree").source == "B.scene"
        assert not s.view.suppression("tree").local
        assert s.view.suppression("crown").ancestor == "Tree · B.scene"
        assert not s.view.suppression("crown").own
        original = s.scene.serialize()
        stack.push(s.edit_fields({POS: [3, 0, 0]}, "Move"))
        stack.push(s.edit_fields({LIGHT: 7.0}, "Light"))
        stack.push(s.suppression_action("crown", None, True))
        assert s.view.suppression("crown").own
        assert s.view.document.value(LIGHT) == 7
        stack.push(s.field_action("tree", None, POS.field, reset=True))
        assert s.view.document.value(POS) == [2, 0, 0]
        stack.undo()
        assert s.view.document.value(POS) == [3, 0, 0]
        assert s.scene.serialize() == original
        s.save(s.document.path)

    with city("D") as (s, stack):
        assert s.scene.get_entity("tree") is None
        stack.push(s.suppression_action("tree", None, False))
        tree = s.scene.get_entity("tree")
        assert not tree.enabled and tree.transform.local_pose().lin.x == 3
        assert s.scene.get_entity("trunk").parent.uuid == "tree"
        assert s.scene.get_entity("crown") is None
        stack.push(s.suppression_action("lamp", "LightComponent", False))
        light = s.scene.get_entity("lamp").get_tc_component("LightComponent")
        assert light.require_field("intensity") == 7 and light.source_id == "light"
        s.save(s.document.path)
        assert s.layer.local["entities"]["tree"] == {"suppressed": False}

    with city("D") as (s, stack):
        assert s.scene.get_entity("tree") is not None
        stack.push(s.suppression_action("tree", None, None))
        stack.push(s.suppression_action("lamp", "LightComponent", None))
        assert s.layer.local == {}
        assert s.scene.get_entity("tree") is None
        assert s.scene.get_entity("lamp").get_tc_component("LightComponent") is None
        stack.undo()
        stack.undo()
        assert not s.dirty and s.scene.get_entity("tree").valid()


def test_rejected_suppression_preserves_scene_layer_and_history(city):
    with city("B") as (s, stack):
        original = s.scene.serialize()
        with pytest.raises(ValueError, match="missing required component"):
            stack.push(s.suppression_action("lamp", "MeshComponent", True))
        assert not s.dirty and s.scene.serialize() == original and not stack.can_undo
        lamp = s.scene.get_entity("lamp")
        lamp.name = "External"
        with pytest.raises(ValueError, match="Unrecorded"):
            stack.push(s.suppression_action("tree", None, True))
        lamp.name = "Lamp"
        assert not s.dirty and s.scene.serialize() == original


def _controllers(session, stack):
    from termin.editor_core.entity_inspector_model import EntityInspectorController
    from termin.editor_core.scene_hierarchy_model import SceneHierarchyController

    def push(command, merge=False):
        stack.push(session.wrap(command), merge=merge)

    def toggle(uid, component, field, reset):
        push(session.field_action(uid, component, field, reset))

    def provider(scene):
        return session if session.scene.equal(scene) else None

    inspector = EntityInspectorController(undo_handler=push)
    inspector.set_scene(session.scene)
    inspector.set_document_provider(provider)
    inspector.set_scene_override_handlers(session.query, toggle)
    hierarchy = SceneHierarchyController(session.scene, undo_handler=push, dialog_service=None,
                                         on_object_selected=inspector.set_target)
    hierarchy.set_document_provider(provider)
    return hierarchy, inspector


def test_document_selection_edits_hidden_subtree_and_component(city):
    with city("B") as (s, stack):
        tree, inspector = _controllers(s, stack)
        tree.select_id("tree")
        tree.execute_context_action("suppress", "tree")
        assert inspector.snapshot.uuid == "tree" and inspector.snapshot.entity is None
        assert inspector.snapshot.suppression.label == "Suppressed · B.scene"
        assert [row.stable_id for row in tree.snapshot().nodes] == ["before", "tree", "crown", "trunk", "lamp"]
        assert {it.stable_id for it in tree.context_actions("tree")} == {
            "restore", "reset-suppression", "create-root",
        }
        tree.select_id("crown")
        assert tree.snapshot().expanded_ids == {"tree"}
        assert inspector.snapshot.suppression.label == "Hidden by Tree · B.scene"
        tree.execute_context_action("suppress", "crown")
        tree.execute_context_action("restore", "tree")
        assert s.scene.get_entity("crown") is None
        tree.execute_context_action("reset-suppression", "tree")
        assert s.layer.local == {"entities": {"crown": {"suppressed": True}}}
        tree.execute_context_action("suppress", "tree")
        tree.select_id("lamp")
        inspector.select_component(0)
        inspector.suppress_selected_component(True)
        assert inspector.snapshot.components[0].suppression.own
        assert "LightComponent" not in [item.type_name for item in inspector.available_component_types()]
        s.save(s.document.path)
    with city("C") as (s, stack):
        tree, inspector = _controllers(s, stack)
        tree.select_id("tree")
        assert inspector.snapshot.transform.enabled
        original = s.scene.serialize()
        inspector.set_transform((2, 0, 0), (0, 0, 0), (1, 1, 1))
        inspector.set_transform((3, 0, 0), (0, 0, 0), (1, 1, 1))
        assert len(stack) == 1
        assert s.layer.local == {"entities": {"tree": {"fields": {POS.field: [3, 0, 0]}}}}
        stack.undo()
        assert inspector.refresh().transform.position == (1, 0, 0)
        stack.redo()
        assert inspector.refresh().transform.position == (3, 0, 0)
        tree.select_id("lamp")
        inspector.select_component(0)
        assert inspector.snapshot.components[0].suppression.source == "B.scene"
        assert inspector.fields.snapshot.field_row("intensity").value == 2
        inspector.fields.apply_value("intensity", 5.5)
        row = next(item for item in inspector.snapshot.overrides if item.field == "intensity")
        assert row.local and row.base_source == "A.scene"
        inspector.toggle_scene_override(row)
        assert inspector.fields.snapshot.field_row("intensity").value == 2
        stack.undo()
        assert inspector.refresh().fields.field_row("intensity").value == 5.5
        assert s.scene.serialize() == original
        s.save(s.document.path)
    with city("D") as (s, stack):
        tree, inspector = _controllers(s, stack)
        tree.select_id("tree")
        tree.execute_context_action("restore", "tree")
        assert inspector.snapshot.entity.valid() and inspector.snapshot.transform.position == (3, 0, 0)
        stack.undo()
        tree.rebuild()
        assert inspector.snapshot.entity is None and inspector.snapshot.uuid == "tree"
        tree.select_id("lamp")
        inspector.select_component(0)
        inspector.suppress_selected_component(False)
        assert inspector.snapshot.components[0].suppression.label == "Restored · D.scene"
        assert inspector.fields.snapshot.field_row("intensity").value == 5.5
        inspector.suppress_selected_component(None)
        assert inspector.snapshot.components[0].suppression.own
        assert not s.dirty


def test_placement_survives_restore_undo_and_save(city, tmp_path):
    b = read_scene_chain(tmp_path, "B.scene")[-1]
    write_scene_document(b.with_overrides({"entities": {
        "tree": {"suppressed": True},
        "lamp": {"placement": {"parent": "tree", "after": "crown"}},
    }}))
    with city("B") as (s, stack):
        assert s.view.suppression("lamp").hidden and s.scene.get_entity("lamp") is None

    c = read_scene_chain(tmp_path, "C.scene")[-1]
    patch = {"entities": {"lamp": {
        "placement": {"parent": None, "after": "tree"},
        "components": {"MeshRenderer": {"source_id": "renderer", "after": None}},
    }}}
    write_scene_document(c.with_overrides(patch))
    with city("C") as (s, stack):
        tree, inspector = _controllers(s, stack)
        expected = ["MeshRenderer", "LightComponent", "MeshComponent"]

        def check_order():
            tree.rebuild()
            tree.select_id("lamp")
            assert [r.type_name for r in inspector.refresh().components] == expected
            assert [r.source_type for r in s.scene.get_entity("lamp").tc_components] == expected
            assert [r.uuid for r in s.scene.root_entities] == ["before", "lamp"]
            s.check_projection()

        check_order()
        tree.execute_context_action("restore", "tree")
        assert [r.uuid for r in s.scene.root_entities] == ["before", "tree", "lamp"]
        stack.undo()
        for component in (None, "MeshRenderer"):
            stack.push(s.suppression_action("lamp", component, True))
            stack.undo()
            check_order()
            stack.redo()
            stack.undo()
            check_order()
        s.save(s.document.path)
        assert read_scene_chain(tmp_path, c.path)[-1].overrides == patch


def test_component_under_suppressed_owner_keeps_its_own_state(city):
    with city("B") as (s, stack):
        tree, inspector = _controllers(s, stack)
        tree.execute_context_action("suppress", "lamp")
        tree.select_id("lamp")
        inspector.select_component(0)
        assert inspector.snapshot.components[0].suppression.ancestor == "Lamp · B.scene"
        inspector.fields.apply_value("intensity", 8.0)
        inspector.suppress_selected_component(True)
        assert s.scene.get_entity("lamp") is None
        tree.execute_context_action("restore", "lamp")
        assert inspector.snapshot.entity.valid()
        assert s.scene.get_entity("lamp").get_tc_component("LightComponent") is None
        inspector.select_component(0)
        inspector.suppress_selected_component(None)
        ref = s.scene.get_entity("lamp").get_tc_component("LightComponent")
        assert ref.require_field("intensity") == 8.0


def test_undo_duplicate_after_its_parent_was_restored(city):
    from termin.editor_core.editor_commands import DuplicateEntityCommand

    with city("B") as (s, stack):
        duplicate = DuplicateEntityCommand(s.scene, s.scene.get_entity("trunk"))
        stack.push(s.wrap(duplicate))
        uid = duplicate.entity.uuid
        stack.push(s.suppression_action("tree", None, True))
        stack.undo()
        assert s.scene.get_entity(uid).parent.uuid == "tree"
        stack.undo()
        assert s.scene.get_entity(uid) is None and not s.dirty
        stack.redo()
        assert s.scene.get_entity(uid).parent.uuid == "tree"


def test_native_tree_distinguishes_own_and_ancestor_suppression(city):
    from termin.editor_native.scene_tree import build_native_scene_tree
    from termin.gui_native import Rect, tc_ui_document_create, tc_ui_document_destroy

    with city("B") as (s, stack):
        tree, inspector = _controllers(s, stack)
        document = tc_ui_document_create()
        try:
            widget = build_native_scene_tree(
                document, tree, viewport=lambda: Rect(0.0, 0.0, 420.0, 320.0), request_render=lambda: None,
            )
            assert document.add_root(widget.root.handle)
            document.layout_roots(Rect(0.0, 0.0, 420.0, 320.0))
            widget.context_stable_id = "tree"
            widget.execute_context_action("suppress")
            assert widget.tree_model.node(widget.id_nodes["tree"]).item.text == "[Suppressed] Tree"
            assert widget.tree_model.node(widget.id_nodes["crown"]).item.text == "[Hidden] Crown"
            tree.select_id("crown")
            assert "Tree · B.scene" in inspector.snapshot.suppression.label
            widget.context_stable_id = "crown"
            widget.execute_context_action("suppress")
            assert inspector.snapshot.suppression.own
            widget.context_stable_id = "tree"
            widget.execute_context_action("restore")
            assert inspector.snapshot.suppression.label == "Suppressed · B.scene"
            assert widget.tree_model.node(widget.id_nodes["crown"]).item.text == "[Suppressed] Crown"
            assert s.scene.get_entity("crown") is None
        finally:
            tree.set_snapshot_changed_handler(None)
            tc_ui_document_destroy(document)
