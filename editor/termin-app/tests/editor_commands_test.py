import math
from dataclasses import dataclass
from itertools import pairwise

import numpy as np
import pytest

from termin.editor_core.editor_commands import (
    AddComponentCommand,
    AddEntityCommand,
    DeleteEntityCommand,
    DuplicateEntityCommand,
    EntityPropertyEditCommand,
    RenameEntityCommand,
    ReparentEntityCommand,
    RecursiveLayerChangeCommand,
    ScenePropertyEditCommand,
    SkyboxTypeEditCommand,
    TransformEditCommand,
    ComponentFieldEditCommand,
    RemoveComponentCommand,
)
from termin.editor_core.undo_stack import UndoStack
from termin.editor_core.inspector_fields_model import collect_inspect_fields
from termin.editor_core.entity_inspector_model import EntityInspectorController
from termin.geombase import GeneralPose3, Quat, SrgbColor, Vec3
from termin.inspect import InspectField
from termin.scene import Entity, PythonComponent, TcScene, publish_python_component
from termin.bootstrap import bootstrap_player, shutdown_player
from termin.render import scene_render_state
from termin.prefab import (
    PrefabAsset,
    PrefabDocument,
    PrefabInstanceState,
    PrefabStructuralOverrideKind,
)


class EditorPrefabProbe(PythonComponent):
    inspect_fields = {"weight": InspectField(path="weight", label="Weight", kind="float")}

    def __init__(self):
        super().__init__()
        self.weight = 1.0


class DuplicateEntityRefComponent(PythonComponent):
    inspect_fields = {"target": InspectField(path="target", label="Target", kind="entity")}

    def __init__(self):
        super().__init__()
        self.target = None


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    try:
        publish_python_component(EditorPrefabProbe, owner="termin-app-tests")
        publish_python_component(DuplicateEntityRefComponent, owner="termin-app-tests")
        yield
    finally:
        shutdown_player()


@pytest.fixture
def scene():
    scene = TcScene.create("editor-command-test")
    yield scene
    scene.destroy()


@pytest.fixture
def stack():
    return UndoStack()


@pytest.fixture
def subtree(scene):
    root = scene.create_entity("root")
    child = root.create_child("child")
    return root, child, child.create_child("grandchild")


def _pose(position=(0, 0, 0), *, angle=0, scale=(1, 1, 1)):
    rotation = Quat(0.0, 0.0, math.sin(angle / 2), math.cos(angle / 2))
    return GeneralPose3(lin=Vec3(*position), ang=rotation, scale=Vec3(*scale))


def _assert_pose(entity, expected):
    actual = entity.transform.local_pose()
    assert tuple(actual.lin) == pytest.approx(tuple(expected.lin), abs=1e-9)
    assert tuple(actual.ang) == pytest.approx(tuple(expected.ang), abs=1e-9)
    assert tuple(actual.scale) == pytest.approx(tuple(expected.scale), abs=1e-9)


def test_commands_resolve_restored_entity_and_parent_by_uuid(scene, stack):
    parent = scene.create_entity("parent")
    child = parent.create_child("child")
    uid = parent.uuid
    original = parent.transform.local_pose()
    moved = _pose((1, 2, 3))

    stack.push(TransformEditCommand(parent.transform, original, moved))
    stack.push(RenameEntityCommand(parent, "parent", "renamed"))
    stack.push(ReparentEntityCommand(child, parent.transform, None))
    stack.push(DeleteEntityCommand(scene, parent))
    assert scene.get_entity(uid) is None

    stack.undo()
    restored = scene.get_entity(uid)
    assert restored.name == "renamed"
    _assert_pose(restored, moved)
    stack.undo()
    assert child.parent == restored
    stack.undo()
    assert restored.name == "parent"
    stack.undo()
    _assert_pose(restored, original)


def _restored_subtrees(scene, command, *descendants):
    parent = command.entity.parent
    ids = [node.uuid for node in (command.entity, *descendants)]
    neighbor = parent.create_child("next") if parent else scene.create_entity("next")
    before = scene.serialize()
    stack = UndoStack()
    stack.push(command)
    if isinstance(command, AddEntityCommand):
        stack.undo()
        restore, remove = stack.redo, stack.undo
    else:
        restore, remove = stack.undo, stack.redo

    for cycle in range(3):
        if cycle:
            remove()
        assert command.entity is None
        for uid in ids:
            assert scene.get_entity(uid) is None
        assert list(scene.root_entities) == [parent or neighbor]
        if parent:
            assert list(parent.children()) == [neighbor]

        restore()
        assert scene.serialize() == before
        nodes = [scene.get_entity(uid) for uid in ids]
        assert command.entity.uuid == ids[0]
        assert nodes[0].parent == parent
        for owner, child in pairwise(nodes):
            assert child.parent == owner and list(owner.children()) == [child]
        yield nodes


