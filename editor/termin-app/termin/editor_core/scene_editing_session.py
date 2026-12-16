"""One editable layer, tied to the exact authoring scene shown by the editor."""

from __future__ import annotations

from copy import copy
from dataclasses import replace
from pathlib import Path
from typing import Any, Callable
from uuid import uuid4

from termin.base import log
from termin.editor_core import scene_hierarchy_edits
from termin.editor_core.scene_document_view import SceneDocumentView
from termin.editor_core.scene_prefab_edits import capture_local_properties, write_local_properties
from termin.editor_core.scene_projection import (
    ProjectionReview, authoring_snapshot, review_projection, snapshot_difference,
)
from termin.editor_core.scene_structure_command import StructureCommand, suppression_action
from termin.editor_core.scene_transfer import (
    TransferCommand, TransferEntry, TransferGuard, TransferReview, compare_transfer, transfer_entries,
)
from termin.editor_core.undo_stack import UndoCommand
from termin.geombase import GeneralPose3, Quat, Vec3
from termin.inspect import InspectRegistry
from termin.prefab.asset import PrefabAsset, bind_prefab_scene_owner
from termin.prefab.scene_layers import PrefabLookup, reconcile_scene_prefabs
from termin.scene import ComponentRegistry
from termin.scene.scene_document import SceneDocument, write_scene_document
from termin.scene.scene_overrides import (
    FieldAddress, ResolvedSceneDocument, SceneOverrides, TRANSFORM_DEFAULTS, resolve_scene_chain,
)
from termin.scene.scene_structure import Diagnostic
from termin.scene.scene_prefab_projection import PREFAB_STATE

_SCALARS = {"bool", "int", "float", "double", "string"}


