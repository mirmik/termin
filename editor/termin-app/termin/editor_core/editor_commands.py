from __future__ import annotations

import copy
import logging
import math
from typing import Any

import numpy as np

from termin.editor_core.undo_stack import UndoCommand
from termin.geombase import GeneralPose3
from termin.kinematic.general_transform import GeneralTransform3
from termin.scene import Entity, Component
from termin.scene.scene_overrides import FieldAddress
from termin.scene import TcComponentRef, TcScene
from termin.inspect import InspectField
from termin.render import scene_render_state
from termin.editor_core.prefab_override_capture import (
    capture_component_property,
    capture_component_suppression,
    capture_entity_placement,
    capture_entity_property,
    capture_entity_suppression,
    place_entity_from_live_state,
    suppress_component,
)


_logger = logging.getLogger(__name__)


_SCENE_PROPERTIES = {
    "background_color",
    "ambient_color",
    "ambient_intensity",
    "skybox_color",
    "skybox_top_color",
    "skybox_horizon_color",
    "skybox_bottom_color",
    "skybox_top_exponent",
    "skybox_bottom_exponent",
    "skybox_type",
    "fixed_timestep",
    "time_scale",
}


def _clone_pose(pose: GeneralPose3) -> GeneralPose3:
    """
    Создаёт независимую копию позы.

    Массивы угла и смещения копируются, чтобы последующие
    изменения позы не портили снимок для undo/redo.
    """
    return GeneralPose3(ang=pose.ang.copy(), lin=pose.lin.copy(), scale=pose.scale.copy())


def _clone_value(value: Any) -> Any:
    """
    Создаёт "безопасную" копию значения для хранения в команде.

    Для numpy-матриц и numpy-векторов (модуль numpy)
    делается copy(); для контейнеров делается deepcopy, чтобы undo-команды
    не держали изменяемые ссылки на значения инспектора.
    """
    if isinstance(value, np.ndarray):
        return value.copy()
    if isinstance(value, (list, tuple, dict)):
        return copy.deepcopy(value)
    return value


def _set_scene_property(scene, property_name: str, value: Any) -> None:
    if property_name == "fixed_timestep":
        scene.fixed_timestep = float(value)
        return
    if property_name == "time_scale":
        scene.time_scale = float(value)
        return
    rs = scene_render_state(scene)
    if property_name == "background_color":
        rs.background_srgb_color = _coerce_scene_vector_value(rs.background_srgb_color, value)
        return
    if property_name == "ambient_color":
        rs.ambient_srgb_color = _coerce_scene_vector_value(rs.ambient_srgb_color, value)
        return
    if property_name == "ambient_intensity":
        rs.ambient_intensity = float(value)
        return
    if property_name == "skybox_color":
        rs.skybox_srgb_color = _coerce_scene_vector_value(rs.skybox_srgb_color, value)
        return
    if property_name == "skybox_top_color":
        rs.skybox_top_srgb_color = _coerce_scene_vector_value(rs.skybox_top_srgb_color, value)
        return
    if property_name == "skybox_horizon_color":
        rs.skybox_horizon_srgb_color = _coerce_scene_vector_value(rs.skybox_horizon_srgb_color, value)
        return
    if property_name == "skybox_bottom_color":
        rs.skybox_bottom_srgb_color = _coerce_scene_vector_value(rs.skybox_bottom_srgb_color, value)
        return
    if property_name == "skybox_top_exponent":
        rs.skybox_top_exponent = float(value)
        return
    if property_name == "skybox_bottom_exponent":
        rs.skybox_bottom_exponent = float(value)
        return
    if property_name == "skybox_type":
        rs.skybox_type = str(value)
        return
    _logger.error("Unsupported scene render state property: %s", property_name)
    raise RuntimeError(f"Unsupported scene render state property: {property_name}")


def _coerce_scene_vector_value(current_value: Any, value: Any) -> Any:
    if isinstance(value, np.ndarray):
        components = value.reshape(-1).tolist()
    elif isinstance(value, (list, tuple)):
        components = list(value)
    else:
        components = [value[i] for i in range(len(value))]

    target_len = len(current_value)
    if target_len == 4 and len(components) == 3:
        components.append(1.0)
    if len(components) < target_len:
        _logger.error(
            "Scene vector value has %d components, expected %d",
            len(components),
            target_len,
        )
        raise RuntimeError("Scene vector value has too few components")
    return current_value.__class__(*[float(v) for v in components[:target_len]])


def _same_scene(left: TcScene | None, right: TcScene | None) -> bool:
    return left is right or (left is not None and right is not None and left.equal(right))


def _entity_is_valid(entity: Entity | None) -> bool:
    return entity is not None and entity.valid()


def _entity_uuid(entity: Entity | None) -> str | None:
    if entity is None:
        return None
    uuid = entity.uuid
    return uuid if uuid else None


def _transform_entity(transform: GeneralTransform3 | None) -> Entity | None:
    if transform is None:
        return None
    return transform.entity


def _transform_entity_uuid(transform: GeneralTransform3 | None) -> str | None:
    return _entity_uuid(_transform_entity(transform))


def _component_entity(component: Component | TcComponentRef | None) -> Entity | None:
    if component is None:
        return None
    return component.entity


def _component_type_name(component: Component | TcComponentRef) -> str:
    if isinstance(component, TcComponentRef):
        return component.type_name
    return component.type_name()


def _require_editable_component_type(type_name: str) -> None:
    if type_name == "UnknownComponent":
        _logger.error("Cannot edit an unresolved component")
        raise ValueError("UnknownComponent is a read-only placeholder")


