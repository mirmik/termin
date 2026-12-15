"""Structural operations on serialized scene graphs, independent of the runtime."""

from __future__ import annotations

from collections.abc import Callable, Iterable, Iterator
from copy import deepcopy

FieldKind = Callable[[str, str], str | None]
Requirements = Callable[[str], Iterable[str]]


def _identifier(value, path: str) -> str:
    if not isinstance(value, str) or not value.strip() or "\0" in value:
        raise ValueError(f"{path}: expected a nonempty identifier")
    return value


def _records(value, path: str) -> list[dict]:
    if not isinstance(value, list) or not all(isinstance(item, dict) for item in value):
        raise ValueError(f"{path}: expected an array of objects")
    return value


def _component_type(uid: str, component: dict, source: str, *, added: bool) -> str:
    name = _identifier(component.get("type"), f"{source} / {uid}: component type")
    if added:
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


def local_entity(patch: dict, uid: str) -> dict | None:
    for item in patch.get("added_entities", []):
        if item["entity"]["uuid"] == uid:
            return item["entity"]
    return None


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

        def visit(nodes):
            for node in _records(nodes, source):
                self._index_entity(node, source, added=False)
                visit(node.get("children", []))

        visit(self.data.get("entities", []))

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

    def add_objects(self, patch: dict, source: str) -> Iterator[tuple[str, str | None, str]]:
        """Index all objects before attaching children. Detached branches stay addressable."""
        parents = {}
        for record in _records(patch.get("added_entities", []), f"{source}: added_entities"):
            if record.keys() != {"parent", "entity"} or not isinstance(record["entity"], dict):
                raise ValueError(f"{source}: added_entities requires parent and entity")
            node = deepcopy(record["entity"])
            if "children" in node:
                raise ValueError(f"{source}: added_entities must be flat, use parent instead of children")
            parent = record["parent"]
            if parent is not None:
                _identifier(parent, f"{source}: parent")
            uid = self._index_entity(node, source, added=True)
            parents[uid] = parent

        checked = set()
        for uid in parents:
            chain = set()
            cursor = uid
            while cursor in parents and cursor not in checked:
                if cursor in chain:
                    raise ValueError(f"{source}: cycle in added_entities at {cursor!r}")
                chain.add(cursor)
                cursor = parents[cursor]
            checked.update(chain)

        for uid, parent in parents.items():
            if parent is None:
                self.data.setdefault("entities", []).append(self.entities[uid])
            elif parent in self.entities:
                self.entities[parent].setdefault("children", []).append(self.entities[uid])
            else:
                yield uid, None, f"missing parent {parent!r}"

        for uid, changes in patch.get("entities", {}).items():
            for component in _records(changes.get("added_components", []), f"{source} / {uid}: added_components"):
                if uid in parents:
                    raise ValueError(f"{source}: store local components inside added entity {uid!r}")
                if uid not in self.entities:
                    yield uid, _component_type(uid, component, source, added=True), "missing entity for added component"
                    continue
                component = deepcopy(component)
                self._index_component(uid, component, source, added=True)
                self.entities[uid].setdefault("components", []).append(component)


def validate_projection(
    data: dict, kind_of: FieldKind | None, requirements_of: Requirements | None,
) -> None:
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
                        raise ValueError(f"{uid} / {name}: missing required component {required}")
            payload = record.get("data")
            if kind_of is None or not isinstance(payload, dict):
                continue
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
                    if not isinstance(target, str) or target not in entities:
                        raise ValueError(f"{uid} / {name} / {field}: missing referenced entity {target!r}")
