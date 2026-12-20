"""Publish a change to one branch or component, preserving unrelated native handles."""

from __future__ import annotations

from collections.abc import Callable
from copy import deepcopy
from dataclasses import dataclass

from termin.base import log
from termin.geombase import GeneralPose3, Quat, Vec3
from termin.scene import Entity
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides, TRANSFORM_DEFAULTS
from termin.scene.scene_prefab_projection import MAPPING_PAIRS, PREFAB_STATE, prefab_states

from .editor_commands import _component_by_source_type, _remove_entity_tree
from .scene_projection import authoring_snapshot
from .undo_stack import UndoCommand


@dataclass(frozen=True)
class _Slot:
    parent: str | None
    index: int
    record: dict


def _find(data: dict, address: FieldAddress, *, remove=False) -> _Slot | None:
    def visit(owner, key, parent):
        nodes = owner.get(key, [])
        for index, node in enumerate(nodes):
            uid = node["uuid"]
            if uid != address.entity:
                child = visit(node, "children", uid)
                if child is not None:
                    return child
                continue
            if address.component is not None:
                for offset, component in enumerate(node.get("components", [])):
                    if component["type"] == address.component:
                        if remove:
                            node["components"].pop(offset)
                        return _Slot(uid, offset, component)
                return None
            if remove:
                nodes.pop(index)
                if not nodes and key == "children":
                    del owner[key]
            return _Slot(parent, index, node)
        return None

    return visit(data, "entities", None)


def _remove(scene, address: FieldAddress) -> None:
    entity = scene.get_entity(address.entity)
    if entity is None:
        return
    if address.component is None:
        _remove_entity_tree(scene, entity)
    else:
        ref = _component_by_source_type(entity, address.component)
        if ref is not None:
            entity.remove_component_ref(ref)


def _restore(scene, address: FieldAddress, slot: _Slot) -> None:
    record = deepcopy(slot.record)
    parent = scene.get_entity(slot.parent) if slot.parent is not None else None
    if slot.parent is not None and parent is None:
        raise ValueError(f"Missing projection parent {slot.parent}")
    if address.component is None:
        entity = Entity.deserialize_hierarchy(record, scene, parent)
        if entity is None or not entity.valid() or entity.uuid != address.entity:
            raise ValueError(f"Cannot restore entity {address.entity}")
        entity.sibling_index = slot.index
    else:
        Entity.deserialize_components(parent, {"components": [record]}, scene=scene)
        ref = _component_by_source_type(parent, address.component)
        if ref is None or ref.source_id != record["source_id"]:
            raise ValueError(f"Cannot restore component {address.component}")
        parent.set_component_index(ref, slot.index)


def _move(scene, address: FieldAddress, slot: _Slot) -> None:
    entity = scene.get_entity(address.entity)
    if address.component is not None:
        ref = _component_by_source_type(entity, address.component)
        if ref is None or ref.source_id != slot.record["source_id"]:
            raise ValueError(f"Missing or replaced component {address}")
        entity.set_component_index(ref, slot.index)
        return
    parent = scene.get_entity(slot.parent) if slot.parent is not None else None
    if slot.parent is not None and parent is None:
        raise ValueError(f"Missing projection parent {slot.parent}")
    if (entity.parent.uuid if entity.parent else None) != slot.parent:
        entity.transform.set_parent(parent.transform if parent else None)
    entity.sibling_index = slot.index
    if address.field != "parent":
        return
    pose = slot.record.get("pose", {})
    entity.transform.relocate(GeneralPose3(
        lin=Vec3(*pose.get("position", TRANSFORM_DEFAULTS["transform.position"])),
        ang=Quat(*pose.get("rotation", TRANSFORM_DEFAULTS["transform.rotation"])),
        scale=Vec3(*slot.record.get("scale", TRANSFORM_DEFAULTS["transform.scale"])),
    ))


def _siblings(data, address, parent):
    if address.component:
        owner = _find(data, FieldAddress(address.entity, None, ""))
        return owner.record["components"]
    if parent is None:
        return data["entities"]
    return _find(data, FieldAddress(parent, None, "")).record["children"]


_PREFAB_FIELDS = (*[key for pair in MAPPING_PAIRS for key in pair], "property_overrides", "structural_overrides")


def _plan_prefabs(expected: dict, projected: dict) -> list[tuple[str, dict, dict]]:
    """Patch the guard only for planned metadata on surviving instance roots."""
    roots = prefab_states(expected)
    changes = []
    for uid, target in prefab_states(projected).items():
        if uid not in roots:
            continue
        state = roots[uid]
        fields = {
            key: target[key] for key in _PREFAB_FIELDS
            if key in target and target[key] != state.get(key)
        }
        if fields:
            changes.append((uid, {key: state[key] for key in fields}, fields))
            state.update(fields)
    return changes


def _write_prefabs(scene, changes, *, undo=False):
    for uid, before, after in changes:
        root = scene.get_entity(uid)
        ref = root.get_tc_component(PREFAB_STATE) if root is not None else None
        if ref is None:
            raise ValueError(f"Missing prefab state on {uid}")
        # Preserve unedited fields so the guard detects unrelated changes.
        data = ref.serialize_data()
        data.update(before if undo else after)
        ref.deserialize_data(data, scene)