def _snapshot_entity(entity: Entity) -> dict:
    data = entity.serialize()
    if data is None:
        _logger.error("Failed to serialize entity '%s' for undo command", entity.name)
        raise RuntimeError(f"Failed to serialize entity '{entity.name}' for undo command")
    return copy.deepcopy(data)


def _resolve_scene_entity(scene, uuid: str | None) -> Entity | None:
    if uuid is None:
        return None
    try:
        entity = scene.get_entity(uuid)
    except Exception:
        _logger.exception("Failed to resolve entity uuid=%s for undo command", uuid)
        raise
    if entity is None:
        _logger.warning("Entity uuid=%s not found while applying undo command", uuid)
        return None
    return entity


def _resolve_parent_transform(scene, parent_uuid: str | None) -> GeneralTransform3 | None:
    parent = _resolve_scene_entity(scene, parent_uuid)
    if parent is None:
        return None
    return parent.transform


def _resolve_command_entity(scene, uuid: str | None, command_text: str) -> Entity:
    entity = _resolve_scene_entity(scene, uuid)
    if entity is None:
        _logger.error("Failed to resolve entity uuid=%s while applying undo command '%s'", uuid, command_text)
        raise RuntimeError(f"Failed to resolve entity uuid={uuid}")
    return entity


def _resolve_command_transform(scene, uuid: str | None, command_text: str) -> GeneralTransform3:
    return _resolve_command_entity(scene, uuid, command_text).transform


def _resolve_command_component(
    scene,
    entity_uuid: str | None,
    type_name: str,
    command_text: str,
) -> TcComponentRef:
    entity = _resolve_command_entity(scene, entity_uuid, command_text)
    ref = entity.get_tc_component(type_name)
    if ref is None or not ref.valid:
        _logger.error(
            "Failed to resolve component '%s' on entity uuid=%s while applying undo command '%s'",
            type_name,
            entity_uuid,
            command_text,
        )
        raise RuntimeError(f"Failed to resolve component '{type_name}' on entity uuid={entity_uuid}")
    return ref


def _deserialize_entity_snapshot(
    scene,
    data: dict,
    parent_uuid: str | None,
    command_text: str,
    *,
    with_children: bool = False,
) -> Entity:
    payload = copy.deepcopy(data)
    if not with_children:
        payload.pop("children", None)
    # Restore the entire hierarchy before resolving component entity references.
    # The canonical native path also preserves component source IDs and typed data.
    entity = Entity.deserialize_hierarchy(payload, scene=scene)
    if entity is None or not entity.valid():
        name = data.get("name", "entity")
        _logger.error("Failed to restore entity '%s' while applying undo command '%s'", name, command_text)
        raise RuntimeError(f"Failed to restore entity '{name}'")

    parent_transform = _resolve_parent_transform(scene, parent_uuid)
    if parent_transform is not None:
        entity.transform.set_parent(parent_transform)
    return entity


def _remove_entity_tree(scene, entity: Entity) -> None:
    if entity.transform is not None:
        for child_transform in list(entity.transform.children):
            child = child_transform.entity
            if child is not None:
                _remove_entity_tree(scene, child)
    scene.remove(entity)


class SceneFieldCommand(UndoCommand):
    """Expose the explicit targets of a field edit to a derived scene."""

    def scene_field_edits(self) -> tuple[TcScene, dict[FieldAddress, Any]]:
        raise NotImplementedError