class SceneEditingSession:
    def __init__(
        self, documents: tuple[SceneDocument, ...], *, get_prefab_by_uuid: PrefabLookup | None = None,
        layer: SceneOverrides | None = None,
    ):
        self.document = documents[-1]
        self.ancestors = tuple(d.path for d in documents[:-1])
        self.source_files = documents[:-1]
        self.prefab_lookup = get_prefab_by_uuid
        self.transfer_guard: TransferGuard | None = None
        self._kinds: dict[str, dict[str, str]] = {}
        if layer is not None:
            documents = (*documents[:-1], self.document.with_overrides(layer.local))
        if get_prefab_by_uuid is not None:
            documents = reconcile_scene_prefabs(documents, get_prefab_by_uuid, self._kind)
        self._sources = documents[:-1]
        self.base = resolve_scene_chain(self._sources, self._kind)
        self.layer = SceneOverrides(str(self.document.path), documents[-1].overrides)
        self._pending_prefabs: dict[str, PrefabAsset] = {}
        self._flush_prefabs: Callable[[], bool] | None = None
        self.scene = None
        self._expected: ResolvedSceneDocument | None = None
        self._view: SceneDocumentView | None = None

    @property
    def view(self) -> SceneDocumentView:
        if self._view is None or self._view.layer is not self.layer:
            self._view = SceneDocumentView(self.layer, self._resolve(self.layer))
        return self._view

    def _resolve(self, layer: SceneOverrides) -> ResolvedSceneDocument:
        # Undo entries created before Save As still belong to the open document.
        return layer.with_source(str(self.document.path)).apply(self.base, self._kind)

    @property
    def diagnostics(self) -> list[Diagnostic]:
        return self.view.document.diagnostics

    def suppression_action(self, uid: str, component: str | None, value: bool | None) -> UndoCommand:
        return suppression_action(self, uid, component, value)

    def addition_action(self, command: UndoCommand) -> UndoCommand:
        return _Addition(self, command)

    def delete_action(self, uid: str, component: str | None = None) -> UndoCommand:
        return scene_hierarchy_edits.delete_action(self, uid, component)

    def move_entity_action(self, uid: str, parent: str | None, index: int | None = None) -> UndoCommand:
        return scene_hierarchy_edits.move_entity_action(self, uid, parent, index)

    def reset_placement_action(self, uid: str) -> UndoCommand:
        return scene_hierarchy_edits.reset_placement_action(self, uid)

    def move_component_action(self, uid: str, component: str, index: int) -> UndoCommand:
        return scene_hierarchy_edits.move_component_action(self, uid, component, index)

    def edit_fields(self, changes: dict[FieldAddress, Any], text: str) -> UndoCommand:
        return _LayerEdit(self, changes, text)

    def transfer_entries(self) -> tuple[TransferEntry, ...]:
        return transfer_entries(self)

    def compare_transfer(
        self, project_root: Path, candidate_path: Path, selected: tuple[TransferEntry, ...],
    ) -> TransferReview:
        return compare_transfer(self, project_root, candidate_path, selected)

    def _rebind_field_action(
        self, sources: tuple[FieldAddress, ...], changes: dict[FieldAddress, Any],
    ) -> UndoCommand:
        command = _LayerEdit(self, changes, "Rebind override", replacing=sources)
        resolved = self._resolve(command.after)
        for issue in resolved.diagnostics:
            if issue.address in changes and issue.source == str(self.document.path):
                raise ValueError(f"Cannot apply the override to {issue.address}: {issue.reason}")
        return command

    @staticmethod
    def changes_tree_label(command: UndoCommand) -> bool:
        # Hidden entity edits do not emit native scene structure events.
        if isinstance(command, (StructureCommand, TransferCommand)):
            return True
        return isinstance(command, _LayerEdit) and any(
            not address.component and address.field in ("name", "visible", "enabled") for address in command.new
        )

    def _kind(self, name: str, field: str) -> str | None:
        if name not in self._kinds:
            fields = InspectRegistry.instance().all_fields(name)
            self._kinds[name] = {info.path: info.kind for info in fields}
        return self._kinds[name].get(field)

    def _project_layer(self, layer: SceneOverrides) -> dict:
        resolved = self.view.document if layer is self.layer else self._resolve(layer)
        return resolved.to_scene_data(
            self.document.uuid, kind_of=self._kind, requirements_of=ComponentRegistry.instance().requirements_of,
        )

    def project(self) -> dict:
        data = self._project_layer(self.layer)
        for issue in self.diagnostics:
            log.warn(f"[SceneOverrides] {issue.source} {issue.address}: {issue.reason}")
        return data

    def attach(self, scene, *, flush_prefabs: Callable[[], bool] | None = None) -> None:
        self.scene = scene
        # Native serialization expands defaults. Keep its normalized values for the
        # save guard, never use that comparison to infer which fields are pinned.
        self._expected = ResolvedSceneDocument(authoring_snapshot(scene), str(self.document.path))
        self._flush_prefabs = flush_prefabs
        bind_prefab_scene_owner(scene, self)

    def refresh_prefab(self, asset: PrefabAsset) -> None:
        if not any(
            name == PREFAB_STATE and record["data"].get("prefab_asset_uuid") == asset.uuid
            for (_, name), record in self.view.document.components.items()
        ):
            return
        self._pending_prefabs[asset.uuid] = asset
        if self._flush_prefabs is not None:
            self._flush_prefabs()

    def stage_prefab_reloads(self) -> SceneEditingSession | None:
        if not self._pending_prefabs:
            return None
        # A file on disk may already have changed independently. Start from the
        # open sources and apply the current layer, including unsaved edits.
        original = (*self._sources, self.document.with_overrides(self.layer.local))
        updated = reconcile_scene_prefabs(
            original, self._pending_prefabs.get, self._kind, changed=set(self._pending_prefabs),
        )
        if all(a is b for a, b in zip(original, updated, strict=True)):
            self._pending_prefabs.clear()
            return None
        self.check_projection()
        staged = SceneEditingSession(updated)
        staged.document = self.document  # Keep the saved layer as the dirty baseline.
        staged.source_files = self.source_files
        staged.prefab_lookup = self.prefab_lookup
        staged.transfer_guard = self.transfer_guard
        return staged

    @property
    def dirty(self) -> bool:
        return self.layer.local != self.document.overrides

    def review_projection(self) -> ProjectionReview | None:
        return review_projection(self._expected, self.scene, self.layer, self.can_edit_scalar)

    def check_projection(self) -> None:
        review = self.review_projection()
        if review is not None:
            raise ValueError(f"Unrecorded scene changes:\n{review.details}")

    def record_action(self, review: ProjectionReview) -> UndoCommand:
        if review.unsupported:
            raise ValueError("Unsupported changes require an explicit discard.")
        command = _LayerEdit(self, review.edits, "Record scene changes", recording=review)
        self._project_layer(command.after)
        return command

    def discard_fields(self, review: ProjectionReview) -> None:
        review.verify(self.layer, self.scene)
        if review.unsupported:
            raise ValueError("Structural changes require rebuilding the scene.")
        command = _LayerEdit(self, review.edits, "Discard scene changes")
        # A failed setter rolls the live scene back to its unrecorded values.
        # Those values must never become the expected projection.
        expected = self._expected
        self._expected = ResolvedSceneDocument(expected.data, str(self.document.path))
        try:
            command.undo()
        finally:
            self._expected = expected
        self.check_projection()

    def reproject(self, review: ProjectionReview, *, keep_fields: bool) -> SceneEditingSession:
        review.verify(self.layer, self.scene)
        # Share the immutable open base. A file on disk may already have changed.
        staged = copy(self)
        staged.scene = staged._expected = staged._view = None
        if keep_fields:
            staged.layer = _LayerEdit(self, review.edits, "Record scene changes").after
        return staged

    def save(self, path: Path) -> None:
        if path in self.ancestors:
            raise ValueError("Cannot overwrite a base scene")
        self.check_projection()
        self._project_layer(self.layer)
        if self.transfer_guard is not None:
            self.transfer_guard.verify(self)
        document = self.document.with_overrides(self.layer.local)
        if path != document.path:
            document = replace(document, path=path)
            document.data["derived_scene"]["uuid"] = str(uuid4())
        write_scene_document(document)
        if document.uuid != self.document.uuid:
            self.scene.uuid = document.uuid
            self._expected.data["uuid"] = document.uuid
            self._view = None
        self.document = document
        self.transfer_guard = None

    def query(self, uid: str, component: str | None, field: str):
        address = FieldAddress(uid, component, field)
        if not uid:
            if component or field not in ("time_scale", "fixed_timestep"):
                return None
        elif uid not in self.base.entities:
            return None
        elif component:
            if self.layer.owns(address) or not self.supports_scalar(address):
                return None
        elif field not in TRANSFORM_DEFAULTS:
            return None
        if any(issue.address == address and issue.source == str(self.document.path) for issue in self.diagnostics):
            return None
        return self.layer.contains(address), self.base.value(address), Path(self.base.origin(address)).name

    def field_action(self, uid: str, component: str | None, field: str, reset: bool) -> UndoCommand:
        info = self.query(uid, component, field)
        if info is None:
            raise ValueError(f"No editable field {uid} / {component} / {field}")
        address = FieldAddress(uid, component, field)
        value = info[1] if reset else self._record_for(address).value(address)
        return _LayerEdit(self, {address: value}, "Reset to base" if reset else "Pin override", reset=reset)

    def wrap(self, command: UndoCommand) -> UndoCommand:
        from termin.editor_core.editor_commands import SceneFieldCommand, SceneStructureEdit

        if isinstance(command, (StructureCommand, _LayerEdit, TransferCommand)) and command.session is not self:
            raise ValueError("Scene edit belongs to another document")
        if isinstance(command, SceneStructureEdit):
            if command.scene is None or not self.scene.equal(command.scene):
                raise ValueError("Structure edit belongs to another document")
            return command.document_command(self)

        if not isinstance(command, SceneFieldCommand):
            return command
        scene, changes = command.scene_field_edits()
        if not self.scene.equal(scene):
            raise ValueError("Scene edit belongs to another document")
        return _LayerEdit(self, changes, command.text)

    def _record_for(self, address: FieldAddress) -> ResolvedSceneDocument:
        uid, component = address.entity, address.component
        if not uid or (uid in self._expected.entities and
                       (component is None or (uid, component) in self._expected.components)):
            return self._expected
        if uid not in self.view.parents or (component and (uid, component) not in self.view.document.components):
            raise ValueError(f"Unknown document object: {address}")
        if not self.view.suppression(uid, component).hidden:
            raise ValueError(f"Missing live object: {address}")
        return self.view.document

    def supports_scalar(self, address: FieldAddress) -> bool:
        source = self._record_for(address) if self.layer.owns(address) else self.base
        record = source.components.get((address.entity, address.component))
        return bool(record and record.get("source_id") and isinstance(record.get("data"), dict)
                    and address.field in record["data"] and self._kind(address.component, address.field) in _SCALARS)

    def can_edit_scalar(self, address: FieldAddress) -> bool:
        return self.supports_scalar(address) and not any(
            issue.address == address and issue.source == str(self.document.path) for issue in self.diagnostics
        )

    def _check_address(self, address: FieldAddress, *, rebinding: bool = False) -> None:
        record = self._record_for(address)
        if address.component:
            editable = self.supports_scalar(address) if rebinding else self.can_edit_scalar(address)
            if not editable:
                raise ValueError(f"Unsupported field or missing stable component ID: {address}")
            if record is self._expected:
                owner = record if self.layer.owns(address) else self.base
                entity = self.scene.get_entity(address.entity)
                ref = entity.get_tc_component(address.component) if entity is not None else None
                if ref is None or ref.source_id != owner.components[address.entity, address.component]["source_id"]:
                    raise ValueError(f"Component was replaced: {address}")
        elif not address.entity and address.field not in ("time_scale", "fixed_timestep"):
            raise ValueError(f"Unsupported derived scene setting: {address.field}")

    def _write_live(self, address: FieldAddress, value: Any) -> None:
        uid, component, field = address.entity, address.component, address.field
        if not uid:
            if field == "time_scale":
                self.scene.time_scale = value
            else:
                self.scene.fixed_timestep = value
            self._expected.data[field] = value
            return
        if self._record_for(address) is not self._expected:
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


