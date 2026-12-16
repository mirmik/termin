"""PrefabAsset - asset for reusable entity hierarchies."""

from __future__ import annotations

import uuid as uuid_module
from collections.abc import Iterable
from pathlib import Path
from typing import TYPE_CHECKING, Protocol
from weakref import WeakValueDictionary

from termin.base import log
from termin_assets import DataAsset

if TYPE_CHECKING:
    from termin.scene import Entity, GeneralTransform3, TcScene


class PrefabSceneOwner(Protocol):
    def refresh_prefab(self, asset: PrefabAsset) -> None: ...


# TcScene wrappers may differ for the same native scene. Only look up handles
# supplied by the caller, including their generation, and never keep owners alive.
_owners: WeakValueDictionary[tuple[int, int], PrefabSceneOwner] = WeakValueDictionary()


def _scene_key(scene: TcScene) -> tuple[int, int]:
    handle = scene.scene_handle()
    return handle.index, handle.generation


def bind_prefab_scene_owner(scene: TcScene, owner: PrefabSceneOwner) -> None:
    """Route updates of this projection through its source document."""
    _owners[_scene_key(scene)] = owner


def is_prefab_projection(scene: TcScene) -> bool:
    """A copy of this scene also needs protection against direct reconciliation."""
    return _scene_key(scene) in _owners


def _check_reconcile_target(scene: TcScene) -> None:
    """Guard both direct calls on PrefabInstanceState and PrefabAsset.apply_to_instance."""
    if is_prefab_projection(scene):
        message = "Cannot reconcile a scene projection directly. Use apply_to_scenes instead."
        log.error(f"[PrefabAsset] {message}")
        raise ValueError(message)