class TransformEditCommand(SceneFieldCommand):
    """
    Команда изменения положения, ориентации и масштаба сущности
    через TransformInspector.

    Ожидается, что transform принадлежит entity.
    Масштаб хранится внутри GeneralPose3.
    """

    def __init__(
        self,
        transform: GeneralTransform3,
        old_pose: GeneralPose3,
        new_pose: GeneralPose3,
        text: str = "Transform change",
    ) -> None:
        super().__init__(text)
        entity = _transform_entity(transform)
        self._scene = entity.scene if entity is not None else None
        self._entity_uuid = _entity_uuid(entity)
        self._transform = transform
        self._old_pose = _clone_pose(old_pose)
        self._new_pose = _clone_pose(new_pose)
        self._prefab_overrides = {}
        if entity is not None:
            for address in self.pose_edits(self._entity_uuid, self._old_pose, self._new_pose):
                kind = "quat" if address.field == "transform.rotation" else "vec3"
                capture = capture_entity_property(entity, address.field, kind)
                if capture is not None:
                    self._prefab_overrides[address.field] = capture

    @property
    def entity(self) -> Entity | None:
        if _entity_is_valid(_transform_entity(self._transform)):
            return _transform_entity(self._transform)
        if self._scene is None:
            return None
        return _resolve_scene_entity(self._scene, self._entity_uuid)

    def _current_transform(self) -> GeneralTransform3:
        if _entity_is_valid(_transform_entity(self._transform)):
            return self._transform
        if self._scene is None:
            _logger.error("TransformEditCommand has no scene for entity uuid=%s", self._entity_uuid)
            raise RuntimeError("TransformEditCommand has no scene")
        self._transform = _resolve_command_transform(self._scene, self._entity_uuid, self.text)
        return self._transform

    def _relocate(self, transform: GeneralTransform3, pose: GeneralPose3) -> None:
        # A prefab refresh may have updated inherited fields since the edit.
        if self._prefab_overrides:
            current = transform.local_pose()
            pose = GeneralPose3(
                lin=pose.lin if "transform.position" in self._prefab_overrides else current.lin,
                ang=pose.ang if "transform.rotation" in self._prefab_overrides else current.ang,
                scale=pose.scale if "transform.scale" in self._prefab_overrides else current.scale,
            )
        transform.relocate(pose)

    def _set_overrides(self) -> None:
        if self._prefab_overrides:
            values = self._override_values(self._new_pose)
            for field, capture in self._prefab_overrides.items():
                capture.set(values[field])

    def do(self) -> None:
        transform = self._current_transform()
        self._relocate(transform, self._new_pose)
        try:
            self._set_overrides()
        except Exception:
            _logger.exception("Failed to record prefab transform overrides")
            self._relocate(transform, self._old_pose)
            for capture in self._prefab_overrides.values():
                capture.restore()
            raise

    def undo(self) -> None:
        transform = self._current_transform()
        self._relocate(transform, self._old_pose)
        try:
            for capture in self._prefab_overrides.values():
                capture.restore()
        except Exception:
            _logger.exception("Failed to restore prefab transform override metadata")
            self._relocate(transform, self._new_pose)
            self._set_overrides()
            raise

    def scene_field_edits(self):
        return self._scene, self.pose_edits(self._entity_uuid, self._old_pose, self._new_pose)

    @staticmethod
    def pose_edits(uid: str, old_pose: GeneralPose3, new_pose: GeneralPose3) -> dict:
        before = TransformEditCommand._override_values(old_pose)
        after = TransformEditCommand._override_values(new_pose)
        changes = {}
        for field, new in after.items():
            old = before[field]
            if old == new:
                continue
            # The inspector round-trips the orientation via Euler angles even
            # when only X changed. Both signs describe the same quaternion.
            if field == "transform.rotation" and any(
                all(math.isclose(x, sign * y, rel_tol=0, abs_tol=1e-12) for x, y in zip(old, new, strict=True))
                for sign in (-1, 1)
            ):
                continue
            changes[FieldAddress(uid, None, field)] = new
        return changes

    @staticmethod
    def _override_values(pose) -> dict[str, list[float]]:
        # Entity transform overrides use the scene pose wire format, including
        # xyzw rotation. Native Vec3/Quat are not generic Python kind payloads;
        # the component inspect quat serializer has a separate wxyz contract.
        return {
            "transform.position": [pose.lin.x, pose.lin.y, pose.lin.z],
            "transform.rotation": [pose.ang.x, pose.ang.y, pose.ang.z, pose.ang.w],
            "transform.scale": [pose.scale.x, pose.scale.y, pose.scale.z],
        }

    def merge_with(self, other: UndoCommand) -> bool:
        """
        Склеивает серию мелких правок в одну команду.

        Старое состояние остаётся состоянием до первого изменения,
        новое состояние — после последнего изменения.
        """
        if not isinstance(other, TransformEditCommand):
            return False
        if other._entity_uuid != self._entity_uuid or not _same_scene(self._scene, other._scene):
            return False

        # Undo needs the first pre-edit snapshot of each touched field.
        for field, capture in other._prefab_overrides.items():
            self._prefab_overrides.setdefault(field, capture)
        self._new_pose = _clone_pose(other._new_pose)
        return True


class ComponentFieldEditCommand(SceneFieldCommand):
    """
    Команда изменения значения одного поля компонента через инспектор.

    Работает с объектом InspectField, который сам знает,
    как читать и записывать значение в компонент.
    """

    def __init__(
        self,
        component: Component,
        field: InspectField,
        old_value: Any,
        new_value: Any,
        text: str = "Component field change",
    ) -> None:
        super().__init__(text)
        entity = _component_entity(component)
        self._scene = entity.scene if entity is not None else None
        self._entity_uuid = _entity_uuid(entity)
        self._component_type_name = _component_type_name(component)
        _require_editable_component_type(self._component_type_name)
        self._component = component
        self._field = field
        self._old_value = _clone_value(old_value)
        self._new_value = _clone_value(new_value)
        self._prefab_override = capture_component_property(
            component, field.path or "", field.kind)

    def _current_component(self) -> Component | TcComponentRef:
        if self._scene is not None:
            self._component = _resolve_command_component(
                self._scene,
                self._entity_uuid,
                self._component_type_name,
                self.text,
            )
            return self._component
        if isinstance(self._component, TcComponentRef) and self._component.valid:
            return self._component
        if isinstance(self._component, Component) and _entity_is_valid(self._component.entity):
            return self._component
        if self._scene is None:
            _logger.error(
                "ComponentFieldEditCommand has no scene for entity uuid=%s component=%s",
                self._entity_uuid,
                self._component_type_name,
            )
            raise RuntimeError("ComponentFieldEditCommand has no scene")
        raise RuntimeError("ComponentFieldEditCommand has no live component")

    def scene_field_edits(self):
        key = FieldAddress(self._entity_uuid, self._component_type_name, self._field.path)
        return self._scene, {key: self._new_value}

    def do(self) -> None:
        # При каждом применении берём копию, чтобы не делиться
        # внутренними массивами между командой и объектом.
        component = self._current_component()
        self._field.set_value(component, _clone_value(self._new_value))
        if self._prefab_override is None:
            return
        try:
            self._prefab_override.set(self._new_value)
        except Exception:
            _logger.exception("Failed to record prefab component field override")
            self._field.set_value(component, _clone_value(self._old_value))
            self._prefab_override.restore()
            raise

    def undo(self) -> None:
        component = self._current_component()
        self._field.set_value(component, _clone_value(self._old_value))
        if self._prefab_override is None:
            return
        try:
            self._prefab_override.restore()
        except Exception:
            _logger.exception("Failed to restore prefab component field override metadata")
            self._field.set_value(component, _clone_value(self._new_value))
            self._prefab_override.set(self._new_value)
            raise

    def merge_with(self, other: UndoCommand) -> bool:
        """
        Склейка последовательных правок одного и того же поля
        одного и того же компонента.
        """
        if not isinstance(other, ComponentFieldEditCommand):
            return False
        if other._entity_uuid != self._entity_uuid or not _same_scene(self._scene, other._scene):
            return False
        if other._component_type_name != self._component_type_name:
            return False
        if other._field is not self._field:
            return False

        self._new_value = _clone_value(other._new_value)
        return True


