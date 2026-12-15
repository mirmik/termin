"""One editable layer, tied to the exact authoring scene shown by the editor."""

from __future__ import annotations

from dataclasses import replace
from pathlib import Path
from typing import Any
from uuid import uuid4

from termin.base import log
from termin.editor_core.undo_stack import UndoCommand
from termin.geombase import GeneralPose3, Quat, Vec3
from termin.inspect import InspectRegistry
from termin.scene.scene_document import SceneDocument, write_scene_document
from termin.scene.scene_overrides import (
    FieldAddress, ResolvedSceneDocument, SceneOverrides, TRANSFORM_DEFAULTS, resolve_scene_chain,
)

_SCALARS = {"bool", "int", "float", "double", "string"}


def _difference(expected, actual, path="scene"):
    if isinstance(expected, dict) and isinstance(actual, dict):
        for key in expected.keys() | actual.keys():
            if key not in actual or key not in expected:
                return f"{path}.{key}"
            diff = _difference(expected[key], actual[key], f"{path}.{key}")
            if diff:
                return diff
    elif isinstance(expected, list) and isinstance(actual, list):
        if len(expected) != len(actual):
            return path
        for index, (left, right) in enumerate(zip(expected, actual, strict=True)):
            diff = _difference(left, right, f"{path}[{index}]")
            if diff:
                return diff
    elif expected != actual:
        return path
    return None


class SceneEditingSession:
    def __init__(self, documents: tuple[SceneDocument, ...]):
        self.document = documents[-1]
        self.ancestors = tuple(d.path for d in documents[:-1])
        self._kinds: dict[str, dict[str, str]] = {}
        self.base = resolve_scene_chain(documents[:-1], self._kind)
        self.layer = SceneOverrides(str(self.document.path), self.document.overrides)
        self.scene = None
        self._expected: ResolvedSceneDocument | None = None

    def _kind(self, name: str, field: str) -> str | None:
        if name not in self._kinds:
            fields = InspectRegistry.instance().all_fields(name)
            self._kinds[name] = {info.path: info.kind for info in fields}
        return self._kinds[name].get(field)

    def project(self) -> dict:
        resolved = self.layer.apply(self.base, self._kind)
        self.diagnostics = resolved.diagnostics
        for issue in self.diagnostics:
            log.warn(f"[SceneOverrides] {issue.source} {issue.address}: {issue.reason}")
        return resolved.to_scene_data(self.document.uuid)

    def attach(self, scene) -> None:
        self.scene = scene
        # Native serialization expands defaults. Keep its normalized values for the
        # save guard, never use that comparison to infer which fields are pinned.
        self._expected = ResolvedSceneDocument(scene.serialize(), str(self.document.path))

    @property
    def dirty(self) -> bool:
        return self.layer.local != self.document.overrides

    def check_projection(self) -> None:
        mismatch = _difference(self._expected.data, self.scene.serialize())
        if mismatch:
            raise ValueError(
                f"Unrecorded scene change at {mismatch}. Undo the unsupported edit before saving or reloading the base."
            )

    def save(self, path: Path) -> None:
        if path in self.ancestors:
            raise ValueError("Cannot overwrite a base scene")
        self.check_projection()
        document = self.document.with_overrides(self.layer.local)
        if path != document.path:
            document = replace(document, path=path)
            document.data["derived_scene"]["uuid"] = str(uuid4())
        write_scene_document(document)
        if document.uuid != self.document.uuid:
            self.scene.uuid = document.uuid
            self._expected.data["uuid"] = document.uuid
        self.document = document

    def query(self, uid: str, component: str | None, field: str):
        address = FieldAddress(uid, component, field)
        if not uid:
            if component or field not in ("time_scale", "fixed_timestep"):
                return None
        elif uid not in self.base.entities:
            return None
        elif component:
            record = self.base.components.get((uid, component))
            if (not record or not record.get("source_id") or not isinstance(record.get("data"), dict)
                    or field not in record["data"] or self._kind(component, field) not in _SCALARS):
                return None
        elif field not in TRANSFORM_DEFAULTS:
            return None
        if any(issue.address == address for issue in self.diagnostics):
            return None
        return self.layer.contains(address), self.base.value(address), Path(self.base.origin(address)).name

    def field_action(self, uid: str, component: str | None, field: str, reset: bool) -> UndoCommand:
        info = self.query(uid, component, field)
        if info is None:
            raise ValueError(f"No editable field {uid} / {component} / {field}")
        address = FieldAddress(uid, component, field)
        value = info[1] if reset else self._expected.value(address)
        return _LayerEdit(self, {address: value}, "Reset to base" if reset else "Pin override", reset=reset)

    def wrap(self, command: UndoCommand) -> UndoCommand:
        from termin.editor_core.editor_commands import SceneFieldCommand

        if not isinstance(command, SceneFieldCommand):
            return command
        scene, changes = command.scene_field_edits()
        if not self.scene.equal(scene):
            raise ValueError("Scene edit belongs to another document")
        return _LayerEdit(self, changes, command.text)

    def _check_address(self, address: FieldAddress) -> None:
        if address.component:
            if self.query(address.entity, address.component, address.field) is None:
                raise ValueError(f"Unsupported field or missing stable component ID: {address}")
            ref = self.scene.get_entity(address.entity).get_tc_component(address.component)
            if ref is None or ref.source_id != self.base.components[address.entity, address.component]["source_id"]:
                raise ValueError(f"Component was replaced: {address}")
        elif not address.entity:
            if address.field not in ("time_scale", "fixed_timestep"):
                raise ValueError(f"Unsupported derived scene setting: {address.field}")
        elif address.entity not in self.base.entities:
            raise ValueError(f"Unknown entity: {address.entity}")

    def _write_live(self, address: FieldAddress, value: Any) -> None:
        uid, component, field = address.entity, address.component, address.field
        if not uid:
            if field == "time_scale":
                self.scene.time_scale = value
            else:
                self.scene.fixed_timestep = value
            self._expected.data[field] = value
            return
        entity = self.scene.get_entity(uid)
        if component:
            ref = entity.get_tc_component(component)
            ref.set_field_checked(field, value)
            record = self._expected.components[uid, component]["data"]
            record[field] = ref.serialize_data()[field]
            return
        node = self._expected.entities[uid]
        if field in TRANSFORM_DEFAULTS:
            pose = entity.transform.local_pose()
            entity.transform.relocate(GeneralPose3(
                lin=Vec3(*value) if field == "transform.position" else pose.lin,
                ang=Quat(*value) if field == "transform.rotation" else pose.ang,
                scale=Vec3(*value) if field == "transform.scale" else pose.scale,
            ))
            current = entity.transform.local_pose()
            if field == "transform.position":
                node["pose"]["position"] = list(current.lin)
            elif field == "transform.rotation":
                q = current.ang
                node["pose"]["rotation"] = [q.x, q.y, q.z, q.w]
            else:
                node["scale"] = list(current.scale)
        elif field == "name":
            entity.name = node[field] = value
        elif field == "visible":
            entity.visible = node[field] = value
        elif field == "layer":
            entity.layer = node[field] = value
        elif field == "flags":
            entity.flags = int(value, 16)
            node[field] = value
        else:
            raise ValueError(f"Unsupported entity field {field}")


