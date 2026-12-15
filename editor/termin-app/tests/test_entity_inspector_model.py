import logging
import math

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.entity_inspector_model import (
    EntityInspectorComponentType,
    EntityInspectorController,
)
from termin.editor_core.undo_stack import UndoStack
from termin.geombase import Quat
from termin.inspect import InspectField
from termin.scene import ComponentRegistry, PythonComponent, TcScene, publish_python_component


@pytest.fixture(scope="module", autouse=True)
def player_runtime():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def scene():
    value = TcScene.create("entity-inspector-model-test")
    yield value
    value.destroy()


def test_entity_inspector_properties_components_fields_and_undo(scene):
    entity = scene.create_entity("source")
    child = scene.create_entity("child")
    child.transform.set_parent(entity.transform)
    child.layer = 3
    entity.add_component(PythonComponent())
    stack = UndoStack()

    def set_enabled(component, value):
        component.enabled = bool(value)

    controller = EntityInspectorController(
        undo_handler=stack.push,
        field_collector=lambda _component: {
            "enabled": InspectField(
                path="enabled",
                label="Enabled",
                kind="bool",
                getter=lambda component: component.enabled,
                setter=set_enabled,
            )
        },
        metadata_collector=lambda _component: {},
    )
    controller.set_scene(scene)

    snapshot = controller.set_target(entity)
    assert snapshot.name == "source"
    assert snapshot.uuid == entity.uuid
    assert snapshot.layer == 0
    assert len(snapshot.layer_names) == 64
    assert [component.type_name for component in snapshot.components] == ["PythonComponent"]
    assert snapshot.transform.enabled
    assert snapshot.transform.position == pytest.approx((0.0, 0.0, 0.0))
    assert snapshot.transform.rotation_degrees == pytest.approx((0.0, 0.0, 0.0))
    assert snapshot.transform.scale == pytest.approx((1.0, 1.0, 1.0))

    controller.set_transform(
        (1.0, 2.0, 3.0),
        (10.0, 20.0, 30.0),
        (2.0, 3.0, 4.0),
    )
    snapshot = controller.snapshot
    assert snapshot.transform.position == pytest.approx((1.0, 2.0, 3.0))
    assert snapshot.transform.rotation_degrees == pytest.approx((10.0, 20.0, 30.0))
    assert snapshot.transform.scale == pytest.approx((2.0, 3.0, 4.0))

    controller.set_name("renamed")
    controller.set_layer(5)
    assert entity.name == "renamed"
    assert entity.layer == 5
    controller.apply_layer_to_descendants()
    assert child.layer == 5

    snapshot = controller.select_component(0)
    assert snapshot.selected_component == 0
    assert snapshot.fields.field_row("enabled").value
    controller.fields.apply_value("enabled", False)
    component = entity.tc_components[0]
    assert not component.enabled

    stack.undo()
    assert component.enabled
    stack.undo()
    assert child.layer == 3
    stack.undo()
    assert entity.layer == 0
    stack.undo()
    assert entity.name == "source"
    stack.undo()
    assert tuple(entity.transform.local_pose().lin) == pytest.approx((0.0, 0.0, 0.0))


@pytest.mark.parametrize(
    "rotation_degrees",
    [
        (31.0, 0.0, 0.0),
        (0.0, -27.0, 0.0),
        (0.0, 0.0, 63.0),
        (17.0, 89.5, -31.0),
    ],
)
def test_entity_inspector_round_trips_axis_and_near_gimbal_euler_angles(
    scene,
    rotation_degrees,
):
    entity = scene.create_entity("rotation-probe")
    controller = EntityInspectorController()
    controller.set_target(entity)

    snapshot = controller.set_transform(
        (1.0, 2.0, 3.0),
        rotation_degrees,
        (2.0, 3.0, 4.0),
    )

    assert snapshot.transform.rotation_degrees == pytest.approx(
        rotation_degrees,
        abs=1.0e-8,
    )
    assert snapshot.transform.position == pytest.approx((1.0, 2.0, 3.0))
    assert snapshot.transform.scale == pytest.approx((2.0, 3.0, 4.0))


def test_entity_inspector_reports_degenerate_rotation_without_faking_identity(
    scene,
    caplog,
):
    entity = scene.create_entity("invalid-rotation")
    pose = entity.transform.local_pose()
    pose.ang = Quat(0.0, 0.0, 0.0, 0.0)
    entity.transform.relocate(pose)

    with caplog.at_level(logging.ERROR):
        snapshot = EntityInspectorController().set_target(entity)

    assert all(math.isnan(value) for value in snapshot.transform.rotation_degrees)
    assert "Failed to read transform rotation for entity invalid-rotation" in caplog.text


def test_entity_inspector_clears_fields_for_non_component_or_missing_target(scene):
    entity = scene.create_entity("source")
    controller = EntityInspectorController()
    snapshot = controller.set_target(entity)
    assert snapshot.components == ()
    snapshot = controller.select_component(0)
    assert snapshot.fields.rows == ()
    snapshot = controller.set_target(None)
    assert snapshot.entity is None
    assert snapshot.components == ()