def _component_by_source_type(entity: Entity, type_name: str) -> TcComponentRef | None:
    return next((ref for ref in entity.tc_components if ref.source_type == type_name), None)


def _add_command_component(
    entity: Entity, type_name: str, data: dict | None, source_id: str,
) -> TcComponentRef:
    if _component_by_source_type(entity, type_name) is not None:
        _logger.error("Entity '%s' already has component '%s'", entity.uuid, type_name)
        raise ValueError(f"entity '{entity.uuid}' already has component '{type_name}'")
    if not source_id:
        return entity.add_component_by_name(type_name)
    # Restore the same serialized type, even if its module is currently unloaded.
    record = {"type": type_name, "source_id": source_id, "data": data}
    Entity.deserialize_components(entity, {"components": [record]}, scene=entity.scene)
    ref = _component_by_source_type(entity, type_name)
    if ref is None or ref.source_id != source_id:
        _logger.error("Failed to restore component '%s' on entity '%s'", type_name, entity.uuid)
        raise RuntimeError(f"cannot restore '{type_name}'")
    return ref


class SceneStructureEdit(UndoCommand):
    """Translate a live command to its document equivalent before any mutation."""

    @property
    def scene(self) -> TcScene:
        return self._scene

    def document_command(self, session) -> UndoCommand:
        raise NotImplementedError


class AddComponentCommand(SceneStructureEdit):
    """
    Добавление компонента к сущности.

    Работает через TcComponentRef - не требует Python wrapper.
    Хранит type_name и сериализованные данные для redo.
    """

    def __init__(
        self,
        entity: Entity,
        type_name: str,
        text: str = "Add component",
    ) -> None:
        super().__init__(text)
        _require_editable_component_type(type_name)
        self._entity = entity
        self._scene = entity.scene
        self._entity_uuid = _entity_uuid(entity)
        self._type_name = type_name
        self._added: dict[str, str] = {}
        self._restore: list[dict] = []

    @property
    def entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def _added_refs(self) -> list[TcComponentRef]:
        entity = self.entity
        refs = []
        for name, source_id in self._added.items():
            ref = _component_by_source_type(entity, name)
            if ref is None or ref.source_id != source_id:
                _logger.error("Added component '%s' no longer matches entity '%s'", name, entity.uuid)
                raise RuntimeError(f"cannot undo addition of '{name}'")
            refs.append(ref)
        return refs

    def added_components(self) -> list[dict]:
        return [ref.serialize() for ref in self._added_refs()]

    def document_command(self, session) -> UndoCommand:
        if (self._entity_uuid, self._type_name) in session.view.document.components:
            raise ValueError(f"duplicate component {self._entity_uuid} / {self._type_name}")
        return session.addition_action(self)

    def do(self) -> None:
        entity = self.entity
        existing = {ref.source_type for ref in entity.tc_components}
        try:
            if self._restore:
                for record in self._restore:
                    _add_command_component(entity, record["type"], record["data"], record["source_id"])
            else:
                _add_command_component(entity, self._type_name, None, "")
        except Exception:
            _logger.exception("Failed to add '%s' on '%s'", self._type_name, entity.uuid)
            for ref in reversed(list(entity.tc_components)):
                if ref.source_type not in existing:
                    entity.remove_component_ref(ref)
            raise
        # The registry can create required components before the requested one.
        self._added = {ref.source_type: ref.source_id for ref in entity.tc_components
                       if ref.source_type not in existing}

    def discard(self) -> None:
        for ref in reversed(self._added_refs()):
            self.entity.remove_component_ref(ref)

    def undo(self) -> None:
        self._restore = self.added_components()
        self.discard()