@pytest.mark.parametrize("command", [AddEntityCommand, DeleteEntityCommand])
def test_entity_snapshot_restores_subtree_in_one_step(scene, subtree, command):
    root, child, leaf = subtree
    if command is AddEntityCommand:
        root.transform.set_parent(scene.create_entity("parent").transform)
    child.transform.set_local_position(Vec3(2, 3, 4))
    leaf.add_component(EditorPrefabProbe())
    leaf.layer = 4

    action = command(scene, root)
    for _, restored, grandchild in _restored_subtrees(scene, action, child, leaf):
        assert tuple(restored.transform.local_pose().lin) == (2, 3, 4)
        assert grandchild.get_tc_component("EditorPrefabProbe") is not None
        assert grandchild.layer == 4


def test_duplicate_entity_command_remaps_subtree_and_python_component_refs(scene, stack, subtree):
    root, child, leaf = subtree
    probe = DuplicateEntityRefComponent()
    probe.target = child
    root.add_component(probe)

    command = DuplicateEntityCommand(scene, root)
    stack.push(command)

    def check_copy():
        copy = command.entity
        (child_transform,) = copy.transform.children
        (leaf_transform,) = child_transform.children
        copied_child, copied_leaf = child_transform.entity, leaf_transform.entity
        nodes = (copy, copied_child, copied_leaf)
        assert [node.name for node in nodes] == ["root_copy", "child", "grandchild"]
        for node in nodes:
            assert scene.get_entity(node.uuid) == node
        assert copied_child.parent == copy
        assert copied_leaf.parent == copied_child
        assert copy.get_python_component("DuplicateEntityRefComponent").target == copied_child
        assert probe.target == child
        return copy.uuid, copied_child.uuid, copied_leaf.uuid

    ids = check_copy()
    assert len({*ids, root.uuid, child.uuid, leaf.uuid}) == 6
    stack.undo()
    for uid in ids:
        assert scene.get_entity(uid) is None
    stack.redo()
    assert check_copy() == ids


def test_reparent_command_restores_persistent_sibling_order(scene, stack):
    scene.create_entity("first")
    scene.create_entity("second")
    third = scene.create_entity("third")
    stack.push(ReparentEntityCommand(third, None, None, new_sibling_index=0))
    assert [e.name for e in scene.root_entities] == ["third", "first", "second"]
    stack.undo()
    assert [e.name for e in scene.root_entities] == ["first", "second", "third"]


def _world_affine(entity):
    world = entity.transform.global_affine()
    columns = world.basis.x, world.basis.y, world.basis.z, world.translation
    return np.array([tuple(v) for v in columns])


def _check_exact_reparent(stack, child, parent, cycles=1):
    old_parent = child.parent
    local = child.transform.local_pose()
    world = pytest.approx(_world_affine(child), abs=5e-10)
    stack.push(ReparentEntityCommand(child, child.transform.parent, parent.transform))
    assert child.parent == parent
    assert _world_affine(child) == world

    for _ in range(cycles):
        stack.undo()
        assert child.parent == old_parent
        _assert_pose(child, local)
        assert _world_affine(child) == world
        stack.redo()
        assert child.parent == parent
        assert _world_affine(child) == world


@pytest.mark.parametrize(("parent_pose", "child_pose"), [
    pytest.param(_pose((3, -1, 2), angle=0.35, scale=(2, 2, 2)),
                 _pose((7, 4, -3), angle=-0.2), id="uniform"),
    pytest.param(_pose(scale=(2, 3, 4)), _pose((5, -2, 1)), id="axis-scaled"),
])
def test_reparent_preserves_exact_world_affine_without_undo_drift(
    scene, stack, parent_pose, child_pose,
):
    parent = scene.create_entity("parent")
    parent.transform.set_local_pose(parent_pose)
    child = scene.create_entity("child")
    child.transform.set_local_pose(child_pose)
    _check_exact_reparent(stack, child, parent, cycles=10)