class _LayerEdit(UndoCommand):
    """Apply one explicit command to both projections, including merge and undo."""

    def __init__(self, session, changes, text, *, reset=False):
        super().__init__(text)
        self.session = session
        self.before = session.layer
        self.after = self.before
        self.old = {}
        self.new = changes
        for address, value in changes.items():
            session._check_address(address)
            self.old[address] = session._expected.value(address)
            if reset:
                self.after = self.after.reset(address)
            elif address.component:
                record = session.base.components[address.entity, address.component]
                self.after = self.after.set(
                    address, value, source_id=record["source_id"], kind=session._kind(address.component, address.field),
                )
            else:
                self.after = self.after.set(address, value)

    def _apply(self, values, previous, layer):
        applied = []
        try:
            for address, value in values.items():
                self.session._check_address(address)
                applied.append(address)
                self.session._write_live(address, value)
            self.session.layer = layer
        except Exception:
            log.exception(f"[SceneOverrides] Cannot apply {self.text}")
            for address in reversed(applied):
                self.session._write_live(address, previous[address])
            raise

    def do(self):
        self._apply(self.new, self.old, self.after)

    def undo(self):
        self._apply(self.old, self.new, self.before)

    def merge_with(self, other):
        if (not isinstance(other, _LayerEdit) or other.session is not self.session
                or self.new.keys() != other.new.keys() or self.text != other.text):
            return False
        self.new = other.new
        self.after = other.after
        return True