class RemoveComponentCommand(SceneStructureEdit):
    """
    Удаление компонента из сущности.

    Работает через TcComponentRef - не требует Python wrapper.
    Хранит type_name и сериализованные данные для undo.
    """

    def __init__(
        self,
        entity: Entity,
        type_name: str,
        text: str = "Remove component",
    ) -> None:
        super().__init__(text)
        _require_editable_component_type(type_name)
        self._entity = entity
        self._scene = entity.scene
        self._entity_uuid = _entity_uuid(entity)
        self._type_name = type_name
        self._data: dict | None = None
        existing = _component_by_source_type(entity, type_name)
        if existing is None:
            _logger.error("Entity '%s' has no component '%s' to remove", entity.uuid, type_name)
            raise ValueError(f"entity '{entity.uuid}' has no component '{type_name}'")
        self._source_id = existing.source_id
        self._prefab_suppression = capture_component_suppression(existing)

    def document_command(self, session) -> UndoCommand:
        record = session.view.document.components.get((self._entity_uuid, self._type_name))
        if not record or record.get("source_id") != self._source_id:
            raise ValueError(f"Missing or replaced component {self._type_name}")
        return session.delete_action(self._entity_uuid, self._type_name)

    def _current_entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def do(self) -> None:
        entity = self._current_entity()
        ref = _component_by_source_type(entity, self._type_name)
        if ref is None or ref.source_id != self._source_id:
            _logger.error("Component '%s' no longer matches entity '%s'", self._type_name, entity.uuid)
            raise RuntimeError(f"cannot remove '{self._type_name}'")
        self._data = ref.serialize_data()
        if self._prefab_suppression is not None:
            suppress_component(self._prefab_suppression)
        try:
            entity.remove_component_ref(ref)
        except Exception:
            _logger.exception("Failed to remove component '%s'", self._type_name)
            if self._prefab_suppression is not None:
                self._prefab_suppression.restore()
            raise

    def undo(self) -> None:
        entity = self._current_entity()
        ref = _add_command_component(entity, self._type_name, self._data, self._source_id)
        if self._prefab_suppression is not None:
            try:
                self._prefab_suppression.state.rebind_component_mapping(
                    self._prefab_suppression.source_id, entity)
                self._prefab_suppression.restore()
            except Exception:
                _logger.exception("Failed to restore prefab component suppression metadata")
                entity.remove_component_ref(ref)
                raise


class EntityPropertyEditCommand(SceneFieldCommand):
    """Команда изменения простых свойств entity."""

    def __init__(
        self,
        entity: Entity,
        property_name: str,
        old_value: Any,
        new_value: Any,
        text: str | None = None,
    ) -> None:
        if text is None:
            text = f"Edit entity {property_name}"
        super().__init__(text)
        self._entity = entity
        self._scene = entity.scene
        self._entity_uuid = _entity_uuid(entity)
        self._property_name = property_name
        self._old_value = old_value
        self._new_value = new_value
        kinds = {
            "name": "string",
            "layer": "uint64",
            "flags": "uint64",
            "visible": "bool",
        }
        self._prefab_override = capture_entity_property(
            entity, property_name, kinds[property_name]) if property_name in kinds else None

    def _current_entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def _apply(self, value: Any) -> None:
        entity = self._current_entity()
        if self._property_name == "name":
            entity.name = str(value)
            return
        if self._property_name == "layer":
            entity.layer = int(value)
            return
        if self._property_name == "flags":
            entity.flags = int(value)
            return
        if self._property_name == "visible":
            entity.visible = bool(value)
            return
        _logger.error("Unsupported entity property for undo command: %s", self._property_name)
        raise RuntimeError(f"Unsupported entity property: {self._property_name}")

    def scene_field_edits(self):
        value = f"0x{self._new_value:016x}" if self._property_name == "flags" else self._new_value
        return self._scene, {FieldAddress(self._entity_uuid, None, self._property_name): value}

    def do(self) -> None:
        self._apply(self._new_value)
        if self._prefab_override is not None:
            try:
                self._prefab_override.set(self._new_value)
            except Exception:
                _logger.exception("Failed to record prefab entity property override")
                self._apply(self._old_value)
                self._prefab_override.restore()
                raise

    def undo(self) -> None:
        self._apply(self._old_value)
        if self._prefab_override is not None:
            try:
                self._prefab_override.restore()
            except Exception:
                _logger.exception("Failed to restore prefab entity property metadata")
                self._apply(self._new_value)
                self._prefab_override.set(self._new_value)
                raise

    def merge_with(self, other: UndoCommand) -> bool:
        if not isinstance(other, EntityPropertyEditCommand):
            return False
        if other._entity_uuid != self._entity_uuid or not _same_scene(self._scene, other._scene):
            return False
        if other._property_name != self._property_name:
            return False
        self._new_value = other._new_value
        return True


class RecursiveLayerChangeCommand(UndoCommand):
    """Команда изменения слоя у набора entity."""

    def __init__(
        self,
        entities_and_old_layers: list[tuple[Entity, int]],
        new_layer: int,
        text: str = "Apply layer to descendants",
    ) -> None:
        super().__init__(text)
        self._items = [
            (entity, entity.scene, _entity_uuid(entity), int(old_layer))
            for entity, old_layer in entities_and_old_layers
        ]
        self._new_layer = int(new_layer)
        self._prefab_overrides = [
            capture_entity_property(entity, "layer", "uint64")
            for entity, _scene, _uuid, _old_layer in self._items
        ]

    def _apply(self, use_new_layer: bool) -> None:
        applied: list[tuple[Entity, int, object | None]] = []
        for item_index, (entity, scene, entity_uuid, old_layer) in enumerate(self._items):
            current = entity
            if not _entity_is_valid(current):
                current = _resolve_command_entity(scene, entity_uuid, self.text)
            previous_live = int(current.layer)
            override = self._prefab_overrides[item_index]
            current.layer = self._new_layer if use_new_layer else old_layer
            try:
                if override is not None:
                    if use_new_layer:
                        override.set(self._new_layer)
                    else:
                        override.restore()
            except Exception:
                _logger.exception("Failed to update recursive prefab layer override")
                current.layer = previous_live
                for applied_entity, applied_layer, applied_override in reversed(applied):
                    applied_entity.layer = applied_layer
                    if applied_override is not None:
                        if use_new_layer:
                            applied_override.restore()
                        else:
                            applied_override.set(self._new_layer)
                raise
            applied.append((current, previous_live, override))

    def do(self) -> None:
        self._apply(True)

    def undo(self) -> None:
        self._apply(False)


