"""Pure scene document operations. Suppression only affects the final projection."""

from __future__ import annotations

from collections.abc import Callable, Iterator
from copy import deepcopy
from dataclasses import dataclass
from math import isfinite
from typing import Any

from .scene_document import SceneDocument

FieldKind = Callable[[str, str], str | None]
TRANSFORM_DEFAULTS = {
    "transform.position": [0, 0, 0],
    "transform.rotation": [0, 0, 0, 1],
    "transform.scale": [1, 1, 1],
}
_ENTITY_DEFAULTS = {
    **TRANSFORM_DEFAULTS, "enabled": True, "visible": True, "name": "",
    "pickable": True, "selectable": True, "layer": 0, "flags": "0x0000000000000000",
}
_SETTINGS = {"time_scale": 1.0, "fixed_timestep": 1 / 60}


@dataclass(frozen=True)
class FieldAddress:
    entity: str
    component: str | None
    field: str

    def keys(self) -> tuple[str, ...]:
        if not self.entity:
            return ("settings", self.field)
        keys = ("entities", self.entity)
        if self.component:
            keys += ("components", self.component)
        if self.field == "suppressed":
            return (*keys, self.field)
        return (*keys, "fields", self.field)


@dataclass(frozen=True)
class _Layer:
    source: str
    overrides: dict


class SceneOverrides:
    """An ordered composition retaining the editable top layer and its base."""

    def __init__(self, source: str, overrides: dict | None = None):
        self._layers = (_Layer(source, deepcopy(overrides or {})),)

    def __mul__(self, lower: SceneOverrides) -> SceneOverrides:
        result = SceneOverrides.__new__(SceneOverrides)
        result._layers = lower._layers + self._layers
        return result

    @property
    def local(self) -> dict:
        return deepcopy(self._layers[-1].overrides)

    def contains(self, address: FieldAddress) -> bool:
        node = self._layers[-1].overrides
        for key in address.keys():
            if key not in node:
                return False
            node = node[key]
        return True

    def set(self, address: FieldAddress, value: Any, *, source_id: str = "", kind: str = "") -> SceneOverrides:
        patch = self.local
        keys = address.keys()
        node = patch
        for key in keys[:-1]:
            node = node.setdefault(key, {})
        if address.component:
            target = patch["entities"][address.entity]["components"][address.component]
            if not source_id or target.setdefault("source_id", source_id) != source_id:
                raise ValueError(f"{address}: missing or changed component source_id")
            if address.field != "suppressed":
                if not kind:
                    raise ValueError(f"{address}: component field requires a kind")
                value = {"kind": kind, "value": value}
        node[keys[-1]] = deepcopy(value)
        return self._replace_top(patch)

    def reset(self, address: FieldAddress) -> SceneOverrides:
        if not self.contains(address):
            return self
        patch = self.local
        node = patch
        path = []
        keys = address.keys()
        for key in keys[:-1]:
            path.append((node, key))
            node = node[key]
        del node[keys[-1]]
        for parent, key in reversed(path):
            only_identity = key == address.component and node.keys() == {"source_id"}
            if node and not only_identity:
                break
            del parent[key]
            node = parent
        return self._replace_top(patch)

    def _replace_top(self, patch: dict) -> SceneOverrides:
        result = SceneOverrides.__new__(SceneOverrides)
        result._layers = (*self._layers[:-1], _Layer(self._layers[-1].source, patch))
        return result

    def apply(self, base: ResolvedSceneDocument, kind_of: FieldKind | None = None) -> ResolvedSceneDocument:
        result = deepcopy(base)
        for layer in self._layers:
            result._apply_layer(layer, kind_of)
        return result


@dataclass(frozen=True)
class Diagnostic:
    source: str
    address: FieldAddress
    reason: str


def _object(value: object, path: str) -> dict:
    if not isinstance(value, dict):
        raise ValueError(f"{path}: expected an object")
    return value


def _check_keys(data: dict, allowed: set[str], path: str) -> None:
    unexpected = data.keys() - allowed
    if unexpected:
        raise ValueError(f"{path}: unsupported override keys {sorted(unexpected)}")


def _entries(layer: _Layer) -> Iterator[tuple[FieldAddress, str, str, Any]]:
    patch = layer.overrides
    _check_keys(patch, {"settings", "entities"}, layer.source)
    for name, value in _object(patch.get("settings", {}), layer.source).items():
        yield FieldAddress("", None, name), "", "", value
    for uuid, record in _object(patch.get("entities", {}), layer.source).items():
        path = f"{layer.source} / {uuid}"
        if not uuid:
            raise ValueError(f"{path}: expected an entity UUID")
        _check_keys(_object(record, path), {"fields", "components", "suppressed"}, path)
        if "suppressed" in record:
            yield FieldAddress(uuid, None, "suppressed"), "", "", record["suppressed"]
        for field, value in _object(record.get("fields", {}), path).items():
            if field == "suppressed":
                raise ValueError(f"{path}: suppressed must be outside fields")
            yield FieldAddress(uuid, None, field), "", "", value
        for name, comp in _object(record.get("components", {}), path).items():
            _check_keys(_object(comp, path), {"fields", "source_id", "suppressed"}, path)
            sid = comp.get("source_id")
            if not name or not isinstance(sid, str) or not sid:
                raise ValueError(f"{path}: expected component type and source_id")
            if "suppressed" in comp:
                yield FieldAddress(uuid, name, "suppressed"), sid, "", comp["suppressed"]
            for field, spec in _object(comp.get("fields", {}), path).items():
                if field == "suppressed" or "value" not in _object(spec, path) or not spec.get("kind"):
                    raise ValueError(f"{path}: invalid component field {field}")
                yield FieldAddress(uuid, name, field), sid, spec["kind"], spec["value"]


