"""Edit the full authoring graph while only visible objects have native instances."""

import json
from unittest.mock import Mock

import pytest

from termin.editor_core.editor_commands import (
    AddComponentCommand, AddEntityCommand, DeleteEntityCommand, DuplicateEntityCommand,
    RemoveComponentCommand, ReparentEntityCommand,
)
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress

POS = FieldAddress("tree", None, "transform.position")


@pytest.fixture
def city(tmp_path, open_scene_session):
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

    return lambda name: open_scene_session(f"{name}.scene")


@pytest.fixture
def layer(city):
    with city("B") as session:
        yield session


def _controllers(session, stack, dialog=None):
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
    hierarchy = SceneHierarchyController(session.scene, undo_handler=push, dialog_service=dialog,
                                         on_object_selected=inspector.set_target)
    hierarchy.set_document_provider(provider)
    return hierarchy, inspector


def test_move_across_hidden_boundary_and_reset_placement(city):
    with city("B") as (s, stack):
        tree, inspector = _controllers(s, stack)
        lamp = s.scene.get_entity("lamp")
        before = s.scene.get_entity("before")
        tree.drop_entity("lamp", "crown", "before")
        assert len(stack) == 1
        assert lamp.valid() and lamp.parent.uuid == "tree"
        assert lamp.transform.global_position.x == 0
        assert s.layer.local == {"entities": {"lamp": {
            "placement": {"parent": "tree", "after": None},
            "fields": {"transform.position": [-1, 0, 0]},
        }}}
        tree.execute_context_action("suppress", "tree")
        assert not lamp.valid()
        tree.drop_entity("lamp", "tree", "after")
        assert s.view.siblings(None) == ["before", "tree", "lamp"]
        assert s.scene.get_entity("lamp").transform.global_position.x == 0
        assert inspector.snapshot.entity.valid()
        outside = s.layer.local
        tree.drop_entity("lamp", "trunk", "before")
        assert s.scene.get_entity("lamp") is None
        assert s.view.siblings("tree") == ["crown", "lamp", "trunk"]
        assert not s.view.suppression("lamp").own and inspector.snapshot.entity is None
        inside = s.layer.local
        stack.undo()
        assert s.layer.local == outside and s.scene.get_entity("lamp").parent is None
        stack.redo()
        assert s.layer.local == inside and s.scene.get_entity("lamp") is None
        assert before.valid()
        s.save(s.document.path)

    with city("B") as (s, stack):
        assert s.layer.local == inside and s.view.siblings("tree") == ["crown", "lamp", "trunk"]
        tree, inspector = _controllers(s, stack)
        tree.execute_context_action("reset-placement", "lamp")
        assert s.layer.local == {"entities": {"tree": {"suppressed": True}}}
        assert inspector.snapshot.entity.transform.local_position().x == 0
        stack.undo()
        assert s.layer.local == inside and not s.dirty


def test_delete_local_branch_previews_descendants_and_repairs_inherited_anchors(layer):
    s, stack = layer
    dialog = Mock()
    before = s.scene.get_entity("before")
    balcony = s.scene.create_entity("Balcony")
    uid = balcony.uuid
    stack.push(s.wrap(AddEntityCommand(s.scene, balcony)))
    tree = s.scene.get_entity("tree")
    stack.push(s.wrap(ReparentEntityCommand(tree, None, balcony.transform)))
    pot = tree.create_child("Pot")
    pot_id = pot.uuid
    stack.push(s.wrap(AddEntityCommand(s.scene, pot)))
    stack.push(s.move_entity_action("trunk", "tree", 2))
    assert s.view.document.value(FieldAddress.after("trunk")) == pot_id
    for node, suppressed in (("crown", True), ("trunk", False), (pot_id, True)):
        stack.push(s.suppression_action(node, None, suppressed))
    original, depth = s.layer.local, len(stack)
    hierarchy, inspector = _controllers(s, stack, dialog)
    hierarchy.select_id(uid)
    hierarchy.execute_context_action("delete", uid)
    options = dialog.show_choice.call_args.kwargs
    assert options["default"] == "Cancel"
    assert all(name in options["message"] for name in ("Balcony", "Tree", "Crown", "Trunk", "Pot"))
    options["on_result"]("Cancel")
    assert s.layer.local == original and len(stack) == depth
    hierarchy.execute_context_action("delete", uid)
    dialog.show_choice.call_args.kwargs["on_result"]("Delete")
    assert len(stack) == depth + 1 and inspector.snapshot.entity is None
    assert not balcony.valid() and not tree.valid() and before.valid()
    assert s.view.siblings("tree") == ["crown", "trunk"]
    assert s.layer.local == {"entities": {
        "tree": {"suppressed": True}, "crown": {"suppressed": True},
        "trunk": {"suppressed": True, "placement": {"after": "crown"}},
    }}
    assert not s.diagnostics
    assert s.view.parents["tree"] is None
    assert uid not in s.view.parents and pot_id not in s.view.parents
    stack.undo()
    assert s.layer.local == original
    assert s.scene.get_entity("tree").parent.uuid == uid
    assert s.scene.get_entity("trunk").valid() and s.scene.get_entity("crown") is None
    for _ in range(depth):
        stack.undo()
    assert not s.dirty and before.valid()
    for _ in range(depth + 1):
        stack.redo()
    assert before.valid() and s.scene.get_entity("tree") is None