class _Addition(UndoCommand):
    """Record only the command's own subtree or new component set."""

    def __init__(self, session, command):
        super().__init__(command.text)
        self.session = session
        self.command = command
        self.before = session.layer

    def _capture(self):
        from termin.editor_core.editor_commands import AddComponentCommand

        entity = self.command.entity
        if not self.session.scene.equal(entity.scene):
            raise ValueError("Addition belongs to another document")
        delta = SceneOverrides(str(self.session.document.path))
        after = self.before
        if isinstance(self.command, AddComponentCommand):
            for record in self.command.added_components():
                delta = delta.add_component(entity.uuid, record)
                after = after.add_component(entity.uuid, record)
        else:
            parent = entity.parent
            uid = parent.uuid if parent is not None else None
            subtree = entity.serialize_hierarchy()
            delta = delta.add_entity(subtree, uid)
            after = after.add_entity(subtree, uid)
        return delta, after

    def do(self):
        from termin.editor_core.editor_commands import AddComponentCommand

        self.command.do()
        try:
            self.delta, after = self._capture()
            self.session._project_layer(after)
            expected = self.delta.apply(self.session._expected)
            mismatch = snapshot_difference(expected.data, authoring_snapshot(self.session.scene))
            if mismatch is not None:
                raise ValueError(f"Unrecorded scene change at scene{mismatch} during {self.text}")
        except Exception:
            log.exception(f"[SceneOverrides] Cannot record {self.text}")
            if isinstance(self.command, AddComponentCommand):
                self.command.discard()
            else:
                self.command.undo()
            raise
        self.session.layer = after
        self.session._expected = expected

    def undo(self):
        # The command snapshots its live targets for redo. Do not let an
        # out-of-band edit disappear into that snapshot.
        self.session.check_projection()
        self.command.undo()
        try:
            observed = ResolvedSceneDocument(authoring_snapshot(self.session.scene), str(self.session.document.path))
            # The inverse must remove exactly the captured addition. Never accept
            # unrelated live changes as the new baseline of the save guard.
            mismatch = snapshot_difference(self.delta.apply(observed).data, self.session._expected.data)
            if mismatch is not None:
                raise ValueError(f"Unrecorded scene change at scene{mismatch} during undo of {self.text}")
            self.session._project_layer(self.before)
        except Exception:
            log.exception(f"[SceneOverrides] Cannot undo {self.text}")
            self.command.do()
            raise
        self.session.layer = self.before
        self.session._expected = observed