class AddSoAComponentCommand(UndoCommand):
    """Команда добавления SoA component по имени типа."""

    def __init__(
        self,
        entity: Entity,
        soa_name: str,
        text: str = "Add SoA component",
    ) -> None:
        super().__init__(text)
        self._entity = entity
        self._scene = entity.scene
        self._entity_uuid = _entity_uuid(entity)
        self._soa_name = soa_name

    def _current_entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def do(self) -> None:
        entity = self._current_entity()
        if self._soa_name in entity.soa_component_names:
            _logger.error("Entity '%s' already has SoA component '%s'", entity.uuid, self._soa_name)
            raise ValueError(f"entity '{entity.uuid}' already has SoA component '{self._soa_name}'")
        entity.add_soa_by_name(self._soa_name)

    def undo(self) -> None:
        entity = self._current_entity()
        if self._soa_name not in entity.soa_component_names:
            return
        entity.remove_soa_by_name(self._soa_name)


class RemoveSoAComponentCommand(UndoCommand):
    """Команда удаления SoA component по имени типа."""

    def __init__(
        self,
        entity: Entity,
        soa_name: str,
        text: str = "Remove SoA component",
    ) -> None:
        super().__init__(text)
        self._entity = entity
        self._scene = entity.scene
        self._entity_uuid = _entity_uuid(entity)
        self._soa_name = soa_name

    def _current_entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def do(self) -> None:
        entity = self._current_entity()
        if self._soa_name not in entity.soa_component_names:
            return
        entity.remove_soa_by_name(self._soa_name)

    def undo(self) -> None:
        entity = self._current_entity()
        if self._soa_name in entity.soa_component_names:
            return
        entity.add_soa_by_name(self._soa_name)


class ScenePropertyEditCommand(SceneFieldCommand):
    """Команда изменения сериализуемого свойства сцены."""

    def __init__(
        self,
        scene,
        property_name: str,
        old_value: Any,
        new_value: Any,
        text: str | None = None,
    ) -> None:
        if property_name not in _SCENE_PROPERTIES:
            _logger.error("Unsupported scene property: %s", property_name)
            raise RuntimeError(f"Unsupported scene property: {property_name}")
        if text is None:
            text = f"Edit scene {property_name}"
        super().__init__(text)
        self._scene = scene
        self._property_name = property_name
        self._old_value = _clone_value(old_value)
        self._new_value = _clone_value(new_value)

    def scene_field_edits(self):
        return self._scene, {FieldAddress("", None, self._property_name): self._new_value}

    def do(self) -> None:
        _set_scene_property(self._scene, self._property_name, self._new_value)

    def undo(self) -> None:
        _set_scene_property(self._scene, self._property_name, self._old_value)

    def merge_with(self, other: UndoCommand) -> bool:
        if not isinstance(other, ScenePropertyEditCommand):
            return False
        if not _same_scene(self._scene, other._scene):
            return False
        if other._property_name != self._property_name:
            return False
        self._new_value = _clone_value(other._new_value)
        return True


class SkyboxTypeEditCommand(ScenePropertyEditCommand):
    """Команда изменения skybox type."""

    def __init__(
        self,
        scene,
        old_type: str,
        new_type: str,
        text: str = "Edit skybox type",
    ) -> None:
        super().__init__(scene, "skybox_type", old_type, new_type, text)


class AddEntityCommand(SceneStructureEdit):
    """
    Добавление сущности вместе с её потомками в сцену.

    В do() сущность добавляется, в undo() — удаляется.
    """

    def __init__(
        self,
        scene,
        entity: Entity,
        parent_transform: GeneralTransform3 | None = None,
        text: str = "Add entity",
    ) -> None:
        super().__init__(text)
        self._scene = scene
        self._entity = entity
        self._entity_uuid = _entity_uuid(entity)
        effective_parent_transform = parent_transform
        if effective_parent_transform is None:
            effective_parent_transform = entity.transform.parent
        self._parent_uuid = _transform_entity_uuid(effective_parent_transform)
        self._serialized_data = _snapshot_entity(entity)

    def document_command(self, session) -> UndoCommand:
        if self._entity_uuid in session.view.document.entities:
            raise ValueError(f"Cannot add an existing entity {self._entity_uuid}")
        return session.addition_action(self)

    @property
    def entity(self) -> Entity | None:
        return self._entity

    @property
    def parent_entity(self) -> Entity | None:
        return _resolve_scene_entity(self._scene, self._parent_uuid)

    def do(self) -> None:
        if _entity_is_valid(self._entity):
            parent_transform = _resolve_parent_transform(self._scene, self._parent_uuid)
            if parent_transform is not None:
                self._entity.transform.set_parent(parent_transform)
            self._entity = self._scene.add(self._entity)
        else:
            self._entity = _deserialize_entity_snapshot(
                self._scene,
                self._serialized_data,
                self._parent_uuid,
                self.text,
                with_children=True,
            )
        self._entity_uuid = _entity_uuid(self._entity)

    def undo(self) -> None:
        entity = self._entity
        if not _entity_is_valid(entity):
            entity = _resolve_scene_entity(self._scene, self._entity_uuid)
        if entity is None:
            _logger.warning("AddEntityCommand.undo: entity uuid=%s is already absent", self._entity_uuid)
            return
        self._serialized_data = _snapshot_entity(entity)
        _remove_entity_tree(self._scene, entity)
        self._entity = None


