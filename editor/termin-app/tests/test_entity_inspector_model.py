import logging
import math

import pytest

from termin.editor_core.entity_inspector_model import EntityInspectorController
from termin.editor_core.undo_stack import UndoStack
from termin.geombase import Quat


def test_entity_edits_and_layer_propagation_undo_independently(scene):
    entity = scene.create_entity("source")
    child = scene.create_entity("child")
    child.transform.set_parent(entity.transform)
    child.layer = 3
    stack = UndoStack()
    controller = EntityInspectorController(undo_handler=stack.push)
    initial = controller.set_target(entity)
    assert len(initial.layer_names) == 64
    assert initial.layer == initial.flags == 0

    controller.set_name("renamed")
    flags = (1 << 7) | (1 << 11)
    assert controller.set_flags(flags).flags == entity.flags == flags
    controller.set_layer(5)
    assert (entity.name, entity.layer, child.layer) == ("renamed", 5, 3)
    controller.apply_layer_to_descendants()
    assert child.layer == 5

    stack.undo()
    assert (entity.layer, child.layer) == (5, 3)
    stack.undo()
    assert entity.layer == 0
    stack.undo()
    assert entity.flags == 0
    stack.undo()
    assert entity.name == "source"


@pytest.mark.parametrize(
    "angles",
    [(31, 0, 0), (0, -27, 0), (0, 0, 63), (10, 20, 30), (17, 89.5, -31)],
    ids=["x", "y", "z", "combined", "near-gimbal-lock"],
)
def test_entity_inspector_round_trips_transform(scene, angles):
    controller = EntityInspectorController()
    controller.set_target(scene.create_entity("rotation-probe"))
    transform = controller.set_transform((1, 2, 3), angles, (2, 3, 4)).transform
    assert transform.enabled
    assert transform.rotation_degrees == pytest.approx(angles, abs=1.0e-8)
    assert transform.position == pytest.approx((1, 2, 3))
    assert transform.scale == pytest.approx((2, 3, 4))


def test_entity_inspector_reports_degenerate_rotation_without_faking_identity(scene, caplog):
    entity = scene.create_entity("invalid-rotation")
    pose = entity.transform.local_pose()
    pose.ang = Quat(0.0, 0.0, 0.0, 0.0)
    entity.transform.relocate(pose)

    with caplog.at_level(logging.ERROR):
        snapshot = EntityInspectorController().set_target(entity)

    assert all(math.isnan(value) for value in snapshot.transform.rotation_degrees)
    assert "Failed to read transform rotation for entity invalid-rotation" in caplog.text


def test_component_catalog_follows_selection_and_preserves_identity_on_undo(scene):
    entity = scene.create_entity("source")
    stack = UndoStack()
    controller = EntityInspectorController(undo_handler=stack.push)
    controller.set_target(entity)
    name = "InputComponent"
    item = next(item for item in controller.available_component_types() if item.type_name == name)
    assert item.display_name and item.category

    added = controller.add_component(name)
    assert added.selected_component == 0
    assert added.fields.rows
    source_id = entity.get_tc_component(name).source_id
    assert source_id
    assert item not in controller.available_component_types()
    with pytest.raises(ValueError, match="already has component"):
        controller.add_component(name)
    assert len(stack) == 1
    assert entity.get_tc_component(name).source_id == source_id

    removed = controller.remove_selected_component()
    assert removed.selected_component == -1
    assert not removed.components and not removed.fields.rows
    assert not entity.has_tc_component(name)
    assert item in controller.available_component_types()
    for step in (stack.undo, stack.redo):
        step()
        assert entity.get_tc_component(name).source_id == source_id
        step()
        assert not entity.has_tc_component(name)


def test_missing_components_can_be_removed_and_restored_by_original_type(scene):
    scene.load_from_data({
        "entities": [{
            "name": "missing",
            "uuid": "missing-entity",
            "components": [
                {"type": "MissingA", "source_id": "a", "data": {}},
                {"type": "MissingB", "source_id": "b", "data": {"weight": 42}},
            ],
        }],
    })
    stack = UndoStack()
    controller = EntityInspectorController(undo_handler=stack.push)
    entity = scene.get_entity("missing-entity")
    snapshot = controller.set_target(entity)
    assert [item.label for item in snapshot.components] == ["[Missing] MissingA", "[Missing] MissingB"]
    assert "UnknownComponent" not in {item.type_name for item in controller.available_component_types()}
    controller.select_component(1)
    assert not controller.fields.targets
    before = entity.serialize_hierarchy()
    controller.remove_selected_component()
    assert entity.serialize_hierarchy()["components"] == before["components"][:1]
    stack.undo()
    assert entity.serialize_hierarchy() == before
    with pytest.raises(ValueError, match="read-only"):
        controller.add_component("UnknownComponent")
    assert len(entity.tc_components) == 2
