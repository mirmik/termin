"""Toolkit-neutral entity inspector state and editing controller."""

from __future__ import annotations

from dataclasses import dataclass, replace
import logging
import math
from typing import Callable, Iterable

from termin.editor_core.editor_commands import (
    AddComponentCommand,
    AddSoAComponentCommand,
    ComponentFieldEditCommand,
    EntityPropertyEditCommand,
    RemoveComponentCommand,
    RemoveSoAComponentCommand,
    RecursiveLayerChangeCommand,
    TransformEditCommand,
)
from termin.geombase import GeneralPose3, Quat, Vec3
from termin.editor_core.inspector_fields_model import (
    InspectorFieldsController,
    InspectorFieldsSnapshot,
    collect_inspect_fields,
    collect_inspector_metadata,
)
from termin.editor_core.scene_document_view import DocumentComponent, DocumentEntity, Suppression
from termin.editor_core.undo_stack import UndoCommand
from termin.scene.scene_overrides import FieldAddress
from termin.inspect import InspectField
from termin.editor_core.prefab_override_capture import (
    find_containing_instance,
    find_mapped_instance,
)
from termin.kinematic.general_transform import GeneralTransform3
from termin.kinematic.transform import Transform3
from termin.scene import Entity, TcComponentRef


_logger = logging.getLogger(__name__)
UndoHandler = Callable[[UndoCommand, bool], None]
ComponentSelectionHandler = Callable[[Entity | None, object | None], None]
SceneOverrideQuery = Callable[[str, str | None, str], tuple[bool, object, str] | None]
SceneOverrideAction = Callable[[str, str | None, str, bool], None]
_COMPONENT_CATEGORY_ORDER = (
    "Rendering",
    "Input",
    "UI",
    "Navigation",
    "Animation",
    "Physics",
    "Collision",
    "Audio",
    "Gameplay",
    "Project",
    "Editor/Internal",
    "Other",
)


@dataclass(frozen=True)
class EntityInspectorComponent:
    stable_id: str
    label: str
    type_name: str
    soa: bool = False
    suppression: Suppression | None = None
    local_addition: bool = False


@dataclass(frozen=True)
class EntityInspectorComponentType:
    type_name: str
    display_name: str
    category: str


@dataclass(frozen=True)
class EntityTransformSnapshot:
    enabled: bool
    position: tuple[float, float, float]
    rotation_degrees: tuple[float, float, float]
    scale: tuple[float, float, float]


ComponentTypeCollector = Callable[[], tuple[EntityInspectorComponentType, ...]]
SoaComponentTypeCollector = Callable[[], tuple[str, ...]]
ClassificationNamesProvider = Callable[[], tuple[Iterable[str], Iterable[str]]]


def _component_category_index(category: str) -> int:
    try:
        return _COMPONENT_CATEGORY_ORDER.index(category)
    except ValueError:
        return len(_COMPONENT_CATEGORY_ORDER)


def collect_component_types() -> tuple[EntityInspectorComponentType, ...]:
    from termin.scene import ComponentRegistry

    result = []
    for info in ComponentRegistry.instance().list_info():
        if bool(info.get("is_abstract", False)):
            continue
        type_name = str(info.get("name") or "")
        if not type_name or type_name == "UnknownComponent":
            continue
        display_name = str(info.get("display_name") or type_name)
        category = str(info.get("category") or "Other").strip() or "Other"
        result.append(EntityInspectorComponentType(type_name, display_name, category))
    return tuple(
        sorted(
            result,
            key=lambda item: (
                _component_category_index(item.category),
                item.category.casefold(),
                item.display_name.casefold(),
                item.type_name.casefold(),
            ),
        )
    )


def collect_soa_component_types() -> tuple[str, ...]:
    from termin.scene._scene_native import soa_registry_get_all_info

    return tuple(
        sorted(
            {
                str(info["name"])
                for info in soa_registry_get_all_info()
                if isinstance(info, dict) and isinstance(info.get("name"), str) and info["name"]
            },
            key=str.casefold,
        )
    )


@dataclass(frozen=True)
class SceneOverrideField:
    entity_uuid: str
    component_type: str | None
    field: str
    label: str
    local: bool
    base_value: object
    base_source: str


