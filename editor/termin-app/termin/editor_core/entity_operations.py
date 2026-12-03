"""Scene entity operations — UI-agnostic business logic.

All create/delete/rename/reparent/duplicate/drop flows live here. The native
scene-tree projection delegates to an EntityOperations instance.

The view provides a small surface:
    - add_entity(entity)
    - add_entity_hierarchy(entity)
    - remove_entity(entity, select_parent=True)
    - move_entity(entity, new_parent)
    - update_entity(entity)
    - select_object(obj | None)

EntityOperations calls these after pushing undo commands, so the view only
knows how to render tree state, not how to compute it.
"""
from __future__ import annotations

from pathlib import Path
from typing import Callable

from termin.base import log

from termin.editor_core.editor_commands import (
    AddEntityCommand,
    DeleteEntityCommand,
    DuplicateEntityCommand,
    RenameEntityCommand,
    ReparentEntityCommand,
)
from termin.editor_core.undo_stack import UndoCommand
from termin.editor_core.dialog_service import DialogService
from termin.geombase import GeneralPose3, Pose3, Vec3
from termin.kinematic.transform import Transform3
from termin.scene import Entity


class EntityOperations:
    def __init__(
        self,
        scene,
        undo_handler: Callable[[UndoCommand, bool], None],
        dialog_service: DialogService,
        view,
        request_viewport_update: Callable[[], None] | None = None,
    ):
        self._scene = scene
        self._undo_handler = undo_handler
        self._dialog = dialog_service
        self._view = view
        self._request_viewport_update = request_viewport_update

    def set_scene(self, scene) -> None:
        self._scene = scene

    # ------------------------------------------------------------------
    # Create
    # ------------------------------------------------------------------

    def create_entity(self, parent: Entity | None) -> None:
        if self._scene is None:
            return

        parent_transform: Transform3 | None = None
        if isinstance(parent, Entity):
            parent_transform = parent.transform

        name = self._unique_entity_name("entity")
        ent = self._scene.create_entity(name)
        if parent_transform is not None:
            ent.transform.set_parent(parent_transform)

        cmd = AddEntityCommand(self._scene, ent, parent_transform=None)
        self._undo_handler(cmd, False)

        self._view.add_entity(ent)
        self._notify_viewport()

    def _unique_entity_name(self, base: str) -> str:
        existing = {e.name for e in self._scene.entities}
        i = 1
        while f"{base}{i}" in existing:
            i += 1
        return f"{base}{i}"

    # ------------------------------------------------------------------
    # Rename
    # ------------------------------------------------------------------

    def rename_entity(self, entity: Entity) -> None:
        if not isinstance(entity, Entity):
            return
        self._dialog.show_input(
            title="Rename entity",
            message="Name:",
            default=entity.name or "",
            on_result=lambda new: self._on_rename_result(entity, new),
        )

    def _on_rename_result(self, entity: Entity, new_name: str | None) -> None:
        if new_name is None:
            return
        new_name = new_name.strip()
        old_name = entity.name or ""
        if not new_name or new_name == old_name:
            return

        cmd = RenameEntityCommand(entity, old_name, new_name)
        self._undo_handler(cmd, False)

        self._view.update_entity(entity)
        self._notify_viewport()

    # ------------------------------------------------------------------
    # Duplicate
    # ------------------------------------------------------------------

    def duplicate_entity(self, entity: Entity) -> None:
        if not isinstance(entity, Entity) or self._scene is None:
            return

        cmd = DuplicateEntityCommand(self._scene, entity)
        self._undo_handler(cmd, False)

        copy = cmd.entity
        if copy is not None:
            self._view.add_entity_hierarchy(copy)

        self._notify_viewport()

    # ------------------------------------------------------------------
    # Delete
    # ------------------------------------------------------------------

    def delete_entity(self, entity: Entity) -> None:
        if not isinstance(entity, Entity):
            return

        children = list(entity.transform.children) if entity.transform else []
        if not children:
            self._delete_with_children(entity)
            return

        self._dialog.show_choice(
            title="Delete Entity",
            message=f"Entity '{entity.name}' has {len(children)} child(ren).",
            choices=["Delete With Children", "Delete Only This", "Cancel"],
            default="Delete With Children",
            cancel="Cancel",
            on_result=lambda choice: self._on_delete_choice(entity, choice),
        )

    def _on_delete_choice(self, entity: Entity, choice: str | None) -> None:
        if choice == "Delete With Children":
            self._delete_with_children(entity)
        elif choice == "Delete Only This":
            self._delete_only_this(entity)

    def _delete_with_children(self, entity: Entity) -> None:
        parent_ent = None
        if entity.transform and entity.transform.parent:
            parent_ent = entity.transform.parent.entity

        cmd = DeleteEntityCommand(self._scene, entity)
        self._undo_handler(cmd, False)
        self._view.remove_entity(entity, select_parent=False)

        if parent_ent is not None:
            self._view.select_object(parent_ent)

        self._notify_viewport()

    def _delete_only_this(self, entity: Entity) -> None:
        parent_transform = entity.transform.parent if entity.transform else None
        parent_entity = parent_transform.entity if parent_transform else None

        if entity.transform is not None:
            for child_transform in list(entity.transform.children):
                child_entity = child_transform.entity
                if child_entity is None:
                    continue
                cmd = ReparentEntityCommand(child_entity, entity.transform, parent_transform)
                self._undo_handler(cmd, False)
                self._view.move_entity(child_entity, parent_entity)

        cmd = DeleteEntityCommand(self._scene, entity)
        self._undo_handler(cmd, False)
        self._view.remove_entity(entity, select_parent=False)

        if parent_entity is not None:
            self._view.select_object(parent_entity)

        self._notify_viewport()

    # ------------------------------------------------------------------
    # Reparent
    # ------------------------------------------------------------------

    def reparent_entity(
        self,
        entity: Entity,
        new_parent: Entity | None,
        *,
        sibling_index: int | None = None,
    ) -> None:
        if not isinstance(entity, Entity):
            return

        old_parent_t = entity.transform.parent if entity.transform else None
        new_parent_t = new_parent.transform if new_parent else None

        if old_parent_t is new_parent_t and (
            sibling_index is None or sibling_index == entity.sibling_index
        ):
            return

        cmd = ReparentEntityCommand(
            entity,
            old_parent_t,
            new_parent_t,
            new_sibling_index=sibling_index,
        )
        self._undo_handler(cmd, False)

        self._view.move_entity(entity, new_parent)
        self._notify_viewport()

    # ------------------------------------------------------------------
    # Drops from project browser
    # ------------------------------------------------------------------

    def drop_prefab(self, prefab_path: str, parent: Entity | None) -> None:
        from termin.editor_core.resource_manager import ResourceManager

        rm = ResourceManager.instance()
        prefab_name = Path(prefab_path).stem
        parent_transform = parent.transform if parent else None

        entity = rm.instantiate_prefab(
            prefab_name,
            scene=self._scene,
            parent=parent_transform,
        )
        if entity is None:
            log.error(f"Failed to instantiate prefab: {prefab_name}")
            self._dialog.show_error("Prefab", f"Failed to instantiate prefab: {prefab_name}")
            return

        cmd = AddEntityCommand(self._scene, entity, parent_transform=None)
        self._undo_handler(cmd, False)
        self._view.add_entity_hierarchy(entity)
        self._notify_viewport()

    def drop_glb(
        self,
        glb_path: str,
        parent: Entity | None,
        world_position: Vec3 | None = None,
    ) -> None:
        from termin.glb_adapters.instantiator import instantiate_glb
        from termin.editor_core.resource_manager import ResourceManager

        rm = ResourceManager.instance()
        glb_name = Path(glb_path).stem
        glb_asset = rm.get_runtime_asset("glb", glb_name)

        if glb_asset is None:
            log.error(f"GLBAsset '{glb_name}' not found in ResourceManager")
            self._dialog.show_error("GLB", f"GLBAsset '{glb_name}' not found")
            return

        try:
            result = instantiate_glb(glb_asset, scene=self._scene)
        except Exception as e:
            log.error(f"Failed to load GLB: {e}")
            self._dialog.show_error("GLB", f"Failed to load GLB: {e}")
            return

        entity = result.entity
        if world_position is not None and parent is None:
            pose = entity.transform.local_pose()
            entity.transform.relocate(GeneralPose3(
                ang=pose.ang.copy(),
                lin=world_position,
                scale=pose.scale.copy(),
            ))
        parent_transform = parent.transform if parent else None
        cmd = AddEntityCommand(self._scene, entity, parent_transform=parent_transform)
        self._undo_handler(cmd, False)
        self._view.add_entity_hierarchy(entity)
        self._notify_viewport()

    def drop_sprite(self, sprite_path: str, pose: Pose3) -> bool:
        from termin.render_components import SpriteRenderer2D, TcSpriteAsset
        from termin_assets import get_uuid_from_spec

        if self._scene is None:
            log.error("[EntityOperations] Cannot place a sprite without a scene")
            return False
        uuid = get_uuid_from_spec(sprite_path)
        if uuid is None or not TcSpriteAsset.from_uuid(uuid).is_loaded:
            log.error(f"[EntityOperations] Sprite asset is unavailable: {sprite_path}")
            self._dialog.show_error("Sprite", f"Sprite asset is unavailable: {Path(sprite_path).name}")
            return False
        renderer = SpriteRenderer2D()
        renderer.sprite_uuid = uuid
        self._place_planar_asset(sprite_path, pose, renderer, "Place sprite")
        return True

    def drop_tile_map(self, map_path: str, pose: Pose3) -> bool:
        from termin.render_components import TcTileMapAsset, TileMapRenderer2D
        from termin_assets import get_uuid_from_spec

        if self._scene is None:
            log.error("[EntityOperations] Cannot place a tile map without a scene")
            return False
        uuid = get_uuid_from_spec(map_path)
        if uuid is None or not TcTileMapAsset.from_uuid(uuid).is_loaded:
            log.error(f"[EntityOperations] Tile map asset is unavailable: {map_path}")
            self._dialog.show_error("Tile Map", f"Tile map asset is unavailable: {Path(map_path).name}")
            return False
        renderer = TileMapRenderer2D()
        renderer.tilemap_uuid = uuid
        entity = self._place_planar_asset(map_path, pose, renderer, "Place tile map")
        self._view.select_object(entity)
        return True

    def _place_planar_asset(self, path: str, pose: Pose3, renderer, label: str) -> Entity:
        entity = self._scene.create_entity(self._unique_entity_name(Path(path).stem))
        entity.transform.set_global_pose(pose)
        entity.add_component(renderer)
        self._undo_handler(AddEntityCommand(self._scene, entity, text=label), False)
        self._view.add_entity(entity)
        self._notify_viewport()
        return entity

    # ------------------------------------------------------------------
    # Internal
    # ------------------------------------------------------------------

    def _notify_viewport(self) -> None:
        if self._request_viewport_update is not None:
            self._request_viewport_update()
