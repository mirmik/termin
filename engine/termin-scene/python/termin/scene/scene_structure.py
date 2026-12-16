"""Structural operations on serialized scene graphs, independent of the runtime."""

from __future__ import annotations

from collections.abc import Callable, Iterable, Iterator
from copy import deepcopy
from dataclasses import dataclass

from .scene_placement import check_parents, ordered_siblings, sibling_groups

FieldKind = Callable[[str, str], str | None]
Requirements = Callable[[str], Iterable[str]]


@dataclass(frozen=True)
class FieldAddress:
    entity: str
    component: str | None
    field: str

    @classmethod
    def after(cls, entity: str, component: str | None = None) -> FieldAddress:
        # Component payloads can have an ordinary field called "after".
        return cls(entity, component, "placement.after" if component else "after")

    @property
    def placement_key(self) -> str | None:
        if self.component:
            return "after" if self.field == "placement.after" else None
        return self.field if self.entity and self.field in ("parent", "after") else None

    def keys(self) -> tuple[str, ...]:
        if not self.entity:
            return ("settings", self.field)
        keys = ("entities", self.entity)
        if self.component:
            keys += ("components", self.component)
        if self.placement_key:
            return (*keys, "after") if self.component else (*keys, "placement", self.field)
        if self.field == "suppressed":
            return (*keys, self.field)
        return (*keys, "fields", self.field)


@dataclass(frozen=True)
class Diagnostic:
    source: str
    address: FieldAddress
    reason: str
    missing_kind: bool = False


def _identifier(value, path: str) -> str:
    if not isinstance(value, str) or not value.strip() or "\0" in value:
        raise ValueError(f"{path}: expected a nonempty identifier")
    return value


def _check_anchor(record: dict, path: str) -> None:
    if record.get("after") is not None:
        _identifier(record["after"], f"{path}: after")


def _records(value, path: str) -> list[dict]:
    if not isinstance(value, list) or not all(isinstance(item, dict) for item in value):
        raise ValueError(f"{path}: expected an array of objects")
    return value


def _component_type(uid: str, component: dict, source: str, *, added: bool) -> str:
    name = _identifier(component.get("type"), f"{source} / {uid}: component type")
    if added:
        _check_anchor(component, f"{source} / {uid} / {name}")
        _identifier(component.get("source_id"), f"{source} / {uid} / {name}: source_id")
        if not isinstance(component.get("data"), dict):
            raise ValueError(f"{source} / {uid} / {name}: expected component data")
    return name


def flatten_addition(entity: dict, parent: str | None) -> Iterator[dict]:
    """Turn a captured native subtree into individually addressable records."""
    root = deepcopy(entity)

    def visit(node, owner):
        children = node.pop("children", [])
        yield {"parent": owner, "entity": node}
        for child in children:
            yield from visit(child, node["uuid"])

    yield from visit(root, parent)


def local_addition(patch: dict, uid: str) -> dict | None:
    for item in patch.get("added_entities", []):
        if item["entity"]["uuid"] == uid:
            return item
    return None


def local_entity(patch: dict, uid: str) -> dict | None:
    record = local_addition(patch, uid)
    return record["entity"] if record is not None else None


def local_components(patch: dict, uid: str, *, create: bool = False) -> list[dict]:
    entity = local_entity(patch, uid)
    if entity is not None:
        return entity.setdefault("components", []) if create else entity.get("components", [])
    if create:
        return patch.setdefault("entities", {}).setdefault(uid, {}).setdefault("added_components", [])
    return patch.get("entities", {}).get(uid, {}).get("added_components", [])