class StructureCommand(UndoCommand):
    """Plan once against the full graph. Undo and redo replay the exact layers."""

    def __init__(self, session, address: FieldAddress | None, text: str, plan: Callable[[], SceneOverrides]):
        super().__init__(text)
        self.session = session
        self.address = address
        self.before = session.layer
        self.after = None
        self._plan = plan

    def _apply(self, layer):
        session = self.session
        session.check_projection()
        # Validate dependencies and references before removing any live target.
        data = session._project_layer(layer)
        if self.address is None:
            # Removing an unapplied record must leave the entire projection intact.
            if data != session._project_layer(session.layer):
                raise ValueError(f"Unexpected live change during {self.text}")
            session.layer = layer
            return
        previous = _find(session._expected.data, self.address)
        desired = _find(data, self.address)
        if previous and desired and self.address.placement_key == "after":
            self._reorder(data, desired.parent)
        else:
            self._transition(previous, desired, data)
        session.layer = layer

    def _reorder(self, data, parent):
        # Rebinding a lost anchor moves all explicit successors with it. Move
        # existing handles in place and verify that no payload changed.
        session = self.session
        expected = deepcopy(session._expected.data)
        items = _siblings(expected, self.address, parent)
        key = "type" if self.address.component else "uuid"
        records = {record[key]: record for record in items}
        original = list(records)
        desired = [r[key] for r in _siblings(data, self.address, parent)]
        if set(desired) != records.keys():
            raise ValueError(f"Unexpected sibling set during {self.text}")
        items[:] = [records[item] for item in desired]
        changes = _plan_prefabs(expected, data)

        def place(order):
            for index, item in enumerate(order):
                if self.address.component:
                    entity = session.scene.get_entity(self.address.entity)
                    entity.set_component_index(_component_by_source_type(entity, item), index)
                else:
                    session.scene.get_entity(item).sibling_index = index

        try:
            if original != desired:
                place(desired)
            _write_prefabs(session.scene, changes)
            if authoring_snapshot(session.scene) != expected:
                raise ValueError(f"Unexpected scene change during {self.text}")
            session._expected = ResolvedSceneDocument(expected, str(session.document.path))
        except Exception:
            log.exception(f"[SceneOverrides] Cannot apply {self.text}")
            if original != desired:
                place(original)
            _write_prefabs(session.scene, changes, undo=True)
            raise

    def _transition(self, previous, desired, data):
        session = self.session
        expected = deepcopy(session._expected.data)
        _find(expected, self.address, remove=True)
        changes = _plan_prefabs(expected, data)
        try:
            if previous is not None and desired is None:
                _remove(session.scene, self.address)
            elif previous is None and desired is not None:
                _restore(session.scene, self.address, desired)
            elif desired is not None and self.address.field != "suppressed":
                _move(session.scene, self.address, desired)
            _write_prefabs(session.scene, changes)
            observed = authoring_snapshot(session.scene)
            # Native restores expand defaults. Only the addressed branch may differ.
            remainder = deepcopy(observed)
            actual = _find(remainder, self.address, remove=True)
            if (actual is None) != (desired is None) or remainder != expected:
                raise ValueError(f"Unexpected structural change while applying {self.text}")
            if actual and (actual.parent, actual.index) != (desired.parent, desired.index):
                raise ValueError(f"Wrong position after {self.text}")
            if previous and actual:
                # Moving a visible object may change only its position and local pose.
                ignored = {"pose", "scale"} if self.address.field == "parent" else set()

                def payload(record):
                    return {key: value for key, value in record.items() if key not in ignored}

                if payload(previous.record) != payload(actual.record):
                    raise ValueError(f"Unexpected data change while applying {self.text}")
            session._expected = ResolvedSceneDocument(observed, str(session.document.path))
        except Exception:
            log.exception(f"[SceneOverrides] Cannot apply {self.text}")
            if previous is None and desired is not None:
                _remove(session.scene, self.address)
            elif previous is not None and _find(authoring_snapshot(session.scene), self.address) is None:
                _restore(session.scene, self.address, previous)
            elif previous is not None and self.address.field != "suppressed":
                _move(session.scene, self.address, previous)
            _write_prefabs(session.scene, changes, undo=True)
            raise

    def do(self):
        if self.after is not None:
            self._apply(self.after)
            return
        if self.session.layer is not self.before:
            raise ValueError(f"Document changed before {self.text}")
        planned = self._plan()
        self._apply(planned)
        self.after = planned

    def undo(self):
        self._apply(self.before)


def suppression_action(session, uid: str, component: str | None, value: bool | None) -> StructureCommand:
    """None removes the local record. False is an explicit restoration."""
    action = "Reset suppression" if value is None else ("Suppress" if value else "Restore")
    address = FieldAddress(uid, component, "suppressed")

    def plan():
        state = session.view.suppression(uid, component)
        if not state.editable or (value is None and not state.local):
            raise ValueError(f"Cannot {action.lower()} {address}")
        if value is None:
            return session.layer.reset(address)
        sid = session.view.document.components[uid, component]["source_id"] if component else ""
        return session.layer.set(address, value, source_id=sid)

    name = component or session.view.document.entities[uid].get("name") or uid
    return StructureCommand(session, address, f"{action} {name}", plan)