class _LayerEdit(UndoCommand):
    """Apply one explicit command to both projections, including merge and undo."""

    def __init__(self, session, changes, text, *, reset=False, recording=None, replacing=()):
        super().__init__(text)
        self.session = session
        self.recording = recording
        self.before = session.layer
        self.replacing = replacing
        self.after = self.before
        for source in replacing:
            self.after = self.after.reset(source)
        self.old = {}
        self.new = changes
        for address, value in changes.items():
            session._check_address(address, rebinding=address in replacing)
            owner = session._record_for(address)
            self.old[address] = owner.value(address)
            if reset:
                self.after = self.after.reset(address)
            elif address.component:
                record = owner.components[address.entity, address.component]
                self.after = self.after.set(
                    address, value, source_id=record["source_id"], kind=session._kind(address.component, address.field),
                )
            else:
                self.after = self.after.set(address, value)
        self.after, self.prefab_roots = capture_local_properties(session, self.after, changes)
        if any(session._record_for(a) is not session._expected for a in changes):
            # Reject malformed hidden values now, before a later restoration.
            self.after.apply(session.base, session._kind)

    def _apply(self, values, previous, layer):
        if self.replacing:
            self.session.check_projection()
        applied = []
        try:
            for address, value in values.items():
                self.session._check_address(address, rebinding=address in self.replacing)
                applied.append(address)
                self.session._write_live(address, value)
            write_local_properties(self.session.scene, self.session._expected, self.prefab_roots, layer)
            self.session.layer = layer
        except Exception:
            log.exception(f"[SceneOverrides] Cannot apply {self.text}")
            for address in reversed(applied):
                self.session._write_live(address, previous[address])
            raise

    def do(self):
        if self.recording is not None:
            # The user already made these edits. Do not run setters twice.
            self.recording.verify(self.session.layer, self.session.scene)
            expected = ResolvedSceneDocument(self.recording.observed, str(self.session.document.path))
            write_local_properties(self.session.scene, expected, self.prefab_roots, self.after)
            self.session._expected = expected
            self.session.layer = self.after
            self.recording = None
            return
        if self.replacing and self.session.layer.local != self.before.local:
            raise ValueError("The scene changed before rebinding the override.")
        self._apply(self.new, self.old, self.after)

    def undo(self):
        self._apply(self.old, self.new, self.before)

    def merge_with(self, other):
        if (self.replacing or not isinstance(other, _LayerEdit) or other.session is not self.session
                or self.new.keys() != other.new.keys() or self.text != other.text):
            return False
        self.new = other.new
        self.after = other.after
        return True