def test_affine_reparent_rejects_only_moves_requiring_local_shear(scene, stack):
    axis_parent = scene.create_entity("axis-parent")
    axis_parent.transform.set_local_scale(Vec3(2, 3, 4))
    left = axis_parent.create_child("left")
    right = axis_parent.create_child("right")
    left.transform.set_local_pose(_pose((1, 0, 0), angle=0.5))
    right.transform.set_local_pose(_pose((-3, 2, 0), angle=0.5))
    right.create_child("sibling")
    child = left.create_child("child")
    child.transform.set_local_position(Vec3(2, 1, 0))
    _check_exact_reparent(stack, child, right)

    local = child.transform.local_pose()
    world = _world_affine(child)
    index = child.sibling_index
    with pytest.raises(RuntimeError):
        stack.push(ReparentEntityCommand(child, right.transform, None))
    assert len(stack) == 1
    assert child.parent == right
    assert child.sibling_index == index
    _assert_pose(child, local)
    assert _world_affine(child) == pytest.approx(world, abs=5e-10)


def test_entity_property_edits_are_independent(scene, stack):
    entity = scene.create_entity("entity")
    stack.push(EntityPropertyEditCommand(entity, "name", "entity", "renamed"))
    stack.push(EntityPropertyEditCommand(entity, "layer", 0, 3))
    stack.push(EntityPropertyEditCommand(entity, "visible", True, False))
    assert (entity.name, entity.layer, entity.visible) == ("renamed", 3, False)
    stack.undo()
    assert (entity.name, entity.layer, entity.visible) == ("renamed", 3, True)
    stack.undo()
    assert (entity.name, entity.layer) == ("renamed", 0)
    stack.undo()
    assert entity.name == "entity"
    stack.redo()
    assert entity.name == "renamed"


def test_recursive_layer_command_restores_descendant_layers(subtree, stack):
    root, child, leaf = subtree
    child.layer = 2
    leaf.layer = 4
    stack.push(RecursiveLayerChangeCommand([(child, 2), (leaf, 4)], 7))
    assert (root.layer, child.layer, leaf.layer) == (0, 7, 7)
    stack.undo()
    assert (root.layer, child.layer, leaf.layer) == (0, 2, 4)


def test_render_state_undo_merges_only_edits_to_the_same_property(scene, stack):
    state = scene_render_state(scene)
    color = state.background_srgb_color
    intensity = state.ambient_intensity
    skybox = state.skybox_type
    new_color = SrgbColor(0.2, 0.3, 0.4, 1.0)
    new_type = "solid" if skybox != "solid" else "gradient"

    stack.push(ScenePropertyEditCommand(scene, "background_color", color, new_color))
    stack.push(ScenePropertyEditCommand(scene, "ambient_intensity", intensity, 0.5), merge=True)
    stack.push(ScenePropertyEditCommand(scene, "ambient_intensity", 0.5, 0.75), merge=True)
    stack.push(SkyboxTypeEditCommand(scene, skybox, new_type))
    assert len(stack) == 3
    assert state.skybox_type == new_type
    stack.undo()
    assert state.skybox_type == skybox
    assert state.ambient_intensity == pytest.approx(0.75)
    stack.undo()
    assert state.ambient_intensity == pytest.approx(intensity)
    np.testing.assert_allclose(tuple(state.background_srgb_color), tuple(new_color))
    stack.undo()
    np.testing.assert_allclose(tuple(state.background_srgb_color), tuple(color))


def test_component_history_does_not_replace_an_existing_component(scene, stack):
    entity = scene.create_entity("target")
    name = "EditorPrefabProbe"
    stack.push(AddComponentCommand(entity, name))
    original_id = entity.get_tc_component(name).source_id

    def check_conflict_and_retry(restore):
        replacement = entity.add_component_by_name(name)
        replacement_id = replacement.source_id
        history = (len(stack), stack.can_redo)
        with pytest.raises(ValueError, match="already has component"):
            restore()
        assert (len(stack), stack.can_redo) == history
        assert entity.get_tc_component(name).source_id == replacement_id
        entity.remove_component_ref(replacement)
        restore()
        assert entity.get_tc_component(name).source_id == original_id

    stack.undo()
    check_conflict_and_retry(stack.redo)
    stack.push(RemoveComponentCommand(entity, name))
    check_conflict_and_retry(stack.undo)