class SceneStructure:
    """Object ownership is independent from field provenance and suppression."""

    def __init__(self, data: dict, source: str):
        self.data = deepcopy(data)
        self.entities: dict[str, dict] = {}
        self.components: dict[tuple[str, str], dict] = {}
        self.owners: dict[tuple[str, str | None], str] = {}

        self.parents: dict[str, str | None] = {}
        self.origins: dict[FieldAddress, str] = {}
        self.diagnostics: list[Diagnostic] = []

        def visit(nodes, parent):
            for node in _records(nodes, source):
                uid = self._index_entity(node, source, added=False)
                self.parents[uid] = parent
                visit(node.get("children", []), uid)

        visit(self.data.get("entities", []), None)

    def _index_entity(self, node: dict, source: str, *, added: bool) -> str:
        uid = _identifier(node.get("uuid"), f"{source}: entity UUID")
        if uid in self.entities:
            raise ValueError(f"{source}: duplicate entity UUID {uid!r} from {self.owners[uid, None]}")
        self.entities[uid] = node
        self.owners[uid, None] = source
        for component in _records(node.get("components", []), f"{source} / {uid}"):
            self._index_component(uid, component, source, added=added)
        return uid

    def _index_component(self, uid: str, component: dict, source: str, *, added: bool) -> None:
        name = _component_type(uid, component, source, added=added)
        if (uid, name) in self.components:
            raise ValueError(f"{source}: duplicate component {uid} / {name} from {self.owners[uid, name]}")
        self.components[uid, name] = component
        self.owners[uid, name] = source

    def _target_problem(self, address: FieldAddress, source_id: str) -> str | None:
        if address.entity not in self.entities:
            return "missing entity"
        if address.component is not None:
            component = self.components.get((address.entity, address.component))
            if component is None:
                return f"missing component (expected source_id {source_id!r})"
            actual = component.get("source_id")
            if not actual:
                return f"missing source_id (expected {source_id!r})"
            if actual != source_id:
                return f"changed source_id (expected {source_id!r}, actual {actual!r})"
        return None

    def _siblings(self, parent: str | None) -> list[dict]:
        return self.data.get("entities", []) if parent is None else self.entities[parent].get("children", [])

    def predecessor(self, uid: str, name: str | None) -> str | None:
        if name is None:
            nodes = self._siblings(self.parents[uid])
            index = next(i for i, node in enumerate(nodes) if node["uuid"] == uid)
            return nodes[index - 1]["uuid"] if index else None
        records = self.entities[uid]["components"]
        index = next(i for i, record in enumerate(records) if record["type"] == name)
        return _identifier(records[index - 1].get("source_id"), f"{uid}: predecessor source_id") if index else None

    def apply_structure(self, patch: dict, source: str) -> None:
        """Index all additions first, including children declared before their parent."""
        placements = {}
        component_orders = {}
        for record in _records(patch.get("added_entities", []), f"{source}: added_entities"):
            if (record.keys() - {"parent", "entity", "after"} or "parent" not in record
                    or not isinstance(record.get("entity"), dict)):
                raise ValueError(f"{source}: added_entities requires parent and entity, optionally after")
            node = deepcopy(record["entity"])
            if "children" in node:
                raise ValueError(f"{source}: added_entities must be flat, use parent instead of children")
            if node.keys() & {"parent", "after", "placement"}:
                raise ValueError(f"{source}: store parent and after beside the added entity")
            uid = self._index_entity(node, source, added=True)
            placements[uid] = record
            for component in node.get("components", []):
                if "after" in component:
                    component_orders.setdefault(uid, {})[component["type"]] = component.pop("after")

        for uid, changes in patch.get("entities", {}).items():
            local = uid in placements
            if "placement" in changes:
                if local:
                    raise ValueError(f"{source}: store placement inside added entity {uid!r}")
                placements[uid] = changes["placement"]
            for component in _records(changes.get("added_components", []), f"{source} / {uid}: added_components"):
                if local:
                    raise ValueError(f"{source}: store local components inside added entity {uid!r}")
                if uid not in self.entities:
                    name = _component_type(uid, component, source, added=True)
                    address = FieldAddress(uid, name, "added_components")
                    self.diagnostics.append(Diagnostic(source, address, "missing entity for added component"))
                    continue
                component = deepcopy(component)
                self._index_component(uid, component, source, added=True)
                self.entities[uid].setdefault("components", []).append(component)
                if "after" in component:
                    component_orders.setdefault(uid, {})[component["type"]] = component.pop("after")
            for name, change in changes.get("components", {}).items():
                if "after" not in change:
                    continue
                _check_anchor(change, f"{source} / {uid} / {name}")
                address = FieldAddress.after(uid, name)
                reason = self._target_problem(address, change["source_id"])
                if reason:
                    self.diagnostics.append(Diagnostic(source, address, reason))
                elif local or any(c["type"] == name for c in changes.get("added_components", [])):
                    raise ValueError(f"{source}: store after inside added component {uid} / {name}")
                else:
                    component_orders.setdefault(uid, {})[name] = change["after"]

        if placements:
            self._place_entities(placements, source)
        for uid, requests in component_orders.items():
            self._order_components(uid, requests, source)

    def _record_order(self, requests, missing, source: str, *, owner: str | None = None) -> None:
        for item, anchor in requests.items():
            address = FieldAddress.after(item) if owner is None else FieldAddress.after(owner, item)
            if item in missing:
                reason = f"missing after anchor {anchor!r} in sibling list"
                self.diagnostics.append(Diagnostic(source, address, reason))
            else:
                self.origins[address] = source

    def _place_entities(self, placements: dict, source: str) -> None:
        parents = self.parents.copy()
        after = {}
        for uid, placement in placements.items():
            _check_anchor(placement, f"{source} / {uid}")
            if placement.get("parent") is not None:
                _identifier(placement["parent"], f"{source} / {uid}: parent")
            if uid not in self.entities:
                for key in placement:
                    self.diagnostics.append(Diagnostic(source, FieldAddress(uid, None, key), "missing entity"))
                continue
            if "parent" in placement:
                parent = placement["parent"]
                address = FieldAddress(uid, None, "parent")
                if parent is not None and parent not in self.entities:
                    self.diagnostics.append(Diagnostic(source, address, f"missing parent {parent!r}"))
                    continue
                self.origins[address] = source
                if uid not in parents or parents[uid] != parent:
                    parents[uid] = parent
                    self.origins[FieldAddress.after(uid)] = source
            if "after" in placement:
                if uid not in parents:
                    self.diagnostics.append(Diagnostic(source, FieldAddress.after(uid), "missing parent for ordering"))
                    continue
                parent = parents[uid]
                after.setdefault(parent, {})[uid] = placement["after"]

        check_parents(parents, source)
        groups = sibling_groups(self.parents, parents, after, self._siblings)
        for parent, siblings in groups.items():
            requests = after.get(parent, {})
            ordered, missing = ordered_siblings(siblings, requests, f"{source} / parent {parent!r}")
            self._record_order(requests, missing, source)
            nodes = [self.entities[uid] for uid in ordered]
            if parent is None:
                self.data["entities"] = nodes
            elif nodes:
                self.entities[parent]["children"] = nodes
            else:
                self.entities[parent].pop("children", None)
        self.parents = parents

    def _order_components(self, uid: str, requests: dict, source: str) -> None:
        records = self.entities[uid]["components"]
        anchors = {}
        for record in records:
            sid = record.get("source_id")
            if not sid:
                continue
            _identifier(sid, f"{source} / {uid}: source_id")
            if sid in anchors:
                raise ValueError(f"{source} / {uid}: ambiguous component source_id {sid!r}")
            anchors[sid] = record["type"]
        order, missing = ordered_siblings([r["type"] for r in records], requests, f"{source} / {uid}", anchors=anchors)
        self._record_order(requests, missing, source, owner=uid)
        records[:] = [self.components[uid, name] for name in order]

    def check_removal(self, removed: set[str], kind_of: FieldKind) -> None:
        """Permanent deletion must not strand references, even in suppressed records."""
        for (uid, name), record in self.components.items():
            if uid in removed:
                continue
            for field, target in _entity_references(uid, record, kind_of):
                if target in removed:
                    raise ValueError(f"{uid} / {name} / {field}: cannot delete referenced entity {target!r}")