class PrefabAsset(DataAsset[dict]):
    """Asset for .prefab files."""

    VERSION = "3.0"
    _uses_binary = False

    def __init__(
        self,
        data: dict | None = None,
        name: str = "prefab",
        source_path: Path | str | None = None,
        uuid: str | None = None,
    ):
        super().__init__(data=data, name=name, source_path=source_path, uuid=uuid)

    @property
    def root_data(self) -> dict | None:
        """Get serialized root entity data."""
        if self._data is None:
            return None
        return self._data.get("root")

    @property
    def format_version(self) -> str:
        """File format version. Asset.version tracks changes to the content."""
        if self._data is None:
            return self.VERSION
        return self._data.get("version", "1.0")

    def instantiate(
        self,
        scene: "TcScene | None" = None,
        parent: "GeneralTransform3 | None" = None,
        position: tuple[float, float, float] | None = None,
        name: str | None = None,
        *,
        placement_key: str | None = None,
        placement_namespace: str | None = None,
    ) -> "Entity":
        """Create an instance with an optional stable key in the scene or supplied namespace."""
        self.ensure_loaded()

        root_data = self.root_data
        if root_data is None:
            raise ValueError(f"Prefab '{self.name}' has no root data")

        parent_entity = parent.entity if parent is not None else None
        target_scene = scene
        if target_scene is None and parent_entity is not None:
            target_scene = parent_entity.scene
        if target_scene is None:
            raise ValueError(f"Prefab '{self.name}' requires an explicit target scene")

        from termin.prefab._prefab_native import instantiate_document
        from termin.prefab.persistence import document_from_data

        try:
            document = document_from_data(self._data)
            entity = instantiate_document(
                document,
                target_scene,
                parent_entity,
                name,
                position,
                placement_key=placement_key,
                placement_namespace=placement_namespace,
            )
        except Exception as exc:
            log.error(
                f"[PrefabAsset] Failed to instantiate prefab '{self.name}': {exc}",
                exc_info=True,
            )
            raise RuntimeError(f"Failed to instantiate prefab '{self.name}': {exc}") from exc

        return entity

    def update_from(self, other: "PrefabAsset") -> None:
        """Replace the asset. Scene owners decide which instances to refresh."""
        self.data = other.cached_data

    def apply_to_scenes(self, scenes: Iterable[TcScene]) -> None:
        """Refresh a snapshot of instances in the caller's scenes."""
        from termin.prefab._prefab_native import find_live_instances
        from termin.prefab.persistence import document_from_data

        if self._data is None:
            log.error(f"[PrefabAsset] Cannot update instances of unloaded prefab '{self.name}'")
            return

        document = document_from_data(self._data)
        # Reconciliation can add or remove instances. Collect every root
        # before running callbacks, including when a scene was supplied twice.
        instances = []
        owners = []
        seen = set()
        for scene in scenes:
            key = _scene_key(scene)
            if key in seen:
                continue
            seen.add(key)
            owner = _owners.get(key)
            if owner is None:
                instances.extend(find_live_instances(scene, self.uuid))
            else:
                # Even a fully suppressed branch belongs to the document.
                owners.append(owner)
        for owner in owners:
            owner.refresh_prefab(self)
        for entity in instances:
            if entity.valid():
                self._reconcile_instance(entity, document)

    def apply_to_instance(self, entity: "Entity"):
        """Reconcile source-owned structure and properties with stored intent."""
        from termin.prefab.persistence import document_from_data

        if self._data is None:
            log.error(f"[PrefabAsset] Cannot reconcile unloaded prefab '{self.name}'")
            return None
        return self._reconcile_instance(entity, document_from_data(self._data))

    def _reconcile_instance(self, entity: "Entity", document):
        """Run the native reconciler and report every retained failure."""
        from termin.prefab._prefab_native import PrefabInstanceState

        state = entity.get_component(PrefabInstanceState)
        if state is None:
            log.error(
                f"[PrefabAsset] Entity '{entity.name}' has no PrefabInstanceState"
            )
            return None

        result = state.reconcile(document)
        for failure in result.failures:
            log.error(
                "[PrefabAsset] Reconcile failed "
                f"({failure.phase.name}, {failure.error.name}) for "
                f"{failure.source_entity_id}/{failure.source_component_id}/"
                f"{failure.field_path}: {failure.message}"
            )
        return result

    def _parse_content(self, content: str) -> dict | None:
        """Parse JSON content into prefab data."""
        from termin.prefab._prefab_native import PrefabDocument

        document = PrefabDocument.from_json(content)
        data = document.data

        file_uuid = data.get("uuid")
        if file_uuid:
            self._adopt_uuid(file_uuid)
            self._has_uuid_in_spec = True

        return data

    def save_spec_file(self) -> bool:
        """Prefabs store UUID in the file itself, not in a spec sidecar."""
        return self.save_to_file()

    def save_to_file(self, path: str | Path | None = None) -> bool:
        """Save prefab data to a .prefab file."""
        if self._data is None:
            return False

        save_path = Path(path) if path else self._source_path
        if save_path is None:
            return False

        try:
            self._data["uuid"] = self.uuid
            self._data["version"] = self.VERSION
            from termin.prefab.persistence import atomic_write_document, document_from_data

            document = document_from_data(self._data)
            atomic_write_document(document, save_path)

            self._source_path = Path(save_path)
            self.mark_just_saved()
            return True
        except Exception:
            log.error(f"[PrefabAsset] Failed to save to {save_path}", exc_info=True)
            return False

    @classmethod
    def from_file(cls, path: str | Path, name: str | None = None) -> "PrefabAsset":
        """Create PrefabAsset from a .prefab file."""
        path = Path(path)

        from termin.prefab.persistence import load_document

        document = load_document(path)
        data = document.data

        return cls(
            data=data,
            name=name or path.stem,
            source_path=path,
            uuid=document.uuid,
        )

    @classmethod
    def from_entity(
        cls,
        entity: "Entity",
        name: str | None = None,
        source_path: str | Path | None = None,
    ) -> "PrefabAsset":
        """Create PrefabAsset from an existing Entity."""
        from termin.prefab._prefab_native import PrefabDocument

        asset_uuid = str(uuid_module.uuid4())
        document = PrefabDocument.capture(asset_uuid, entity)

        return cls(
            data=document.data,
            name=name or entity.name,
            source_path=source_path,
            uuid=asset_uuid,
        )

    def get_entity_count(self) -> int:
        """Count total entities in prefab hierarchy."""
        return self._count_entities(self.root_data) if self.root_data else 0

    def _count_entities(self, data: dict) -> int:
        """Recursively count entities."""
        count = 1
        for child in data.get("children", []):
            count += self._count_entities(child)
        return count

    def get_component_types(self) -> list[str]:
        """Get list of component types used in prefab."""
        types = set()
        self._collect_component_types(self.root_data, types)
        return sorted(types)

    def _collect_component_types(self, data: dict | None, types: set[str]) -> None:
        """Recursively collect component types."""
        if data is None:
            return
        for comp in data.get("components", []):
            comp_type = comp.get("type")
            if comp_type:
                types.add(comp_type)
        for child in data.get("children", []):
            self._collect_component_types(child, types)