@dataclass
class _Prefab:
    asset: PrefabAsset
    instance: Entity
    source_child: Entity
    component_id: str

    @property
    def state(self):
        return self.instance.get_component(PrefabInstanceState)

    @property
    def child(self):
        return self.state.entity_for_source(self.source_child.uuid)

    def refresh(self):
        assert self.asset.apply_to_instance(self.instance).ok

    def check_mapping(self, root, overrides):
        state = root.get_component(PrefabInstanceState)
        assert state.mapping_valid
        child = state.entity_for_source(self.source_child.uuid)
        assert state.component_owner_for_source(self.component_id) == child
        assert state.property_override_count == overrides
        return child

    def reload_child(self, target, overrides):
        assert target.load_from_data(self.instance.scene.serialize()) > 0
        restored = target.get_entity(self.instance.uuid)
        self.check_mapping(restored, overrides)
        assert self.asset.apply_to_instance(restored).ok
        return self.check_mapping(restored, overrides)


@pytest.fixture
def prefab(scene):
    source = TcScene.create("prefab-source")
    try:
        root = source.create_entity("PrefabRoot")
        child = root.create_child("SourceChild")
        probe = EditorPrefabProbe()
        child.add_component(probe)
        asset = PrefabAsset.from_entity(root, name="EditorCommandPrefab")
        yield _Prefab(asset, asset.instantiate(scene=scene), child, probe.source_id)
    finally:
        source.destroy()


@pytest.fixture
def target():
    target = TcScene.create("prefab-restored")
    yield target
    target.destroy()


def _check_pose_history(prefab, stack, before, after):
    def check(expected, overrides):
        assert prefab.state.property_override_count == overrides
        _assert_pose(prefab.child, expected)
        prefab.refresh()
        _assert_pose(prefab.child, expected)

    check(*after)
    stack.undo()
    check(*before)
    stack.redo()
    check(*after)


def test_prefab_move_inherits_rotation_and_scale_across_refresh_and_undo(prefab, stack):
    transform = prefab.child.transform
    position = (4, 5, 6)
    stack.push(TransformEditCommand(transform, transform.local_pose(), _pose(position)))
    assert prefab.state.property_override_count == 1

    updated = _pose(angle=0.7, scale=(2, 3, 4))
    prefab.source_child.transform.relocate(updated)
    asset = prefab.asset
    document = PrefabDocument.capture(asset.uuid, prefab.source_child.parent)
    asset.update_from(PrefabAsset(data=document.data, name=asset.name, uuid=asset.uuid))
    prefab.refresh()

    moved = updated.copy()
    moved.lin = Vec3(*position)
    _check_pose_history(prefab, stack, before=(updated, 0), after=(moved, 1))


def test_prefab_merged_transform_preserves_prior_scale_override(prefab, stack):
    transform = prefab.child.transform
    scale = (2, 3, 4)
    scaled = _pose(scale=scale)
    rotated = _pose(angle=0.7, scale=scale)
    moved = _pose((4, 5, 6), angle=0.7, scale=scale)
    final = _pose((4, 5, 6), angle=1.2, scale=scale)

    stack.push(TransformEditCommand(transform, transform.local_pose(), scaled))
    assert prefab.state.property_override_count == 1
    stack.push(TransformEditCommand(transform, scaled, rotated))
    assert prefab.state.property_override_count == 2
    stack.push(TransformEditCommand(transform, rotated, moved), merge=True)
    stack.push(TransformEditCommand(transform, moved, final), merge=True)
    _check_pose_history(prefab, stack, before=(scaled, 1), after=(final, 3))


def test_prefab_transform_override_roundtrips_pose_refresh_and_undo(prefab, stack, target):
    transform = prefab.child.transform
    original = transform.local_pose()
    edited = _pose((2.5, -3, 4.25), angle=0.73, scale=(1.2, 2.3, 0.7))
    stack.push(TransformEditCommand(transform, original, edited))
    _check_pose_history(prefab, stack, before=(original, 0), after=(edited, 3))
    _assert_pose(prefab.reload_child(target, 3), edited)


