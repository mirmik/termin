"""Toolkit-neutral production scene hierarchy state and actions."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import logging

from termin.editor_core.dialog_service import DialogService
from termin.editor_core.editor_commands import EntityPropertyEditCommand
from termin.editor_core.entity_operations import EntityOperations
from termin.editor_core.scene_document_view import DocumentEntity, SUPPRESSION_VALUES, Suppression
from termin.editor_core.undo_stack import UndoCommand
from termin.scene import Entity
from termin.scene.scene_overrides import FieldAddress


_logger = logging.getLogger(__name__)
_MODEL_EXTENSIONS = (".glb", ".gltf")
_EXTERNAL_EXTENSIONS = _MODEL_EXTENSIONS + (".prefab",)


@dataclass(frozen=True)
class SceneHierarchyNode:
    stable_id: str
    name: str
    parent_id: str | None
    visible: bool
    enabled: bool
    component_count: int
    suppression: Suppression | None = None

    @property
    def subtitle(self) -> str:
        state = []
        if self.suppression and self.suppression.label:
            state.append(self.suppression.label)
        if not self.visible:
            state.append("hidden")
        if not self.enabled:
            state.append("disabled")
        if self.component_count:
            state.append(f"{self.component_count} components")
        return ", ".join(state)


@dataclass(frozen=True)
class SceneHierarchySnapshot:
    nodes: tuple[SceneHierarchyNode, ...]
    selected_id: str | None
    expanded_ids: frozenset[str]
    revision: int

    @property
    def status(self) -> str:
        return f"Scene entities: {len(self.nodes)}"


@dataclass(frozen=True)
class SceneHierarchyAction:
    stable_id: str
    label: str
    enabled: bool = True


class SceneHierarchyController:
    def __init__(
        self,
        scene,
        *,
        undo_handler: Callable[[UndoCommand, bool], None],
        dialog_service: DialogService,
        on_object_selected: Callable[[object | None], None],
        request_viewport_update: Callable[[], None] | None = None,
        on_snapshot_changed: Callable[[SceneHierarchySnapshot], None] | None = None,
    ) -> None:
        self._scene = scene
        self._on_object_selected = on_object_selected
        self._request_viewport_update = request_viewport_update
        self._undo_handler = undo_handler
        self._dialog = dialog_service
        self._on_snapshot_changed = on_snapshot_changed
        self._expanded_ids: set[str] = set()
        self._selected_id: str | None = None
        self._document_provider = None
        self._entities: dict[str, Entity] = {}
        self._parents: dict[str, str | None] = {}
        self._hidden: dict[str, DocumentEntity] = {}
        self._nodes: tuple[SceneHierarchyNode, ...] = ()
        self._revision = 0
        self._ops = EntityOperations(
            scene=scene,
            undo_handler=undo_handler,
            dialog_service=dialog_service,
            view=self,
            request_viewport_update=request_viewport_update,
        )
        self.rebuild()

    @property
    def operations(self) -> EntityOperations:
        return self._ops

    def set_snapshot_changed_handler(
        self,
        handler: Callable[[SceneHierarchySnapshot], None] | None,
    ) -> None:
        self._on_snapshot_changed = handler

    def _publish(self, snapshot: SceneHierarchySnapshot) -> SceneHierarchySnapshot:
        if self._on_snapshot_changed is not None:
            self._on_snapshot_changed(snapshot)
        return snapshot

    def set_scene(self, scene) -> SceneHierarchySnapshot:
        self._scene = scene
        self._ops.set_scene(scene)
        self._selected_id = None
        self._expanded_ids.clear()
        return self.rebuild()

    def set_document_provider(self, provider) -> None:
        self._document_provider = provider
        self.rebuild()

    def _editing(self):
        return self._document_provider(self._scene) if self._document_provider else None

    def rebuild(self, select_obj: object | None = None) -> SceneHierarchySnapshot:
        previous = next((node.suppression for node in self._nodes if node.stable_id == self._selected_id), None)
        self._entities.clear()
        self._hidden.clear()
        nodes: list[SceneHierarchyNode] = []
        session = self._editing()
        if session is not None:
            view = session.view
            for uid, parent in view.parents.items():
                state = view.suppression(uid)
                node = view.document.entities[uid]
                if state.hidden:
                    self._hidden[uid] = DocumentEntity(session, uid)
                else:
                    entity = self._scene.get_entity(uid)
                    if entity is None:
                        continue
                    self._entities[uid] = entity
                nodes.append(SceneHierarchyNode(
                    uid, node.get("name") or "(unnamed)", parent, node.get("visible", True),
                    node.get("enabled", True), len(node.get("components", ())), state,
                ))
        elif self._scene is not None:
            self._append_entities(nodes, None, list(self._scene.root_entities))
        self._nodes = tuple(nodes)
        self._parents = {node.stable_id: node.parent_id for node in nodes}
        self._expanded_ids.intersection_update(self._parents)
        if self._selected_id not in self._parents:
            self._selected_id = None
        self._revision += 1
        if select_obj is not None:
            stable_id = self._entity_id(select_obj) if isinstance(select_obj, Entity) else None
            if stable_id in self._parents:
                return self.select_id(stable_id)
        current = next((node.suppression for node in nodes if node.stable_id == self._selected_id), None)
        if previous != current:
            return self.select_id(self._selected_id)
        return self._publish(self.snapshot())

    def _append_entities(
        self,
        nodes: list[SceneHierarchyNode],
        parent_id: str | None,
        entities: list[Entity],
    ) -> None:
        for entity in entities:
            stable_id = self._entity_id(entity)
            if stable_id is None:
                _logger.error("Scene hierarchy skipped entity without UUID: %s", entity.name)
                continue
            self._entities[stable_id] = entity
            nodes.append(
                SceneHierarchyNode(
                    stable_id=stable_id,
                    name=entity.name or "(unnamed)",
                    parent_id=parent_id,
                    visible=bool(entity.visible),
                    enabled=bool(entity.enabled),
                    component_count=len(entity.tc_components),
                )
            )
            children = [
                transform.entity
                for transform in entity.transform.children
                if transform.entity is not None
            ]
            self._append_entities(
                nodes,
                stable_id,
                children,
            )

    @staticmethod
    def _entity_id(entity: Entity | None) -> str | None:
        if entity is None or not entity.uuid:
            return None
        return entity.uuid

    def snapshot(self) -> SceneHierarchySnapshot:
        return SceneHierarchySnapshot(
            nodes=self._nodes,
            selected_id=self._selected_id,
            expanded_ids=frozenset(self._expanded_ids),
            revision=self._revision,
        )

    def entity_for_id(self, stable_id: str | None) -> Entity | None:
        return self._entities.get(stable_id) if stable_id is not None else None

    def select_id(self, stable_id: str | None) -> SceneHierarchySnapshot:
        if stable_id is not None and stable_id not in self._parents:
            _logger.error("Scene hierarchy selection references unknown entity: %s", stable_id)
            raise KeyError(stable_id)
        self._selected_id = stable_id
        self._expand_selected_ancestors()
        self._revision += 1
        self._on_object_selected(self._hidden.get(stable_id) or self.entity_for_id(stable_id))
        return self._publish(self.snapshot())

    def select_object(self, obj: object | None) -> SceneHierarchySnapshot:
        if not isinstance(obj, Entity):
            return self.select_id(None)
        stable_id = self._entity_id(obj)
        if stable_id not in self._parents:
            return self.rebuild(select_obj=obj)
        return self.select_id(stable_id)

    def _expand_selected_ancestors(self) -> None:
        parent = self._parents.get(self._selected_id)
        while parent is not None:
            self._expanded_ids.add(parent)
            parent = self._parents.get(parent)

    def set_expanded(self, stable_id: str, expanded: bool) -> SceneHierarchySnapshot:
        if stable_id not in self._parents:
            raise KeyError(stable_id)
        if expanded:
            self._expanded_ids.add(stable_id)
        else:
            self._expanded_ids.discard(stable_id)
        self._revision += 1
        return self._publish(self.snapshot())

    def collapse_all(self) -> SceneHierarchySnapshot:
        self._expanded_ids.clear()
        self._revision += 1
        return self._publish(self.snapshot())

    def get_expanded_entity_uuids(self) -> list[str]:
        return sorted(self._expanded_ids)

    def set_expanded_entity_uuids(self, uuids: list[str]) -> SceneHierarchySnapshot:
        self._expanded_ids = set(uuids).intersection(self._parents)
        self._revision += 1
        return self._publish(self.snapshot())

    def context_actions(self, stable_id: str | None) -> tuple[SceneHierarchyAction, ...]:
        entity = self.entity_for_id(stable_id)
        session = self._editing()
        if stable_id not in self._parents:
            return (SceneHierarchyAction("create-root", "Add Entity"),)
        actions = []
        if session is not None:
            state = session.view.suppression(stable_id)
            actions.extend(SceneHierarchyAction(*item) for item in state.actions())
            after = FieldAddress.after(stable_id)
            local = session.layer.owns(after)
            if local:
                actions.append(SceneHierarchyAction("delete", "Delete Local Entity"))
            parent_changed = not local and session.layer.contains(FieldAddress(stable_id, None, "parent"))
            if parent_changed or session.layer.contains(after):
                label = "Reset Placement and Pose" if parent_changed else "Reset Order"
                actions.append(SceneHierarchyAction("reset-placement", label))
        if entity is not None:
            actions.extend((
                SceneHierarchyAction("create-child", "Add Child Entity"),
                SceneHierarchyAction("rename", "Rename..."),
                SceneHierarchyAction("duplicate", "Duplicate"),
                SceneHierarchyAction("toggle-visible", "Hide" if entity.visible else "Show"),
            ))
            if session is None:
                actions.append(SceneHierarchyAction("delete", "Delete"))
        actions.append(SceneHierarchyAction("create-root", "Add Root Entity"))
        return tuple(actions)

    def execute_context_action(
        self,
        action_id: str,
        stable_id: str | None,
    ) -> SceneHierarchySnapshot:
        entity = self.entity_for_id(stable_id)
        session = self._editing()
        if action_id in SUPPRESSION_VALUES and stable_id in self._parents and session is not None:
            command = session.suppression_action(stable_id, None, SUPPRESSION_VALUES[action_id])
            self._undo_handler(command, False)
            return self.rebuild()
        if session is not None and stable_id in self._parents:
            if action_id == "delete":
                self._delete_document_entity(session, stable_id)
                return self.snapshot()
            if action_id == "reset-placement":
                self._undo_handler(session.reset_placement_action(stable_id), False)
                self.rebuild()
                return self.select_id(stable_id)
        if action_id == "create-root":
            self._ops.create_entity(None)
        elif action_id == "create-child" and entity is not None:
            self._ops.create_entity(entity)
        elif action_id == "rename" and entity is not None:
            self._ops.rename_entity(entity)
        elif action_id == "duplicate" and entity is not None:
            self._ops.duplicate_entity(entity)
        elif action_id == "delete" and entity is not None:
            self._ops.delete_entity(entity)
        elif action_id == "toggle-visible" and entity is not None:
            command = EntityPropertyEditCommand(
                entity,
                "visible",
                bool(entity.visible),
                not bool(entity.visible),
                text=f"{'Hide' if entity.visible else 'Show'} entity '{entity.name}'",
            )
            self._undo_handler(command, False)
            self.update_entity(entity)
            if self._request_viewport_update is not None:
                self._request_viewport_update()
        else:
            _logger.error("Invalid scene hierarchy action %s for %s", action_id, stable_id)
            raise ValueError(f"invalid scene hierarchy action: {action_id}")
        return self._publish(self.snapshot())

    def _delete_document_entity(self, session, uid: str) -> None:
        command = session.delete_action(uid)

        def apply(choice):
            if choice == "Delete" and self._editing() is session:
                self._undo_handler(command, False)
                self.rebuild()
                if self._request_viewport_update is not None:
                    self._request_viewport_update()

        view = session.view
        if not session.layer.owns(FieldAddress.after(uid)) or not view.siblings(uid):
            apply("Delete")
            return
        local, inherited = view.branch_ownership(uid)

        def names(items):
            return ", ".join(view.document.entities[item].get("name") or item for item in items)

        message = f"Delete local entities ({len(local)})?\n{names(local)}"
        if inherited:
            message += (f"\nSuppress inherited descendants ({len(inherited)})\n"
                        f"and detach them from deleted parents?\n{names(inherited)}")
        self._dialog.show_choice(
            title="Delete Local Branch", message=message, choices=["Delete", "Cancel"],
            default="Cancel", cancel="Cancel", on_result=apply,
        )

    def drop_entity(
        self,
        dragged_id: str,
        target_id: str | None,
        position: str,
    ) -> SceneHierarchySnapshot:
        if dragged_id not in self._parents:
            raise KeyError(dragged_id)
        if position not in ("root", "inside", "before", "after"):
            raise ValueError(f"invalid scene hierarchy drop position: {position}")
        if target_id is not None and target_id not in self._parents:
            raise ValueError(f"Unknown drop target {target_id}")
        if position == "root" or target_id is None:
            parent_id = None
        elif position == "inside":
            parent_id = target_id
        else:
            if target_id == dragged_id:
                return self.snapshot()
            parent_id = self._parents[target_id]
        cursor = parent_id
        while cursor is not None:
            if cursor == dragged_id:
                _logger.error("Scene hierarchy rejected cyclic drop of %s", dragged_id)
                raise ValueError("scene hierarchy drop would create a cycle")
            cursor = self._parents[cursor]

        sibling_ids = [uid for uid, parent in self._parents.items() if parent == parent_id]
        if dragged_id in sibling_ids:
            old_index = sibling_ids.index(dragged_id)
            sibling_ids.pop(old_index)
        else:
            old_index = None
        if position in ("before", "after") and target_id in sibling_ids:
            index = sibling_ids.index(target_id)
            if position == "after":
                index += 1
        else:
            index = len(sibling_ids)
        if index == old_index:
            return self.snapshot()
        session = self._editing()
        if session is not None:
            self._undo_handler(session.move_entity_action(dragged_id, parent_id, index), False)
            self.rebuild()
            if self._request_viewport_update is not None:
                self._request_viewport_update()
            return self.select_id(dragged_id)
        self._ops.reparent_entity(
            self.entity_for_id(dragged_id),
            self.entity_for_id(parent_id),
            sibling_index=index,
        )
        return self.snapshot()

    def can_drop_project_file(self, extension: str) -> bool:
        return extension.casefold() in _EXTERNAL_EXTENSIONS

    def drop_project_file(
        self,
        path: str,
        extension: str,
        target_id: str | None,
        position: str,
    ) -> SceneHierarchySnapshot:
        if target_id in self._hidden:
            raise ValueError("Cannot drop a file on a suppressed branch")
        normalized = extension.casefold()
        if not self.can_drop_project_file(normalized):
            raise ValueError(f"unsupported scene hierarchy file drop: {extension}")
        if position not in ("root", "inside", "before", "after"):
            raise ValueError(f"invalid scene hierarchy drop position: {position}")
        target = self.entity_for_id(target_id)
        if position == "inside":
            parent = target
        elif position in ("before", "after") and target is not None:
            parent_transform = target.transform.parent if target.transform is not None else None
            parent = parent_transform.entity if parent_transform is not None else None
        else:
            parent = None
        if normalized in _MODEL_EXTENSIONS:
            self._ops.drop_glb(path, parent)
        else:
            self._ops.drop_prefab(path, parent)
        return self.snapshot()

    # EntityOperations view surface. Rebuilding keeps every frontend projection consistent.
    def add_entity(self, entity: Entity) -> None:
        self.rebuild(select_obj=entity)

    def add_entity_hierarchy(self, entity: Entity) -> None:
        self.rebuild(select_obj=entity)

    def remove_entity(self, entity: Entity, select_parent: bool = True) -> None:
        parent = None
        if select_parent and entity.valid() and entity.transform is not None and entity.transform.parent:
            parent = entity.transform.parent.entity
        self.rebuild(select_obj=parent if select_parent else None)

    def move_entity(self, entity: Entity, new_parent: Entity | None) -> None:
        self.rebuild(select_obj=entity)

    def update_entity(self, entity: Entity) -> None:
        self.rebuild(select_obj=entity)


__all__ = [
    "SceneHierarchyAction",
    "SceneHierarchyController",
    "SceneHierarchyNode",
    "SceneHierarchySnapshot",
]
