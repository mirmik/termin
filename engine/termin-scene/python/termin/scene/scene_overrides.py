"""Pure scene document operations. Suppression only affects the final projection."""

from __future__ import annotations

from collections.abc import Iterable, Iterator
from copy import deepcopy
from dataclasses import dataclass
from math import isfinite
from typing import Any

from .scene_document import SceneDocument
from .scene_prefab_projection import project_prefab_mappings
from .scene_structure import (
    Diagnostic, FieldAddress, FieldKind, Requirements, SceneStructure, flatten_addition, local_addition,
    local_components, local_entity, validate_projection,
)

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
class _Layer:
    source: str
    overrides: dict


@dataclass(frozen=True)
class LocalEdit:
    """One explicit field or one whole addition, including its placement."""

    address: FieldAddress
    value: Any
    addition: bool = False

    @property
    def path(self) -> str:
        if not self.addition:
            return "/".join(self.address.keys())
        if self.address.component:
            return f"entities/{self.address.entity}/added_components/{self.address.component}"
        return f"added_entities/{self.address.entity}"


def _local_record(patch: dict, address: FieldAddress) -> dict | None:
    if address.component:
        components = local_components(patch, address.entity)
        return next((item for item in components if item["type"] == address.component), None)
    if address.placement_key:
        return local_addition(patch, address.entity)
    return local_entity(patch, address.entity)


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

    def with_source(self, source: str) -> SceneOverrides:
        """Relabel the editable document after Save As, preserving all inherited owners."""
        top = self._layers[-1]
        return self if top.source == source else self._replace_top(top.overrides, source=source)

    def contains(self, address: FieldAddress) -> bool:
        node = self._layers[-1].overrides
        if address.placement_key:
            record = _local_record(node, address)
            if record is not None:
                return address.placement_key in record
        for key in address.keys():
            if key not in node:
                return False
            node = node[key]
        return True

    def add_entity(self, entity: dict, parent: str | None) -> SceneOverrides:
        patch = self.local
        patch.setdefault("added_entities", []).extend(flatten_addition(entity, parent))
        return self._replace_top(patch)

    def add_component(self, uid: str, component: dict) -> SceneOverrides:
        patch = self.local
        local_components(patch, uid, create=True).append(deepcopy(component))
        return self._replace_top(patch)

    def remove_entities(self, uids: set[str], *, suppress: tuple[str, ...] = ()) -> SceneOverrides:
        """Erase additions and detach inherited descendants in a single copy of the layer."""
        patch = self.local
        additions = patch.get("added_entities", [])
        local = {item["entity"]["uuid"] for item in additions}
        missing = uids - local
        if missing:
            raise ValueError(f"Cannot remove non-local entities: {sorted(missing)}")
        if local.intersection(suppress):
            raise ValueError("Expected inherited descendants for suppression")
        additions[:] = [item for item in additions if item["entity"]["uuid"] not in uids]
        if not additions:
            patch.pop("added_entities", None)
        edits = patch.setdefault("entities", {})
        for uid in uids:
            edits.pop(uid, None)
        for uid in suppress:
            change = edits.setdefault(uid, {})
            change["suppressed"] = True
            if change.get("placement", {}).get("parent") in uids:
                del change["placement"]
        if not edits:
            patch.pop("entities", None)
        return self._replace_top(patch)

    def remove_component(self, uid: str, name: str, source_id: str) -> SceneOverrides:
        address = FieldAddress(uid, name, "suppressed")
        patch = self.reset(address).local
        record = _local_record(patch, address)
        if record is None or record["source_id"] != source_id:
            raise ValueError(f"{address}: missing or changed local component")
        components = local_components(patch, uid)
        components.remove(record)
        if not components and local_entity(patch, uid) is None:
            edits = patch["entities"]
            del edits[uid]["added_components"]
            if not edits[uid]:
                del edits[uid]
            if not edits:
                del patch["entities"]
        return self._replace_top(patch)

    def owns(self, address: FieldAddress) -> bool:
        return _local_record(self._layers[-1].overrides, address) is not None

    def set(self, address: FieldAddress, value: Any, *, source_id: str = "", kind: str = "") -> SceneOverrides:
        patch = self.local
        record = _local_record(patch, address)
        if address.field != "suppressed" and record is not None:
            if address.component and record["source_id"] != source_id:
                raise ValueError(f"{address}: changed component source_id")
            if address.placement_key:
                record[address.placement_key] = value
            elif address.component:
                record["data"][address.field] = deepcopy(value)
            else:
                _check_entity_value(address, value)
                target, key = _entity_slot(record, address.field)
                target[key] = deepcopy(value)
            return self._replace_top(patch)
        keys = address.keys()
        node = patch
        for key in keys[:-1]:
            node = node.setdefault(key, {})
        if address.component:
            target = patch["entities"][address.entity]["components"][address.component]
            if not source_id or target.setdefault("source_id", source_id) != source_id:
                raise ValueError(f"{address}: missing or changed component source_id")
            if address.field != "suppressed" and not address.placement_key:
                if not kind:
                    raise ValueError(f"{address}: component field requires a kind")
                value = {"kind": kind, "value": value}
        node[keys[-1]] = deepcopy(value)
        return self._replace_top(patch)

    def reset(self, address: FieldAddress) -> SceneOverrides:
        if not self.contains(address):
            return self
        patch = self.local
        if address.placement_key:
            record = _local_record(patch, address)
            if record is not None:
                if address.placement_key == "parent":
                    raise ValueError(f"{address}: local entity requires parent")
                del record[address.placement_key]
                return self._replace_top(patch)
        self._erase_field(patch, address)
        return self._replace_top(patch)

    @staticmethod
    def _erase_field(patch: dict, address: FieldAddress) -> None:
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

    def local_edits(self) -> Iterator[LocalEdit]:
        """Enumerate stored decisions, including pins equal to the inherited value."""
        layer = self._layers[-1]
        for address, _, _, value in _entries(layer):
            yield LocalEdit(address, deepcopy(value))
        for uid, record in layer.overrides.get("entities", {}).items():
            for key, value in record.get("placement", {}).items():
                yield LocalEdit(FieldAddress(uid, None, key), value)
            for name, component in record.get("components", {}).items():
                if "after" in component:
                    yield LocalEdit(FieldAddress.after(uid, name), component["after"])
            for item in record.get("added_components", []):
                yield LocalEdit(FieldAddress(uid, item["type"], ""), deepcopy(item), addition=True)
        for item in layer.overrides.get("added_entities", []):
            yield LocalEdit(FieldAddress(item["entity"]["uuid"], None, ""), deepcopy(item), addition=True)

    def without_edits(self, edits: Iterable[LocalEdit]) -> SceneOverrides:
        """Transfer ownership without deleting independent edits on the same objects."""
        patch = self.local
        entities = set()
        components: dict[str, set[str]] = {}
        for edit in edits:
            address = edit.address
            if not edit.addition:
                self._erase_field(patch, address)
            elif address.component:
                components.setdefault(address.entity, set()).add(address.component)
            else:
                entities.add(address.entity)
        if entities:
            items = patch["added_entities"]
            items[:] = [item for item in items if item["entity"]["uuid"] not in entities]
            if not items:
                del patch["added_entities"]
        for uid, names in components.items():
            record = patch["entities"][uid]
            items = record["added_components"]
            items[:] = [item for item in items if item["type"] not in names]
            if not items:
                del record["added_components"]
            if not record:
                del patch["entities"][uid]
        if not patch.get("entities"):
            patch.pop("entities", None)
        return self._replace_top(patch)

    def _replace_top(self, patch: dict, *, source: str | None = None) -> SceneOverrides:
        result = SceneOverrides.__new__(SceneOverrides)
        result._layers = (*self._layers[:-1], _Layer(self._layers[-1].source if source is None else source, patch))
        return result

    def apply(self, base: ResolvedSceneDocument, kind_of: FieldKind | None = None) -> ResolvedSceneDocument:
        result = deepcopy(base)
        for layer in self._layers:
            result._apply_layer(layer, kind_of)
        return result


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
    _check_keys(patch, {"settings", "entities", "added_entities"}, layer.source)
    for name, value in _object(patch.get("settings", {}), layer.source).items():
        yield FieldAddress("", None, name), "", "", value
    for uuid, record in _object(patch.get("entities", {}), layer.source).items():
        path = f"{layer.source} / {uuid}"
        if not uuid:
            raise ValueError(f"{path}: expected an entity UUID")
        _check_keys(_object(record, path), {"fields", "components", "suppressed", "added_components", "placement"}, path)
        if "placement" in record:
            placement = _object(record["placement"], path)
            _check_keys(placement, {"parent", "after"}, path)
            if not placement:
                raise ValueError(f"{path}: placement requires parent or after")
        if "suppressed" in record:
            yield FieldAddress(uuid, None, "suppressed"), "", "", record["suppressed"]
        for field, value in _object(record.get("fields", {}), path).items():
            if field in ("suppressed", "parent", "after"):
                raise ValueError(f"{path}: {field} must be outside fields")
            yield FieldAddress(uuid, None, field), "", "", value
        for name, comp in _object(record.get("components", {}), path).items():
            _check_keys(_object(comp, path), {"fields", "source_id", "suppressed", "after"}, path)
            sid = comp.get("source_id")
            if not name or not isinstance(sid, str) or not sid:
                raise ValueError(f"{path}: expected component type and source_id")
            if "suppressed" in comp:
                yield FieldAddress(uuid, name, "suppressed"), sid, "", comp["suppressed"]
            for field, spec in _object(comp.get("fields", {}), path).items():
                if field in ("suppressed", "placement.after") or "value" not in _object(spec, path) or not spec.get("kind"):
                    raise ValueError(f"{path}: invalid component field {field}")
                yield FieldAddress(uuid, name, field), sid, spec["kind"], spec["value"]


