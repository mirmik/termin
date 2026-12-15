"""Publish one suppression edit without replacing the scene or unrelated objects."""

from __future__ import annotations

from copy import deepcopy
from dataclasses import dataclass

from termin.base import log
from termin.scene import Entity
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument

from .editor_commands import _component_by_source_type, _remove_entity_tree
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


class SuppressionCommand(UndoCommand):
    """None removes the local record. False is an explicit restoration."""

    def __init__(self, session, uid: str, component: str | None, value: bool | None):
        action = "Reset suppression" if value is None else ("Suppress" if value else "Restore")
        super().__init__(f"{action} {component or session.view.document.entities[uid].get('name') or uid}")
        self.session = session
        self.address = FieldAddress(uid, component, "suppressed")
        state = session.view.suppression(uid, component)
        if not state.editable or (value is None and not state.local):
            raise ValueError(f"Cannot {action.lower()} {self.address}")
        self.before = session.layer
        if value is None:
            self.after = self.before.reset(self.address)
        else:
            sid = session.view.document.components[uid, component]["source_id"] if component else ""
            self.after = self.before.set(self.address, value, source_id=sid)

    def _apply(self, layer):
        session = self.session
        session.check_projection()
        # Validate dependencies and references before removing any live target.
        data, diagnostics = session._project_layer(layer)
        previous = _find(session._expected.data, self.address)
        desired = _find(data, self.address)
        if (previous is None) != (desired is None):
            self._transition(previous, desired)
        session.layer = layer
        session.diagnostics = diagnostics

    def _transition(self, previous, desired):
        session = self.session
        try:
            if desired is None:
                _remove(session.scene, self.address)
            else:
                _restore(session.scene, self.address, desired)
            observed = session.scene.serialize()
            # Native restores expand defaults. Only the addressed branch may differ.
            expected = deepcopy(session._expected.data)
            _find(expected, self.address, remove=True)
            remainder = deepcopy(observed)
            actual = _find(remainder, self.address, remove=True)
            if (actual is None) != (desired is None) or remainder != expected:
                raise ValueError(f"Unexpected structural change while applying {self.text}")
            if actual and (actual.parent, actual.index) != (desired.parent, desired.index):
                raise ValueError(f"Wrong position after {self.text}")
            session._expected = ResolvedSceneDocument(observed, str(session.document.path))
        except Exception:
            log.exception(f"[SceneOverrides] Cannot apply {self.text}")
            if previous is None:
                _remove(session.scene, self.address)
            elif _find(session.scene.serialize(), self.address) is None:
                _restore(session.scene, self.address, previous)
            raise

    def do(self):
        self._apply(self.after)

    def undo(self):
        self._apply(self.before)
