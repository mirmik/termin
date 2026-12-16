"""Publish a change to one branch or component, preserving unrelated native handles."""

from __future__ import annotations

from collections.abc import Callable
from copy import deepcopy
from dataclasses import dataclass

from termin.base import log
from termin.geombase import GeneralPose3, Quat, Vec3
from termin.scene import Entity
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides, TRANSFORM_DEFAULTS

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


class StructureCommand(UndoCommand):
    """Plan once against the full graph. Undo and redo replay the exact layers."""

    def __init__(self, session, address: FieldAddress, text: str, plan: Callable[[], SceneOverrides]):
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
        data, diagnostics = session._project_layer(layer)
        previous = _find(session._expected.data, self.address)
        desired = _find(data, self.address)
        visibility_changed = (previous is None) != (desired is None)
        if visibility_changed or (desired is not None and self.address.field != "suppressed"):
            self._transition(previous, desired)
        session.layer = layer
        session.diagnostics = diagnostics

    def _transition(self, previous, desired):
        session = self.session
        try:
            if desired is None:
                _remove(session.scene, self.address)
            elif previous is None:
                _restore(session.scene, self.address, desired)
            else:
                _move(session.scene, self.address, desired)
            observed = authoring_snapshot(session.scene)
            # Native restores expand defaults. Only the addressed branch may differ.
            expected = deepcopy(session._expected.data)
            _find(expected, self.address, remove=True)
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
            if previous is None:
                _remove(session.scene, self.address)
            elif _find(authoring_snapshot(session.scene), self.address) is None:
                _restore(session.scene, self.address, previous)
            else:
                _move(session.scene, self.address, previous)
            raise

    def do(self):
        if self.after is None:
            if self.session.layer is not self.before:
                raise ValueError(f"Document changed before {self.text}")
            self.after = self._plan()
        self._apply(self.after)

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
