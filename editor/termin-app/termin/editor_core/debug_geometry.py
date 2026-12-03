"""Shared snapshot of the scene's registered debug geometry controls."""

from dataclasses import dataclass

from termin.base import log
from termin.render import debug_geometry_types, scene_render_mount


@dataclass(frozen=True)
class DebugGeometrySettingSnapshot:
    stable_id: str
    display_name: str
    category: str
    enabled: bool

    @property
    def label(self) -> str:
        return f"{self.category} / {self.display_name}" if self.category else self.display_name


def debug_geometry_settings(mount) -> tuple[DebugGeometrySettingSnapshot, ...]:
    types = sorted(
        debug_geometry_types(),
        key=lambda item: (item["category"], item["display_name"], item["stable_id"]),
    )
    return tuple(
        DebugGeometrySettingSnapshot(
            item["stable_id"],
            item["display_name"],
            item["category"],
            mount.debug_geometry_enabled(item["stable_id"]),
        )
        for item in types
    )


def scene_debug_geometry_flags(scene) -> dict[str, bool]:
    return {
        item.stable_id: item.enabled
        for item in debug_geometry_settings(scene_render_mount(scene))
    }


def restore_debug_geometry(scene, values: object) -> None:
    if not isinstance(values, dict):
        log.error("Malformed editor debug geometry settings")
        return
    if not values:
        return
    mount = scene_render_mount(scene)
    for setting in debug_geometry_settings(mount):
        if setting.stable_id not in values:
            continue
        enabled = values[setting.stable_id]
        if not isinstance(enabled, bool):
            log.error(f"Invalid editor debug geometry setting: {setting.stable_id}")
            continue
        mount.set_debug_geometry_enabled(setting.stable_id, enabled)


def legacy_debug_geometry(camera_data: object) -> dict[str, bool]:
    if not isinstance(camera_data, dict):
        return {}
    entities = camera_data.get("editor_entities", camera_data)
    if not isinstance(entities, dict):
        return {}

    for entity_name in ("camera", "editor_ui"):
        components = entities.get(entity_name, [])
        if not isinstance(components, list):
            continue
        for component in components:
            if not isinstance(component, dict) or component.get("type") != "EditorCameraUIController":
                continue
            data = component.get("data")
            if not isinstance(data, dict):
                continue
            fields = (
                ("colliders_enabled", "physics.colliders"),
                ("navmesh_enabled", "navigation.navmesh"),
            )
            return {stable_id: data[field] for field, stable_id in fields if isinstance(data.get(field), bool)}
    return {}