def _entity_references(uid: str, record: dict, kind_of: FieldKind) -> Iterator[tuple[str, str]]:
    payload = record.get("data")
    if not isinstance(payload, dict):
        return
    name = record["type"]
    for field, value in payload.items():
        kind = kind_of(name, field)
        if kind not in ("entity", "list[entity]") or value is None:
            continue
        refs = [value] if kind == "entity" else value
        if not isinstance(refs, list):
            raise ValueError(f"{uid} / {name} / {field}: expected a list of entity references")
        for ref in refs:
            target = ref.get("uuid") if isinstance(ref, dict) else ref
            if target is None or target == "":
                continue
            if not isinstance(target, str):
                raise ValueError(f"{uid} / {name} / {field}: missing referenced entity {target!r}")
            yield field, target


@dataclass(frozen=True)
class ProjectionIssue:
    code: str
    address: FieldAddress
    reason: str

    def __str__(self) -> str:
        uid, name, field = self.address.entity, self.address.component, self.address.field
        location = f"{uid} / {name}" + (f" / {field}" if field else "")
        return f"{location}: {self.reason}"


def projection_issues(
    data: dict, kind_of: FieldKind | None, requirements_of: Requirements | None,
) -> Iterator[ProjectionIssue]:
    """Check only the visible graph, after the last operation in the composition."""
    if kind_of is None and requirements_of is None:
        return

    def walk(nodes):
        for node in nodes:
            yield node
            yield from walk(node.get("children", []))

    entities = {node["uuid"]: node for node in walk(data.get("entities", []))}
    for uid, node in entities.items():
        components = {record["type"]: record for record in node.get("components", [])}
        for name, record in components.items():
            if requirements_of is not None:
                for required in requirements_of(name):
                    if required not in components:
                        yield ProjectionIssue("missing_required_component", FieldAddress(uid, name, ""),
                                              f"missing required component {required}")
            if kind_of is not None:
                for field, target in _entity_references(uid, record, kind_of):
                    if target not in entities:
                        yield ProjectionIssue("missing_entity_reference", FieldAddress(uid, name, field),
                                              f"missing referenced entity {target!r}")


def validate_projection(
    data: dict, kind_of: FieldKind | None, requirements_of: Requirements | None,
) -> None:
    for issue in projection_issues(data, kind_of, requirements_of):
        raise ValueError(str(issue))