def test_prefab_property_commands_capture_and_restore_override_metadata(
    scene, prefab, stack, target,
):
    child = prefab.child
    component = child.get_tc_component("EditorPrefabProbe")
    field = collect_inspect_fields(component)["weight"]
    stack.push(EntityPropertyEditCommand(child, "name", child.name, "Customized"))
    stack.push(ComponentFieldEditCommand(component, field, 1.0, 4.5))

    assert prefab.state.property_override_count == 2
    prefab.refresh()
    assert child.name == "Customized"
    assert component.get_field("weight") == 4.5
    stack.undo()
    assert prefab.state.property_override_count == 1
    assert component.get_field("weight") == 1.0
    stack.undo()
    assert prefab.state.property_override_count == 0
    assert child.name == "SourceChild"
    stack.redo()
    stack.redo()
    assert prefab.state.property_override_count == 2

    inspector = EntityInspectorController()
    inspector.set_scene(scene)
    status = inspector.set_target(child).prefab_status
    assert prefab.asset.uuid in status
    assert "2 property" in status
    assert "valid" in status

    restored = prefab.reload_child(target, 2)
    assert restored.name == "Customized"
    assert restored.get_tc_component("EditorPrefabProbe").get_field("weight") == 4.5


def test_deserialize_with_children_restores_prefab_mapping_and_inspect_fields(prefab, target):
    child = prefab.child
    child.get_python_component("EditorPrefabProbe").weight = 7.5
    EntityPropertyEditCommand(child, "name", child.name, "Customized").do()
    root = Entity.deserialize_with_children(prefab.instance.serialize_hierarchy(), scene=target)
    restored = prefab.check_mapping(root, 1)
    assert restored.uuid == child.uuid
    assert restored.get_python_component("EditorPrefabProbe").weight == 7.5
    assert prefab.asset.apply_to_instance(root).ok
    assert prefab.check_mapping(root, 1).name == "Customized"


@pytest.mark.parametrize("command", [DeleteEntityCommand, AddEntityCommand])
def test_prefab_root_snapshot_restore_preserves_mapping_and_overrides(
    scene, prefab, command, target,
):
    parent = scene.create_entity("LocalParent")
    prefab.instance.transform.set_parent(parent.transform)
    child = prefab.child
    EntityPropertyEditCommand(child, "name", child.name, "Customized").do()

    action = command(scene, prefab.instance)
    for root, restored in _restored_subtrees(scene, action, child):
        prefab.instance = root
        assert prefab.check_mapping(root, 1) == restored
        prefab.refresh()
        assert prefab.child.name == "Customized"
    assert prefab.reload_child(target, 1).name == "Customized"


def test_prefab_delete_undo_rebinds_mapping_and_refreshes(scene, prefab, stack):
    state = prefab.state
    kind = PrefabStructuralOverrideKind.SUPPRESS_ENTITY
    source_id = prefab.source_child.uuid
    uid = prefab.child.uuid
    stack.push(DeleteEntityCommand(scene, prefab.child))
    assert not prefab.child.valid()
    assert state.get_structural_override(kind, source_id) is not None
    prefab.refresh()
    assert scene.get_entity(uid) is None

    stack.undo()
    restored = prefab.child
    assert restored.valid()
    assert restored.uuid == uid
    assert state.get_structural_override(kind, source_id) is None
    prefab.refresh()
    assert prefab.child == restored


def test_prefab_reparent_to_local_entity_records_placement_with_undo(prefab, stack):
    child = prefab.child
    local = prefab.instance.create_child("LocalParent")
    kind = PrefabStructuralOverrideKind.PLACE_ENTITY
    source_id = prefab.source_child.uuid
    stack.push(ReparentEntityCommand(child, prefab.instance.transform, local.transform))
    assert child.parent == local
    assert prefab.state.get_structural_override(kind, source_id) is not None
    prefab.refresh()
    assert child.parent == local

    stack.undo()
    assert child.parent == prefab.instance
    assert prefab.state.get_structural_override(kind, source_id) is None
    prefab.refresh()
    assert child.parent == prefab.instance


def test_prefab_component_remove_undo_rebinds_mapping_after_refresh(prefab, stack):
    state = prefab.state
    child = prefab.child
    kind = PrefabStructuralOverrideKind.SUPPRESS_COMPONENT
    stack.push(RemoveComponentCommand(child, "EditorPrefabProbe"))
    assert child.get_tc_component("EditorPrefabProbe") is None
    assert state.get_structural_override(kind, prefab.component_id) is not None
    prefab.refresh()

    stack.undo()
    restored = child.get_tc_component("EditorPrefabProbe")
    assert restored.source_id == prefab.component_id
    assert state.source_for_component(child, restored.source_id) == prefab.component_id
    assert state.get_structural_override(kind, prefab.component_id) is None
    prefab.refresh()