@dataclass(frozen=True)
class EntityInspectorSnapshot:
    entity: Entity | None
    name: str
    uuid: str
    layer: int
    layer_names: tuple[str, ...]
    flags: int
    flag_names: tuple[str, ...]
    prefab_status: str
    components: tuple[EntityInspectorComponent, ...]
    selected_component: int
    transform: EntityTransformSnapshot
    fields: InspectorFieldsSnapshot
    overrides: tuple[SceneOverrideField, ...] = ()
    suppression: Suppression | None = None


class EntityInspectorController:
    def __init__(
        self,
        *,
        undo_handler: UndoHandler | None = None,
        snapshot_changed: Callable[[EntityInspectorSnapshot], None] | None = None,
        field_collector=collect_inspect_fields,
        metadata_collector=collect_inspector_metadata,
        component_selection_changed: ComponentSelectionHandler | None = None,
        component_type_collector: ComponentTypeCollector = collect_component_types,
        soa_component_type_collector: SoaComponentTypeCollector = collect_soa_component_types,
        classification_names: ClassificationNamesProvider | None = None,
    ) -> None:
        self._scene = None
        self._entity: Entity | None = None
        self._hidden: DocumentEntity | None = None
        self._document_provider = None
        self._selected_component = -1
        self._selected_document_type: str | None = None
        self._undo_handler = undo_handler
        self._snapshot_changed = snapshot_changed
        self._component_selection_changed = component_selection_changed
        self._component_field_changed: Callable[[], None] | None = None
        self._override_query: SceneOverrideQuery | None = None
        self._override_action: SceneOverrideAction | None = None
        self._overrides_changed: Callable[[tuple[SceneOverrideField, ...]], None] | None = None
        self._component_type_collector = component_type_collector
        self._soa_component_type_collector = soa_component_type_collector
        self._classification_names = classification_names or (
            lambda: ((f"Layer {index}" for index in range(64)), (f"Flag {index}" for index in range(64)))
        )
        self.fields = InspectorFieldsController(
            field_collector=field_collector,
            metadata_collector=metadata_collector,
            change_handler=self._apply_component_field_change,
        )
        self._snapshot = self._build_snapshot()

    @property
    def snapshot(self) -> EntityInspectorSnapshot:
        return self._snapshot

    def set_snapshot_changed_handler(
        self,
        handler: Callable[[EntityInspectorSnapshot], None] | None,
    ) -> None:
        self._snapshot_changed = handler

    def set_component_selection_changed_handler(
        self,
        handler: ComponentSelectionHandler | None,
    ) -> None:
        self._component_selection_changed = handler

    def set_component_field_changed_handler(self, handler: Callable[[], None] | None) -> None:
        self._component_field_changed = handler

    def set_document_provider(self, provider) -> None:
        self._document_provider = provider

    def _document_target(self) -> DocumentEntity | None:
        if self._hidden is not None:
            return self._hidden
        if self._entity is not None and self._document_provider is not None:
            session = self._document_provider(self._scene)
            if session is not None and self._entity.uuid in session.view.parents:
                return DocumentEntity(session, self._entity.uuid)
        return None

    def _components(self):
        live = list(self._entity.tc_components) if self._entity is not None else []
        target = self._document_target()
        if target is None:
            return live
        view = target.session.view
        by_type = {ref.source_type: ref for ref in live}
        result = []
        for record in view.document.entities[target.uuid].get("components", []):
            name = record["type"]
            if view.suppression(target.uuid, name).hidden:
                result.append(DocumentComponent(target.session, target.uuid, name))
            elif name in by_type:
                result.append(by_type.pop(name))
        result.extend(by_type.values())
        return result

    def _selected_document_component(self) -> tuple[DocumentEntity, str]:
        target = self._document_target()
        if target is None or self._selected_document_type is None:
            raise ValueError("Select a document component first")
        return target, self._selected_document_type

    def suppress_selected_component(self, value: bool | None) -> EntityInspectorSnapshot:
        target, name = self._selected_document_component()
        self._execute(target.session.suppression_action(target.uuid, name, value))
        return self.refresh()

    def move_selected_component(self, offset: int) -> EntityInspectorSnapshot:
        """Move by one row in the document, including its suppressed components."""
        target, name = self._selected_document_component()
        if offset not in (-1, 1):
            raise ValueError("Expected a single component step")
        index = self._selected_component + offset
        self._execute(target.session.move_component_action(target.uuid, name, index))
        return self.refresh()

    def set_scene_override_handlers(
        self,
        query: SceneOverrideQuery | None,
        action: SceneOverrideAction | None,
    ) -> None:
        """Bind the document owner. A missing query result means the field is local or unsupported."""
        self._override_query = query
        self._override_action = action
        self.refresh()

    def set_overrides_changed_handler(
        self, handler: Callable[[tuple[SceneOverrideField, ...]], None] | None,
    ) -> None:
        """Refresh badges during a field edit without replacing the active editor widget."""
        self._overrides_changed = handler

    def toggle_scene_override(self, item: SceneOverrideField) -> EntityInspectorSnapshot:
        """Reset a local value or pin the inherited value, even when both are equal."""
        if self._override_action is None or not any(row is item for row in self._snapshot.overrides):
            _logger.error("Inspector override action no longer matches the current selection: %s", item.field)
            raise ValueError(f"stale scene override action for '{item.field}'")
        self._override_action(item.entity_uuid, item.component_type, item.field, item.local)
        if item.component_type is not None and self._component_field_changed is not None:
            self._component_field_changed()
        return self.refresh()

    def set_scene(self, scene) -> EntityInspectorSnapshot:
        self._scene = scene
        return self.refresh()

    def set_target(self, target) -> EntityInspectorSnapshot:
        if isinstance(target, Entity):
            entity = target
        elif isinstance(target, (Transform3, GeneralTransform3)):
            entity = target.entity
        else:
            entity = None
        self._entity = entity
        self._hidden = target if isinstance(target, DocumentEntity) else None
        self._selected_component = -1
        self._selected_document_type = None
        self.fields.set_targets(())
        self._notify_component_selection(None)
        return self.refresh()

    def clear(self) -> EntityInspectorSnapshot:
        """Clear the inspected entity while preserving the active scene."""
        return self.set_target(None)

    def refresh(self) -> EntityInspectorSnapshot:
        self._reconcile_component_selection()
        if self.fields.targets and (self._snapshot.overrides or isinstance(self.fields.targets[0], DocumentComponent)):
            self.fields.refresh()
        self._snapshot = self._build_snapshot()
        if self._snapshot_changed is not None:
            self._snapshot_changed(self._snapshot)
        return self._snapshot

    def _edit_hidden(self, field, value):
        target = self._hidden
        if target.value(field) != value:
            address = FieldAddress(target.uuid, None, field)
            self._execute(target.session.edit_fields({address: value}, f"Change {field}"))
        return self.refresh()

    def set_name(self, value: str) -> EntityInspectorSnapshot:
        new_name = value.strip() or "entity"
        if self._hidden is not None:
            return self._edit_hidden("name", new_name)
        if self._entity is None:
            return self._snapshot
        old_name = self._entity.name
        if new_name != old_name:
            self._execute(EntityPropertyEditCommand(self._entity, "name", old_name, new_name))
        return self.refresh()

    def set_layer(self, layer: int) -> EntityInspectorSnapshot:
        if layer < 0 or layer >= 64:
            raise ValueError("entity layer must be in [0, 63]")
        if self._hidden is not None:
            return self._edit_hidden("layer", layer)
        if self._entity is None:
            return self._snapshot
        old_layer = int(self._entity.layer)
        if layer != old_layer:
            self._execute(EntityPropertyEditCommand(self._entity, "layer", old_layer, layer))
        return self.refresh()

    def set_flags(self, flags: int) -> EntityInspectorSnapshot:
        value = int(flags)
        if not 0 <= value < (1 << 64):
            raise ValueError("entity flags must be an unsigned 64-bit mask")
        if self._hidden is not None:
            return self._edit_hidden("flags", f"0x{value:016x}")
        if self._entity is None:
            return self._snapshot
        old_value = int(self._entity.flags)
        if value != old_value:
            self._execute(
                EntityPropertyEditCommand(self._entity, "flags", old_value, value)
            )
        return self.refresh()

    def apply_layer_to_descendants(self) -> EntityInspectorSnapshot:
        if self._entity is None or self._entity.transform is None:
            return self._snapshot
        descendants: list[tuple[Entity, int]] = []
        self._collect_descendants(self._entity, descendants)
        new_layer = int(self._entity.layer)
        if any(old_layer != new_layer for _entity, old_layer in descendants):
            self._execute(RecursiveLayerChangeCommand(descendants, new_layer))
        return self.refresh()

    def set_transform(
        self,
        position: tuple[float, float, float],
        rotation_degrees: tuple[float, float, float],
        scale: tuple[float, float, float],
    ) -> EntityInspectorSnapshot:
        entity = self._entity
        if self._hidden is None and (entity is None or entity.transform is None):
            return self._snapshot
        rotation_radians = Vec3(rotation_degrees) * (math.pi / 180.0)
        new_pose = GeneralPose3(
            lin=Vec3(position),
            ang=Quat.from_euler(rotation_radians),
            scale=Vec3(scale),
        )
        if self._hidden is not None:
            target = self._hidden
            changes = TransformEditCommand.pose_edits(target.uuid, target.pose(), new_pose)
            if changes:
                self._execute(target.session.edit_fields(changes, "Transform change"), merge=True)
        else:
            self._execute(TransformEditCommand(entity.transform, entity.transform.local_pose(), new_pose), merge=True)
        return self.refresh()

    def select_component(self, index: int) -> EntityInspectorSnapshot:
        self._selected_component = index
        self._reconcile_component_selection(force=True)
        return self.refresh()

    def available_component_types(self) -> tuple[EntityInspectorComponentType, ...]:
        if self._entity is None:
            return ()
        attached = {component.source_type for component in self._components()}
        return tuple(item for item in self._component_type_collector() if item.type_name not in attached)

    def available_soa_component_types(self) -> tuple[str, ...]:
        if self._entity is None:
            return ()
        attached = set(self._entity.soa_component_names)
        return tuple(name for name in self._soa_component_type_collector() if name not in attached)

    def add_component(self, type_name: str) -> EntityInspectorSnapshot:
        if self._entity is None:
            return self._snapshot
        self._execute(AddComponentCommand(self._entity, type_name))
        index = next((i for i, ref in enumerate(self._components()) if ref.source_type == type_name), -1)
        return self.select_component(index)

    def remove_selected_component(self) -> EntityInspectorSnapshot:
        if self._selected_document_type is not None:
            target, name = self._selected_document_component()
            self._execute(target.session.delete_action(target.uuid, name))
            return self.refresh()
        entity = self._entity
        index = self._selected_component
        if entity is None or index < 0:
            return self._snapshot
        components = self._components()
        if index < len(components):
            self._execute(RemoveComponentCommand(entity, components[index].source_type))
        else:
            soa_index = index - len(components)
            soa_names = entity.soa_component_names
            if soa_index < 0 or soa_index >= len(soa_names):
                _logger.error("Entity inspector selected component index is stale: %d", index)
                raise IndexError(index)
            self._execute(RemoveSoAComponentCommand(entity, soa_names[soa_index]))
        self._selected_component = -1
        self.fields.set_targets(())
        self._notify_component_selection(None)
        return self.refresh()

    def add_soa_component(self, type_name: str) -> EntityInspectorSnapshot:
        if self._entity is None:
            return self._snapshot
        self._execute(AddSoAComponentCommand(self._entity, type_name))
        self._selected_component = len(self._components()) + list(
            self._entity.soa_component_names
        ).index(type_name)
        self._selected_document_type = None
        self.fields.set_targets(())
        self._notify_component_selection(None)
        return self.refresh()

    def _notify_component_selection(self, component_ref: object | None) -> None:
        if self._component_selection_changed is None:
            return
        try:
            self._component_selection_changed(self._entity, component_ref)
        except Exception:
            _logger.exception("Entity inspector component selection handler failed")
            raise

    def _reconcile_component_selection(self, *, force=False) -> None:
        index = self._selected_component
        if index < 0 and not force:
            return
        components = self._components()
        # A document has one slot per source type. Keep that slot selected
        # through ordering, suppression and undo, never its former neighbour.
        if force:
            self._selected_document_type = (
                components[index].source_type
                if 0 <= index < len(components) and self._document_target() is not None else None
            )
        elif self._selected_document_type is not None:
            index = next(
                (i for i, ref in enumerate(components) if ref.source_type == self._selected_document_type), -1,
            )
            self._selected_component = index
            if index < 0:
                self._selected_document_type = None
        soa_count = len(self._entity.soa_component_names) if self._entity is not None else 0
        if index < 0 or index >= len(components) + soa_count:
            self._selected_component = -1
        component = components[index] if 0 <= index < len(components) else None
        if component is not None and component.type_name == "UnknownComponent":
            component = None
        targets = self.fields.targets
        if component is None:
            if force or targets:
                self.fields.set_targets(())
                self._notify_component_selection(None)
            return
        if (force or len(targets) != 1 or type(targets[0]) is not type(component)
                or (isinstance(component, TcComponentRef) and not targets[0].valid) or targets[0] != component):
            self.fields.set_targets((component,))
            self._notify_component_selection(component if isinstance(component, TcComponentRef) else None)

    def _apply_component_field_change(
        self,
        field: InspectField,
        targets: tuple[object, ...],
        old_values: tuple[object, ...],
        value,
        merge: bool,
    ) -> None:
        if len(targets) != 1 or len(old_values) != 1:
            _logger.error(
                "Entity inspector expected one component edit target, got %d",
                len(targets),
            )
            raise RuntimeError("entity inspector component edit target count mismatch")
        target = targets[0]
        if isinstance(target, DocumentComponent):
            address = FieldAddress(target.uuid, target.type_name, field.path)
            command = target.session.edit_fields({address: value}, f"Change {field.label or field.path}")
        else:
            command = ComponentFieldEditCommand(
                component=target, field=field, old_value=old_values[0], new_value=value,
            )
        self._execute(command, merge=merge)
        if self._snapshot.overrides:
            fields = self.fields.refresh()
            overrides = self._scene_overrides(fields)
            self._snapshot = replace(self._snapshot, fields=fields, overrides=overrides)
            if self._overrides_changed is not None:
                self._overrides_changed(overrides)
        if self._component_field_changed is not None:
            self._component_field_changed()

    def _execute(self, command: UndoCommand, *, merge: bool = False) -> None:
        if self._undo_handler is not None:
            self._undo_handler(command, merge)
        else:
            command.do()

    def _collect_descendants(self, entity: Entity, output: list[tuple[Entity, int]]) -> None:
        transform = entity.transform
        if transform is None:
            return
        for child_transform in transform.children:
            child = child_transform.entity
            if child is None:
                continue
            output.append((child, int(child.layer)))
            self._collect_descendants(child, output)

    def _scene_overrides(self, fields: InspectorFieldsSnapshot) -> tuple[SceneOverrideField, ...]:
        if (self._entity is None and self._hidden is None) or self._override_query is None:
            return ()
        uuid = self._hidden.uuid if self._hidden else self._entity.uuid
        rows: list[SceneOverrideField] = []

        def append(component: str | None, path: str, label: str) -> None:
            result = self._override_query(uuid, component, path)
            if result is not None:
                rows.append(SceneOverrideField(uuid, component, path, label, *result))

        if self._hidden is not None or self._entity.transform is not None:
            append(None, "transform.position", "Position")
            append(None, "transform.rotation", "Rotation (deg)")
            append(None, "transform.scale", "Scale")
        if self.fields.targets:
            component_type = self.fields.targets[0].type_name
            for row in fields.rows:
                field = row.field
                if (
                    field is not None and row.visible and field.action is None
                    and not field.read_only and field.is_serializable
                ):
                    append(component_type, row.key, row.label)
        return tuple(rows)

    def _build_snapshot(self) -> EntityInspectorSnapshot:
        entity = self._entity
        layer_names, flag_names = self._read_classification_names()
        if entity is None and self._hidden is None:
            return EntityInspectorSnapshot(
                entity=None,
                name="",
                uuid="",
                layer=-1,
                layer_names=layer_names,
                flags=0,
                flag_names=flag_names,
                prefab_status="",
                components=(),
                selected_component=-1,
                transform=EntityTransformSnapshot(
                    enabled=False,
                    position=(0.0, 0.0, 0.0),
                    rotation_degrees=(0.0, 0.0, 0.0),
                    scale=(1.0, 1.0, 1.0),
                ),
                fields=self.fields.snapshot,
            )
        target = self._document_target()
        view = target.session.view if target else None
        components = []
        for index, component in enumerate(self._components()):
            type_name = component.type_name
            label = type_name
            if type_name == "UnknownComponent":
                label = f"[Missing] {component.source_type}"
            state = None
            local_addition = False
            stable_id = f"component:{index}:{type_name}"
            if view and (target.uuid, component.source_type) in view.document.components:
                stable_id = f"component:{component.source_type}"
                state = view.suppression(target.uuid, component.source_type)
                local_addition = view.layer.owns(FieldAddress(target.uuid, component.source_type, "suppressed"))
                if state.label:
                    label += f" · {state.label}"
            components.append(EntityInspectorComponent(
                stable_id=stable_id, label=label, type_name=type_name,
                suppression=state, local_addition=local_addition,
            ))
        for soa_name in (entity.soa_component_names if entity is not None else ()):
            components.append(
                EntityInspectorComponent(
                    stable_id=f"soa:{soa_name}",
                    label=f"[SoA] {soa_name}",
                    type_name=soa_name,
                    soa=True,
                )
            )
        return EntityInspectorSnapshot(
            entity=entity,
            name=self._hidden.value("name") if self._hidden else entity.name or "",
            uuid=self._hidden.uuid if self._hidden else entity.uuid or "-",
            layer=self._hidden.value("layer") if self._hidden else int(entity.layer),
            layer_names=layer_names,
            flags=int(self._hidden.value("flags"), 16) if self._hidden else int(entity.flags),
            flag_names=flag_names,
            prefab_status="" if self._hidden else self._prefab_status(entity),
            suppression=view.suppression(target.uuid) if target else None,
            components=tuple(components),
            selected_component=self._selected_component,
            transform=self._transform_snapshot(entity),
            fields=self.fields.snapshot,
            overrides=self._scene_overrides(self.fields.snapshot),
        )

    @staticmethod
    def _prefab_status(entity: Entity) -> str:
        state = find_containing_instance(entity)
        if state is None:
            return ""
        mapped = find_mapped_instance(entity)
        ownership = f"source {mapped[1]}" if mapped is not None else "local addition"
        validity = "valid" if state.mapping_valid else "INVALID METADATA"
        return (
            f"{state.prefab_asset_uuid} · {ownership} · "
            f"{state.property_override_count} property / "
            f"{state.structural_override_count} structural overrides · {validity}"
        )

    def _transform_snapshot(self, entity: Entity | None) -> EntityTransformSnapshot:
        if self._hidden is None and entity.transform is None:
            return EntityTransformSnapshot(
                enabled=False,
                position=(0.0, 0.0, 0.0),
                rotation_degrees=(0.0, 0.0, 0.0),
                scale=(1.0, 1.0, 1.0),
            )
        pose = self._hidden.pose() if self._hidden else entity.transform.local_pose()
        try:
            rotation_radians = pose.ang.to_euler()
            rotation_degrees = tuple(
                math.degrees(value) for value in rotation_radians
            )
        except ValueError as error:
            _logger.error(
                "Failed to read transform rotation for entity %s: %s",
                self._hidden.uuid if self._hidden else entity.name or entity.uuid or "<unnamed>",
                error,
            )
            rotation_degrees = (math.nan, math.nan, math.nan)
        return EntityTransformSnapshot(
            enabled=True,
            position=tuple(float(value) for value in pose.lin),
            rotation_degrees=rotation_degrees,
            scale=tuple(float(value) for value in pose.scale),
        )

    def _read_classification_names(self) -> tuple[tuple[str, ...], tuple[str, ...]]:
        try:
            raw_layers, raw_flags = self._classification_names()
            layers = tuple(str(name) for name in raw_layers)
            flags = tuple(str(name) for name in raw_flags)
        except Exception as error:
            _logger.error("Failed to read entity classification names: %s", error)
            layers = ()
            flags = ()
        if len(layers) != 64 or len(flags) != 64:
            _logger.error("Entity classification provider must return exactly 64 names")
            layers = ()
            flags = ()
        return (
            tuple(name or f"Layer {index}" for index, name in enumerate(layers or ("",) * 64)),
            tuple(name or f"Flag {index}" for index, name in enumerate(flags or ("",) * 64)),
        )

__all__ = [
    "ComponentTypeCollector",
    "SoaComponentTypeCollector",
    "EntityInspectorComponent",
    "EntityInspectorComponentType",
    "ComponentSelectionHandler",
    "EntityInspectorController",
    "EntityInspectorSnapshot",
    "EntityTransformSnapshot",
    "SceneOverrideField",
    "collect_component_types",
    "collect_soa_component_types",
]