class DeleteEntityCommand(SceneStructureEdit):
    """
    Удаление сущности из сцены.

    В do() сущность удаляется, в undo() — добавляется обратно.
    """

    def __init__(
        self,
        scene,
        entity: Entity,
        text: str = "Delete entity",
    ) -> None:
        super().__init__(text)
        self._scene = scene
        self._entity = entity
        self._entity_uuid = _entity_uuid(entity)
        self._parent_uuid = _transform_entity_uuid(entity.transform.parent)
        self._serialized_data = _snapshot_entity(entity)
        self._prefab_suppression = capture_entity_suppression(entity)

    def document_command(self, session) -> UndoCommand:
        if not _same_scene(session.scene, self._entity.scene):
            raise ValueError("Deletion belongs to another document")
        return session.delete_action(self._entity_uuid)

    @property
    def entity(self) -> Entity | None:
        return self._entity

    @property
    def parent_entity(self) -> Entity | None:
        return _resolve_scene_entity(self._scene, self._parent_uuid)

    def do(self) -> None:
        entity = self._entity
        if not _entity_is_valid(entity):
            entity = _resolve_scene_entity(self._scene, self._entity_uuid)
        if entity is None:
            _logger.warning("DeleteEntityCommand.do: entity uuid=%s is already absent", self._entity_uuid)
            return
        self._serialized_data = _snapshot_entity(entity)
        if self._prefab_suppression is not None:
            self._prefab_suppression.suppress()
        try:
            _remove_entity_tree(self._scene, entity)
        except Exception:
            _logger.exception("Failed to remove source-owned prefab entity")
            if self._prefab_suppression is not None:
                self._prefab_suppression.restore()
            raise
        self._entity = None

    def undo(self) -> None:
        self._entity = _deserialize_entity_snapshot(
            self._scene,
            self._serialized_data,
            self._parent_uuid,
            self.text,
            with_children=True,
        )
        self._entity_uuid = _entity_uuid(self._entity)
        if self._prefab_suppression is not None:
            try:
                self._prefab_suppression.rebind_restored_mappings(self._scene)
                self._prefab_suppression.restore()
            except Exception:
                _logger.exception("Failed to restore prefab entity suppression metadata")
                _remove_entity_tree(self._scene, self._entity)
                self._entity = None
                raise


class ReparentEntityCommand(SceneStructureEdit):
    """
    Перемещение сущности к другому родителю (drag-drop в SceneTree).

    В do() сущность перемещается к новому родителю,
    в undo() — возвращается к старому.

    Global pose сохраняется: local pose пересчитывается так,
    чтобы объект остался на том же месте в мире.
    """

    def __init__(
        self,
        entity: Entity,
        old_parent: GeneralTransform3 | None,
        new_parent: GeneralTransform3 | None,
        new_sibling_index: int | None = None,
        text: str | None = None,
    ) -> None:
        if text is None:
            old_name = old_parent.entity.name if old_parent and old_parent.entity else "root"
            new_name = new_parent.entity.name if new_parent and new_parent.entity else "root"
            text = f"Reparent '{entity.name}' from '{old_name}' to '{new_name}'"
        super().__init__(text)
        self._scene = entity.scene
        self._entity = entity
        self._entity_uuid = _entity_uuid(entity)
        self._old_parent_uuid = _transform_entity_uuid(old_parent)
        self._new_parent_uuid = _transform_entity_uuid(new_parent)
        self._parent_scene = new_parent.entity.scene if self._new_parent_uuid is not None else self._scene
        self._old_sibling_index = int(entity.sibling_index)
        self._new_sibling_index = new_sibling_index
        self._old_local_pose = _clone_pose(entity.transform.local_pose())
        self._new_local_pose: GeneralPose3 | None = None
        self._applied_new_sibling_index: int | None = None
        self._prefab_placement = capture_entity_placement(entity)

    def document_command(self, session) -> UndoCommand:
        if not _same_scene(session.scene, self._parent_scene):
            raise ValueError("Move belongs to another document")
        if session.view.parents.get(self._entity_uuid) != self._old_parent_uuid:
            raise ValueError("Parent changed before move")
        return session.move_entity_action(self._entity_uuid, self._new_parent_uuid, self._new_sibling_index)

    @property
    def entity(self) -> Entity | None:
        if _entity_is_valid(self._entity):
            return self._entity
        return _resolve_scene_entity(self._scene, self._entity_uuid)

    def _current_entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def do(self) -> None:
        entity = self._current_entity()
        new_parent = _resolve_parent_transform(self._scene, self._new_parent_uuid)
        entity.transform.reparent_preserve_world(new_parent)
        if self._new_local_pose is None:
            if self._new_sibling_index is not None:
                entity.sibling_index = self._new_sibling_index
            self._new_local_pose = _clone_pose(entity.transform.local_pose())
            self._applied_new_sibling_index = int(entity.sibling_index)
        else:
            entity.transform.relocate(self._new_local_pose)
            if self._applied_new_sibling_index is not None:
                entity.sibling_index = self._applied_new_sibling_index
        if self._prefab_placement is not None:
            try:
                place_entity_from_live_state(self._prefab_placement, entity)
            except Exception:
                _logger.exception("Failed to record prefab entity placement")
                entity.transform.set_parent(
                    _resolve_parent_transform(self._scene, self._old_parent_uuid))
                entity.sibling_index = self._old_sibling_index
                entity.transform.relocate(self._old_local_pose)
                self._new_local_pose = None
                self._applied_new_sibling_index = None
                self._prefab_placement.restore()
                raise

    def undo(self) -> None:
        entity = self._current_entity()
        rollback_local_pose = _clone_pose(entity.transform.local_pose())
        rollback_sibling_index = int(entity.sibling_index)
        entity.transform.set_parent(_resolve_parent_transform(self._scene, self._old_parent_uuid))
        entity.sibling_index = self._old_sibling_index
        entity.transform.relocate(self._old_local_pose)
        if self._prefab_placement is not None:
            try:
                self._prefab_placement.restore()
            except Exception:
                _logger.exception("Failed to restore prefab entity placement metadata")
                entity.transform.set_parent(
                    _resolve_parent_transform(self._scene, self._new_parent_uuid))
                entity.sibling_index = rollback_sibling_index
                entity.transform.relocate(rollback_local_pose)
                place_entity_from_live_state(self._prefab_placement, entity)
                raise