def test_after_chains_splice_around_hidden_and_local_rows(layer):
    s, stack = layer
    local = s.scene.create_entity("Local")
    uid = local.uuid
    stack.push(s.wrap(AddEntityCommand(s.scene, local)))
    tree, _ = _controllers(s, stack)
    tree.execute_context_action("suppress", "tree")
    tree.drop_entity("lamp", "before", "before")
    tree.drop_entity(uid, "lamp", "after")
    tree.drop_entity("tree", uid, "after")
    assert s.view.siblings(None) == ["lamp", uid, "tree", "before"]
    assert s.layer.local["entities"]["tree"]["placement"] == {"after": uid}
    assert [node.uuid for node in s.scene.root_entities] == ["lamp", uid, "before"]
    stack.push(s.wrap(DeleteEntityCommand(s.scene, local)))
    assert s.view.siblings(None) == ["lamp", "tree", "before"]
    assert s.layer.local["entities"]["tree"]["placement"] == {"after": "lamp"}
    assert not s.diagnostics
    stack.undo()
    tree.rebuild()
    tree.drop_entity("before", uid, "before")
    assert s.view.siblings(None) == ["lamp", "before", uid, "tree"]
    tree.drop_entity(uid, "tree", "inside")
    assert s.view.siblings("tree") == ["crown", "trunk", uid]
    assert s.layer.local["added_entities"][0]["parent"] == "tree"
    assert s.scene.get_entity(uid) is None
    assert not s.diagnostics
    tree.execute_context_action("restore", "tree")
    assert s.scene.get_entity(uid).transform.global_position.x == 0
    assert s.view.siblings(None) == ["lamp", "before", "tree"]


def test_reparent_recovers_world_rotation_and_scale_and_rejects_singular_parent(layer):
    s, stack = layer
    stack.push(s.edit_fields({
        FieldAddress("tree", None, "transform.rotation"): [0, 0, 0.6, 0.8],
        FieldAddress("tree", None, "transform.scale"): [2, 2, 2],
        FieldAddress("before", None, "transform.scale"): [0, 1, 1],
    }, "Prepare transforms"))
    lamp = s.scene.get_entity("lamp")
    original = lamp.transform.global_affine().as_matrix()
    stack.push(s.move_entity_action("lamp", "tree"))
    assert lamp.transform.local_scale().x == pytest.approx(0.5)
    assert lamp.transform.local_rotation().z == pytest.approx(-0.6)
    moved = s.layer.local
    for _ in range(3):
        stack.undo()
        assert lamp.transform.global_affine().as_matrix() == original
        stack.redo()
        assert s.layer.local == moved
        for row, expected in zip(lamp.transform.global_affine().as_matrix(), original, strict=True):
            assert row == pytest.approx(expected)
    with pytest.raises(ValueError, match="singular"):
        stack.push(s.move_entity_action("lamp", "before"))
    assert s.layer.local == moved and lamp.parent.uuid == "tree" and len(stack) == 2


def test_rejected_hierarchy_edits_leave_history_layer_and_projection_intact(layer):
    s, stack = layer
    lamp = s.scene.get_entity("lamp")
    stack.push(s.edit_fields({
        FieldAddress("tree", None, "transform.scale"): [2, 3, 1],
        FieldAddress("lamp", None, "transform.rotation"): [0, 0, 0.6, 0.8],
    }, "Prepare shear"))
    stack.push(s.wrap(RemoveComponentCommand(lamp, "LightComponent")))
    assert s.view.suppression("lamp", "LightComponent").own
    stack.push(s.suppression_action("tree", None, True))
    stack.undo()
    original, live = s.layer.local, s.scene.serialize()
    for command, reason in [
        (s.move_entity_action("tree", "trunk"), "cycle"),
        (s.move_entity_action("lamp", "tree"), "shear"),
        (AddComponentCommand(lamp, "LightComponent"), "duplicate component"),
        (RemoveComponentCommand(lamp, "MeshComponent"), "missing required component"),
    ]:
        with pytest.raises(ValueError, match=reason):
            stack.push(s.wrap(command))
        assert s.layer.local == original and s.scene.serialize() == live
        assert len(stack) == 2 and stack.can_redo
    lamp.name = "External"
    with pytest.raises(ValueError, match="Unrecorded"):
        stack.push(s.suppression_action("tree", None, True))
    assert lamp.name == "External" and s.layer.local == original and len(stack) == 2
    lamp.name = "Lamp"
    stack.redo()
    assert s.scene.get_entity("tree") is None