def _number(value: object) -> bool:
    return type(value) in (float, int) and isfinite(value)


def _entity_slot(entity: dict, field: str) -> tuple[dict, str]:
    if field in ("transform.position", "transform.rotation"):
        return entity.setdefault("pose", {}), field.split(".")[1]
    return entity, "scale" if field == "transform.scale" else field


class ResolvedSceneDocument:
    """The graph remains intact across layer applications, including hidden nodes."""

    def __init__(self, scene: dict, source: str):
        self.data = deepcopy(scene)
        self.source = source
        self.origins: dict[FieldAddress, str] = {}
        self.diagnostics: list[Diagnostic] = []
        self.suppressed: set[tuple[str, str | None]] = set()
        self.entities: dict[str, dict] = {}
        self.components: dict[tuple[str, str], dict] = {}

        def visit(nodes):
            for node in nodes:
                uuid = node.get("uuid")
                if not isinstance(uuid, str) or not uuid or uuid in self.entities:
                    raise ValueError(f"{source}: missing or duplicate entity UUID {uuid!r}")
                self.entities[uuid] = node
                for comp in node.get("components", []):
                    name = comp["type"]
                    if (uuid, name) in self.components:
                        raise ValueError(f"{source}: duplicate component {uuid} / {name}")
                    self.components[uuid, name] = comp
                visit(node.get("children", []))

        visit(self.data.get("entities", []))

    def origin(self, address: FieldAddress) -> str:
        return self.origins.get(address, self.source)

    def value(self, address: FieldAddress) -> Any:
        uid, name, field = address.entity, address.component, address.field
        if not uid:
            return self.data.get(field, _SETTINGS[field])
        if field == "suppressed":
            return (uid, name) in self.suppressed
        if name:
            return deepcopy(self.components[uid, name]["data"][field])
        entity = self.entities[uid]
        if field in ("transform.position", "transform.rotation") and "pose" not in entity:
            return deepcopy(TRANSFORM_DEFAULTS[field])
        target, key = _entity_slot(entity, field)
        return deepcopy(target.get(key, _ENTITY_DEFAULTS[field]))

    def _apply_layer(self, layer: _Layer, kind_of: FieldKind | None) -> None:
        for address, sid, kind, value in _entries(layer):
            reason = self._assign(address, sid, kind, value, kind_of)
            if reason:
                self.diagnostics.append(Diagnostic(layer.source, address, reason))
            else:
                self.origins[address] = layer.source

    def _assign(self, address: FieldAddress, sid: str, kind: str, value: Any, kind_of: FieldKind | None) -> str | None:
        uid, name, field = address.entity, address.component, address.field
        if not uid:
            if field not in _SETTINGS:
                return "unsupported scene setting"
            if not _number(value) or value < 0 or (field == "fixed_timestep" and value == 0):
                raise ValueError(f"{address}: invalid time setting")
            self.data[field] = value
            return None
        if uid not in self.entities:
            return "missing entity"
        if name:
            component = self.components.get((uid, name))
            if component is None or component.get("source_id") != sid:
                return "missing component or changed source_id"
        if field == "suppressed":
            if type(value) is not bool:
                raise ValueError(f"{address}: expected boolean suppression")
            if value:
                self.suppressed.add((uid, name))
            else:
                self.suppressed.discard((uid, name))
            return None
        if name:
            if kind_of is None or kind_of(name, field) != kind:
                return "unknown field or incompatible kind"
            target = component.get("data")
            if not isinstance(target, dict) or field not in target:
                return "missing serialized component field"
            key = field
        else:
            if field not in _ENTITY_DEFAULTS:
                return "unknown entity field"
            default = _ENTITY_DEFAULTS[field]
            if field in TRANSFORM_DEFAULTS:
                if not isinstance(value, list) or len(value) != len(default) or not all(map(_number, value)):
                    raise ValueError(f"{address}: invalid transform vector")
            elif type(value) is not type(default):
                raise ValueError(f"{address}: invalid entity field type")
            target, key = _entity_slot(self.entities[uid], field)
        target[key] = deepcopy(value)
        return None

    def to_scene_data(self, uuid: str) -> dict:
        data = deepcopy(self.data)
        data["uuid"] = uuid

        def project(nodes):
            nodes[:] = [node for node in nodes if (node["uuid"], None) not in self.suppressed]
            for node in nodes:
                if "components" in node:
                    node["components"] = [
                        comp for comp in node["components"]
                        if (node["uuid"], comp["type"]) not in self.suppressed
                    ]
                if "children" in node:
                    project(node["children"])

        project(data.get("entities", []))
        return data


def resolve_scene_chain(
    documents: tuple[SceneDocument, ...], kind_of: FieldKind | None = None,
) -> ResolvedSceneDocument:
    """Resolve sources returned by read_scene_chain without creating a live scene."""
    root, *layers = documents
    if root.scene is None:
        raise ValueError(f"{root.path}: expected a full base scene")
    base = ResolvedSceneDocument(root.scene, str(root.path))
    for document in layers:
        if document.overrides is None:
            raise ValueError(f"{document.path}: expected a derived document")
        base._apply_layer(_Layer(str(document.path), document.overrides), kind_of)
    return base