def test_scene_override_snapshot_tracks_immediate_base_pin_reset_and_refresh(scene):
    entity = scene.create_entity("lamp")
    component = entity.add_component(PythonComponent())
    inherited = {
        (None, "transform.position"): [2, 0, 0],
        (None, "transform.rotation"): [0, 0, 0, 1],
        (None, "transform.scale"): [1, 1, 1],
        ("PythonComponent", "enabled"): True,
    }
    local = {(None, "transform.position")}
    commands = []

    def query(uuid, component_type, field):
        key = component_type, field
        if uuid != entity.uuid or key not in inherited:
            return None
        return key in local, inherited[key], "Scenes/City.scene"

    def action(uuid, component_type, field, reset):
        commands.append((uuid, component_type, field, reset))
        key = component_type, field
        if reset:
            local.remove(key)
            if component_type:
                component.enabled = inherited[key]
        else:
            local.add(key)

    def edit(command, merge):
        command.do()
        local.add(("PythonComponent", "enabled"))

    controller = EntityInspectorController(
        undo_handler=edit,
        field_collector=lambda _: {
            "enabled": InspectField(
                path="enabled", label="Enabled", kind="bool",
                getter=lambda target: target.enabled,
                setter=lambda target, value: target.set_field("enabled", value),
            )
        },
        metadata_collector=lambda _: {},
    )
    assert not controller.set_target(entity).overrides
    controller.set_scene_override_handlers(query, action)
    position, rotation, scale = controller.snapshot.overrides
    assert position.local and position.base_value == [2, 0, 0]
    assert position.base_source == "Scenes/City.scene"
    assert not rotation.local and not scale.local
    assert commands == []
    controller.toggle_scene_override(scale)
    assert commands == [(entity.uuid, None, "transform.scale", False)]
    assert controller.snapshot.overrides[2].local
    controller.toggle_scene_override(controller.snapshot.overrides[2])
    assert commands[-1] == (entity.uuid, None, "transform.scale", True)
    assert not controller.snapshot.overrides[2].local
    controller.select_component(0)
    assert not controller.snapshot.overrides[-1].local
    controller.fields.apply_value("enabled", False, merge=True)
    changed = controller.snapshot.overrides[-1]
    assert changed.local and changed.field == "enabled"
    assert not controller.snapshot.fields.field_row("enabled").value
    controller.toggle_scene_override(changed)
    assert commands[-1] == (entity.uuid, "PythonComponent", "enabled", True)
    assert controller.snapshot.fields.field_row("enabled").value
    assert not controller.snapshot.overrides[-1].local

    # Undo by the document owner changes both the live component and its local marker.
    component.enabled = False
    local.add(("PythonComponent", "enabled"))
    refreshed = controller.refresh()
    assert not refreshed.fields.field_row("enabled").value
    assert refreshed.overrides[-1].local
    assert not controller.set_target(scene.create_entity("local")).overrides
    with pytest.raises(ValueError, match="stale"):
        controller.toggle_scene_override(changed)
    assert len(commands) == 3


def test_entity_inspector_edits_flags_with_project_names_and_undo(scene):
    entity = scene.create_entity("flagged")
    stack = UndoStack()
    layers = [""] * 64
    flags = [""] * 64
    layers[3] = "Gameplay"
    flags[7] = "Selected"
    controller = EntityInspectorController(
        undo_handler=stack.push,
        classification_names=lambda: (layers, flags),
    )

    snapshot = controller.set_target(entity)
    assert snapshot.layer_names[3] == "Gameplay"
    assert snapshot.flag_names[7] == "Selected"
    assert snapshot.flags == 0

    snapshot = controller.set_flags((1 << 7) | (1 << 11))
    assert snapshot.flags == (1 << 7) | (1 << 11)
    assert entity.flags == snapshot.flags
    stack.undo()
    assert entity.flags == 0


def test_entity_inspector_component_catalog_add_remove_and_undo(scene):
    class InspectorModelAddProbeComponent(PythonComponent):
        component_category = "Editor/Internal"

    publish_python_component(InspectorModelAddProbeComponent, owner="termin-app-tests")

    type_name = "InspectorModelAddProbeComponent"
    entity = scene.create_entity("source")
    stack = UndoStack()
    component_types = (
        EntityInspectorComponentType(type_name, "Inspector Probe", "Editor/Internal"),
    )
    controller = EntityInspectorController(
        undo_handler=stack.push,
        component_type_collector=lambda: component_types,
    )
    try:
        controller.set_scene(scene)
        controller.set_target(entity)

        available = controller.available_component_types()
        probe = next(item for item in available if item.type_name == type_name)
        assert probe.display_name
        assert probe.category

        snapshot = controller.add_component(type_name)
        assert [component.type_name for component in snapshot.components] == [type_name]
        assert snapshot.selected_component == 0
        assert entity.has_tc_component(type_name)
        source_id = entity.get_tc_component(type_name).source_id
        assert controller.available_component_types() == ()
        with pytest.raises(ValueError, match="already has component"):
            controller.add_component(type_name)
        assert len(stack) == 1
        assert entity.get_tc_component(type_name).source_id == source_id

        snapshot = controller.remove_selected_component()
        assert snapshot.components == ()
        assert snapshot.selected_component == -1
        assert not entity.has_tc_component(type_name)
        assert controller.available_component_types() == component_types

        stack.undo()
        assert entity.get_tc_component(type_name).source_id == source_id
        stack.undo()
        assert not entity.has_tc_component(type_name)
        stack.redo()
        assert entity.get_tc_component(type_name).source_id == source_id
        stack.redo()
        assert not entity.has_tc_component(type_name)
    finally:
        ComponentRegistry.instance().unregister_python(type_name)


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
    snapshot = controller.set_target(scene.get_entity("missing-entity"))
    assert [item.label for item in snapshot.components] == ["[Missing] MissingA", "[Missing] MissingB"]
    assert "UnknownComponent" not in {item.type_name for item in controller.available_component_types()}
    controller.select_component(1)
    assert not controller.fields.targets
    before = snapshot.entity.serialize_hierarchy()
    controller.remove_selected_component()
    assert snapshot.entity.serialize_hierarchy()["components"] == before["components"][:1]
    stack.undo()
    assert snapshot.entity.serialize_hierarchy() == before
    with pytest.raises(ValueError, match="read-only"):
        controller.add_component("UnknownComponent")
    assert len(snapshot.entity.tc_components) == 2