def test_commands_cannot_capture_existing_objects_or_edit_another_document(city):
    with city("B") as (s, stack), city("C") as (other, _):
        lamp = s.scene.get_entity("lamp")
        foreign = other.scene.get_entity("tree")
        first, second = s.scene.serialize(), other.scene.serialize()
        for command in (
            AddEntityCommand(s.scene, lamp), DeleteEntityCommand(other.scene, foreign),
            AddComponentCommand(foreign, "LightComponent"), ReparentEntityCommand(lamp, None, foreign.transform),
            other.move_entity_action("tree", "lamp"),
        ):
            with pytest.raises(ValueError, match="another document|existing entity"):
                stack.push(s.wrap(command))
            assert s.scene.serialize() == first and other.scene.serialize() == second
            assert not stack.can_undo and not s.dirty and not other.dirty


def test_restoring_inherited_objects_reveals_hidden_edits_but_not_suppressed_children(city):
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
        tree, inspector = _controllers(s, stack)
        tree.select_id("tree")
        assert inspector.snapshot.transform.enabled
        assert inspector.snapshot.suppression.source == "B.scene" and not inspector.snapshot.suppression.local
        original = s.scene.serialize()
        for x in (2.5, 3):
            inspector.set_transform((x, 0, 0), (0, 0, 0), (1, 1, 1))
        assert len(stack) == 1
        assert s.layer.local == {"entities": {"tree": {"fields": {POS.field: [3, 0, 0]}}}}
        stack.undo()
        assert inspector.refresh().transform.position == (2, 0, 0)
        stack.redo()
        assert inspector.refresh().transform.position == (3, 0, 0)
        stack.push(s.field_action("tree", None, POS.field, reset=True))
        assert s.view.document.value(POS) == [2, 0, 0]
        stack.undo()
        tree.execute_context_action("suppress", "crown")

        tree.select_id("lamp")
        inspector.select_component(0)
        assert inspector.snapshot.components[0].suppression.source == "B.scene"
        assert "LightComponent" not in [item.type_name for item in inspector.available_component_types()]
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
        restored = inspector.snapshot.entity
        assert not restored.enabled and restored.transform.local_pose().lin.x == 3
        assert s.scene.get_entity("trunk").parent.uuid == "tree"
        assert s.scene.get_entity("crown") is None
        stack.undo()
        tree.rebuild()
        assert inspector.snapshot.entity is None and inspector.snapshot.uuid == "tree"
        stack.redo()
        tree.select_id("lamp")
        inspector.select_component(0)
        inspector.suppress_selected_component(False)
        assert inspector.snapshot.components[0].suppression.label == "Restored · D.scene"
        light = s.scene.get_entity("lamp").get_tc_component("LightComponent")
        assert light.require_field("intensity") == 5.5 and light.source_id == "light"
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


def test_component_under_suppressed_owner_keeps_its_own_state(layer):
    s, stack = layer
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


def test_undo_duplicate_after_its_parent_was_restored(layer):
    s, stack = layer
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


def test_native_tree_distinguishes_own_and_ancestor_suppression(layer, text_document, request_ui_render):
    from termin.editor_native.scene_tree import build_native_scene_tree
    from termin.gui_native import Rect

    s, stack = layer
    tree, inspector = _controllers(s, stack)
    bounds = Rect(0, 0, 420, 320)
    widget = build_native_scene_tree(text_document, tree, viewport=lambda: bounds, request_render=request_ui_render)
    assert text_document.add_root(widget.root.handle)
    text_document.layout_roots(bounds)

    def label(uid):
        return widget.tree_model.node(widget.id_nodes[uid]).item.text

    tree.select_id("tree")
    widget.delete_node(widget.id_nodes["tree"])
    assert inspector.snapshot.uuid == "tree" and inspector.snapshot.entity is None
    assert inspector.snapshot.suppression.label == "Suppressed · B.scene"
    assert [row.stable_id for row in tree.snapshot().nodes] == ["before", "tree", "crown", "trunk", "lamp"]
    assert {it.stable_id for it in tree.context_actions("tree")} == {"restore", "reset-suppression", "create-root"}
    assert label("tree") == "[Suppressed] Tree"
    assert label("crown") == "[Hidden] Crown"

    tree.select_id("crown")
    assert tree.snapshot().expanded_ids == {"tree"}
    assert inspector.snapshot.suppression.label == "Hidden by Tree · B.scene"
    assert not inspector.snapshot.suppression.own
    widget.delete_node(widget.id_nodes["crown"])
    assert inspector.snapshot.suppression.own
    widget.context_stable_id = "tree"
    widget.execute_context_action("restore")
    assert inspector.snapshot.suppression.label == "Suppressed · B.scene"
    assert label("crown") == "[Suppressed] Crown"
    assert s.scene.get_entity("crown") is None
    widget.execute_context_action("reset-suppression")
    assert s.layer.local == {"entities": {"crown": {"suppressed": True}}}
