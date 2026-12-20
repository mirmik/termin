"""Plan hierarchy changes on the full authoring graph, before touching the live scene."""

from __future__ import annotations

from termin.geombase import Affine3d, Quat
from termin.scene import GeneralTransform3
from termin.scene.scene_overrides import FieldAddress, TRANSFORM_DEFAULTS

from .editor_commands import TransformEditCommand
from .scene_document_view import DocumentEntity
from .scene_prefab_edits import capture_local_properties, capture_local_structure
from .scene_structure_command import StructureCommand, suppression_action


def _relink(view, layer, before: list[str], after: list[str], *, moved=None, owner=None):
    """Update the moved item and only those explicit links whose predecessor changed."""
    def source_id(name):
        sid = view.document.components[owner, name].get("source_id")
        if not sid:
            raise ValueError(f"Cannot order {owner} / {name} without a stable source_id")
        return sid

    previous = {item: before[i - 1] if i else None for i, item in enumerate(before)}
    for index, item in enumerate(after):
        predecessor = after[index - 1] if index else None
        address = FieldAddress.after(item) if owner is None else FieldAddress.after(owner, item)
        if item != moved:
            if previous[item] == predecessor or not layer.contains(address):
                continue
            if any(issue.address == address for issue in view.document.diagnostics):
                raise ValueError(f"Unresolved placement for {item}")
        elif len(after) == 1:
            layer = layer.reset(address)
            continue
        if owner is None:
            layer = layer.set(address, predecessor)
        else:
            anchor = source_id(predecessor) if predecessor else None
            layer = layer.set(address, anchor, source_id=source_id(item))
    return layer


def _insert(view, layer, items, item, index, *, owner=None):
    ordered = [key for key in items if key != item]
    if index is None:
        index = len(ordered)
    if not 0 <= index <= len(ordered):
        raise ValueError(f"Invalid insertion index {index} for {item}")
    ordered.insert(index, item)
    return _relink(view, layer, items, ordered, moved=item, owner=owner)


def _detach(view, removed: set[str]):
    layer = view.layer
    for parent in {view.parents[uid] for uid in removed} - removed:
        siblings = view.siblings(parent)
        layer = _relink(view, layer, siblings, [key for key in siblings if key not in removed])
    return layer


def _component_names(view, uid: str) -> list[str]:
    return [record["type"] for record in view.document.entities[uid]["components"]]


def _world(session, uid):
    chain = []
    while uid is not None:
        chain.append(DocumentEntity(session, uid).pose())
        uid = session.view.parents[uid]
    affine, rotation = Affine3d.identity(), Quat(0, 0, 0, 1)
    for pose in reversed(chain):
        affine = affine @ Affine3d.trs(pose.lin, pose.ang, pose.scale)
        rotation = (rotation * pose.ang).normalized()
    return affine, rotation


def _local_pose(session, uid, parent):
    world, rotation = _world(session, uid)
    parent_world, parent_rotation = _world(session, parent)
    inverse = parent_world.try_inverse()
    if inverse is None:
        raise ValueError(f"Cannot move {uid} under a singular parent")
    pose = GeneralTransform3.try_oriented_pose(inverse @ world, parent_rotation.inverse() * rotation)
    if pose is None:
        raise ValueError(f"Cannot preserve world transform of {uid} without shear")
    return pose


def move_entity_action(session, uid: str, parent: str | None, index: int | None):
    def plan():
        view = session.view
        if uid not in view.parents or (parent is not None and parent not in view.parents):
            raise ValueError("Unknown document entity or parent")
        cursor = parent
        while cursor is not None:
            if cursor == uid:
                raise ValueError(f"Moving {uid} would create a cycle")
            cursor = view.parents[cursor]
        layer = view.layer
        if view.parents[uid] != parent:
            pose = _local_pose(session, uid, parent)
            layer = _detach(view, {uid}).set(FieldAddress(uid, None, "parent"), parent)
            changes = TransformEditCommand.pose_edits(uid, DocumentEntity(session, uid).pose(), pose)
            for address, value in changes.items():
                layer = layer.set(address, value)
            layer, _ = capture_local_properties(session, layer, changes)
        layer = _insert(view, layer, view.siblings(parent), uid, index)
        return capture_local_structure(session, layer, moved=FieldAddress.after(uid))

    name = session.view.document.entities.get(uid, {}).get("name") or uid
    address = FieldAddress.after(uid) if session.view.parents.get(uid) == parent else FieldAddress(uid, None, "parent")
    return StructureCommand(session, address, f"Move {name}", plan)


def reset_placement_action(session, uid: str):
    parent = FieldAddress(uid, None, "parent")
    reset_parent = not session.layer.owns(parent) and session.layer.contains(parent)

    def plan():
        layer = _detach(session.view, {uid}).reset(FieldAddress.after(uid))
        if reset_parent:
            layer = layer.reset(parent)
            for field in TRANSFORM_DEFAULTS:
                layer = layer.reset(FieldAddress(uid, None, field))
        return capture_local_structure(session, layer)

    return StructureCommand(session, parent if reset_parent else FieldAddress.after(uid), "Reset placement", plan)


def move_component_action(session, uid: str, component: str, index: int):
    def plan():
        view = session.view
        if (uid, component) not in view.document.components or not view.suppression(uid, component).editable:
            raise ValueError(f"Missing or replaced component {uid} / {component}")
        layer = _insert(view, view.layer, _component_names(view, uid), component, index, owner=uid)
        return capture_local_structure(session, layer, moved=FieldAddress.after(uid, component))

    return StructureCommand(session, FieldAddress.after(uid, component), f"Move {component}", plan)


def delete_action(session, uid: str, component: str | None):
    if not session.layer.owns(FieldAddress.after(uid, component)):
        return suppression_action(session, uid, component, True)

    def plan():
        view = session.view
        if component is not None:
            names = _component_names(view, uid)
            layer = _relink(view, view.layer, names, [name for name in names if name != component], owner=uid)
            sid = view.document.components[uid, component]["source_id"]
            return capture_local_structure(
                session, layer.remove_component(uid, component, sid), removed_component=(uid, sid),
            )
        local, inherited = view.branch_ownership(uid)
        removed = set(local)
        layer = _detach(view, removed).remove_entities(removed, suppress=tuple(inherited))
        layer = capture_local_structure(session, layer, removed=removed)
        # Only the owning instance's bindings have been retired. Check every
        # surviving reference, including those in suppressed objects.
        session._resolve(layer).check_removal(removed, session._kind)
        return layer

    name = component or session.view.document.entities[uid].get("name") or uid
    return StructureCommand(session, FieldAddress(uid, component, "suppressed"), f"Delete local {name}", plan)