def _number(value: object) -> bool:
    return type(value) in (float, int) and isfinite(value)


def _check_entity_value(address: FieldAddress, value: Any) -> None:
    field = address.field
    if field not in _ENTITY_DEFAULTS:
        raise ValueError(f"{address}: unknown entity field")
    default = _ENTITY_DEFAULTS[field]
    if field in TRANSFORM_DEFAULTS:
        if not isinstance(value, list) or len(value) != len(default) or not all(map(_number, value)):
            raise ValueError(f"{address}: invalid transform vector")
    elif type(value) is not type(default):
        raise ValueError(f"{address}: invalid entity field type")


def _entity_slot(entity: dict, field: str) -> tuple[dict, str]:
    if field in ("transform.position", "transform.rotation"):
        return entity.setdefault("pose", {}), field.split(".")[1]
    return entity, "scale" if field == "transform.scale" else field


class ResolvedSceneDocument(SceneStructure):
    """The graph remains intact across layer applications, including hidden nodes."""

    def __init__(self, scene: dict, source: str):
        super().__init__(scene, source)
        self.source = source
        self.suppressed: set[tuple[str, str | None]] = set()

    def origin(self, address: FieldAddress) -> str:
        owner = self.owners.get((address.entity, address.component), self.source)
        return self.origins.get(address, owner)

    def value(self, address: FieldAddress) -> Any:
        uid, name, field = address.entity, address.component, address.field
        if not uid:
            return self.data.get(field, _SETTINGS[field])
        if address.placement_key == "parent":
            return self.parents[uid]
        if address.placement_key == "after":
            return self.predecessor(uid, name)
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
        entries = list(_entries(layer))
        self.apply_structure(layer.overrides, layer.source)
        for address, sid, kind, value in entries:
            if address.entity and address.field == "suppressed":
                if type(value) is not bool:
                    raise ValueError(f"{address}: expected boolean suppression")
                # Keep the rule for the next regeneration. A replacement at the
                # same address still requires a source_id check and a decision.
                if value and (address.entity, address.component) not in self.owners:
                    continue
            elif address.entity:
                record = _local_record(layer.overrides, address)
                if record is not None and (not address.component or record["source_id"] == sid):
                    raise ValueError(f"{layer.source}: edit local data directly instead of overriding {address}")
            issue = self._assign(layer.source, address, sid, kind, value, kind_of)
            if issue:
                self.diagnostics.append(issue)
            else:
                self.origins[address] = layer.source

    def _assign(
        self, source: str, address: FieldAddress, sid: str, kind: str, value: Any, kind_of: FieldKind | None,
    ) -> Diagnostic | None:
        uid, name, field = address.entity, address.component, address.field
        if not uid:
            if field not in _SETTINGS:
                return Diagnostic(source, address, "unsupported scene setting")
            if not _number(value) or value < 0 or (field == "fixed_timestep" and value == 0):
                raise ValueError(f"{address}: invalid time setting")
            self.data[field] = value
            return None
        problem = self._target_problem(address, sid)
        if problem:
            return Diagnostic(source, address, problem)
        if field == "suppressed":
            if value:
                self.suppressed.add((uid, name))
            else:
                self.suppressed.discard((uid, name))
            return None
        if name:
            if kind_of is None:
                return Diagnostic(source, address, f"field kind unavailable (expected {kind!r})", missing_kind=True)
            actual = kind_of(name, field)
            if actual is None:
                return Diagnostic(source, address, f"unknown component field (expected kind {kind!r})", missing_kind=True)
            if actual != kind:
                return Diagnostic(source, address, f"incompatible kind (expected {kind!r}, actual {actual!r})")
            target = self.components[uid, name].get("data")
            if not isinstance(target, dict) or field not in target:
                return Diagnostic(source, address, "missing serialized component field")
            key = field
        else:
            if field not in _ENTITY_DEFAULTS:
                return Diagnostic(source, address, "unknown entity field")
            _check_entity_value(address, value)
            target, key = _entity_slot(self.entities[uid], field)
        target[key] = deepcopy(value)
        return None

    def to_scene_data(
        self, uuid: str, *, kind_of: FieldKind | None = None, requirements_of: Requirements | None = None,
    ) -> dict:
        data = deepcopy(self.data)
        data["uuid"] = uuid
        if self.suppressed:
            self._project_visibility(data)
        validate_projection(data, kind_of, requirements_of)
        return data

    def _project_visibility(self, data: dict) -> None:
        hidden_entities = set(self.entities)

        def project(nodes):
            nodes[:] = [node for node in nodes if (node["uuid"], None) not in self.suppressed]
            for node in nodes:
                hidden_entities.remove(node["uuid"])
                if "components" in node:
                    node["components"] = [
                        comp for comp in node["components"]
                        if (node["uuid"], comp["type"]) not in self.suppressed
                    ]
                if "children" in node:
                    project(node["children"])

        project(data.get("entities", []))
        hidden_components = {
            (uid, self.components[uid, name]["source_id"]) for uid, name in self.suppressed if name is not None
        }
        project_prefab_mappings(data, hidden_entities, hidden_components)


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