__all__ = [
    "TransformEditCommand",
    "ComponentFieldEditCommand",
    "AddComponentCommand",
    "RemoveComponentCommand",
    "EntityPropertyEditCommand",
    "RecursiveLayerChangeCommand",
    "AddSoAComponentCommand",
    "RemoveSoAComponentCommand",
    "ScenePropertyEditCommand",
    "SkyboxTypeEditCommand",
    "AddEntityCommand",
    "DeleteEntityCommand",
    "ReparentEntityCommand",
    "RenameEntityCommand",
    "DuplicateEntityCommand",
]


class RenameEntityCommand(SceneFieldCommand):
    """
    Переименование сущности.

    В do() устанавливается новое имя, в undo() — старое.
    """

    def __init__(
        self,
        entity: Entity,
        old_name: str,
        new_name: str,
        text: str | None = None,
    ) -> None:
        if text is None:
            text = f"Rename entity '{old_name}' to '{new_name}'"
        super().__init__(text)
        self._entity = entity
        self._scene = entity.scene
        self._entity_uuid = _entity_uuid(entity)
        self._old_name = old_name
        self._new_name = new_name
        self._prefab_override = capture_entity_property(entity, "name", "string")

    @property
    def entity(self) -> Entity | None:
        if _entity_is_valid(self._entity):
            return self._entity
        return _resolve_scene_entity(self._scene, self._entity_uuid)

    def _current_entity(self) -> Entity:
        if _entity_is_valid(self._entity):
            return self._entity
        self._entity = _resolve_command_entity(self._scene, self._entity_uuid, self.text)
        return self._entity

    def scene_field_edits(self):
        return self._scene, {FieldAddress(self._entity_uuid, None, "name"): self._new_name}

    def do(self) -> None:
        entity = self._current_entity()
        entity.name = self._new_name
        if self._prefab_override is not None:
            try:
                self._prefab_override.set(self._new_name)
            except Exception:
                _logger.exception("Failed to record prefab entity rename override")
                entity.name = self._old_name
                self._prefab_override.restore()
                raise

    def undo(self) -> None:
        entity = self._current_entity()
        entity.name = self._old_name
        if self._prefab_override is not None:
            try:
                self._prefab_override.restore()
            except Exception:
                _logger.exception("Failed to restore prefab entity rename metadata")
                entity.name = self._new_name
                self._prefab_override.set(self._new_name)
                raise

    def merge_with(self, other: UndoCommand) -> bool:
        """
        Склейка последовательных переименований одной и той же сущности.
        """
        if not isinstance(other, RenameEntityCommand):
            return False
        if other._entity_uuid != self._entity_uuid or not _same_scene(self._scene, other._scene):
            return False

        self._new_name = other._new_name
        self.text = other.text
        return True


class DuplicateEntityCommand(SceneStructureEdit):
    """
    Дублирование сущности.

    В do() создаётся копия через scene, в undo() — удаляется.
    """

    def __init__(
        self,
        scene,
        source_entity: Entity,
        text: str | None = None,
    ) -> None:
        if text is None:
            text = f"Duplicate '{source_entity.name}'"
        super().__init__(text)
        self._scene = scene
        self._source_name = source_entity.name
        self._parent_uuid = _transform_entity_uuid(source_entity.transform.parent)
        self._copy: Entity | None = None

        source_data = source_entity.serialize_hierarchy()
        clone_payload, uuid_remap = Entity.make_clone_payload(source_data, "_copy")
        self._serialized_data = Entity.remap_entity_refs(clone_payload, uuid_remap)

    def document_command(self, session) -> UndoCommand:
        return session.addition_action(self)

    @property
    def entity(self) -> Entity | None:
        """The duplicated entity (available after do())."""
        if self._copy is not None and not _entity_is_valid(self._copy):
            # Restoring a suppressed ancestor recreates the subtree with new handles.
            self._copy = _resolve_command_entity(self._scene, self._serialized_data["uuid"], self.text)
        return self._copy

    def do(self) -> None:
        parent = _resolve_scene_entity(self._scene, self._parent_uuid)
        self._copy = Entity.deserialize_hierarchy(
            copy.deepcopy(self._serialized_data),
            self._scene,
            parent,
        )
        if self._copy is None or not self._copy.valid():
            _logger.error("Failed to duplicate entity '%s' while applying undo command '%s'",
                          self._source_name, self.text)
            raise RuntimeError(f"Failed to duplicate entity '{self._source_name}'")

    def undo(self) -> None:
        entity = self.entity
        if entity is not None:
            _remove_entity_tree(self._scene, entity)
            self._copy = None
