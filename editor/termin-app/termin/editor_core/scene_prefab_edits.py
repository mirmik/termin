"""Record fields and structure on prefab instances placed in the editable scene layer."""

from __future__ import annotations

from termin.base import log
from termin.prefab import PrefabInstanceState, PrefabOverrideValue
from termin.scene.scene_overrides import FieldAddress, SceneOverrides
from termin.scene.scene_prefab_projection import PREFAB_STATE, local_prefab_states, prune_prefab_mappings, runtime_uuid

from .scene_document_view import SceneDocumentView

_ENTITY_KINDS = {
    "name": "string", "visible": "bool", "flags": "uint64", "layer": "uint64",
    "enabled": "bool", "pickable": "bool", "selectable": "bool",
    "transform.position": "vec3", "transform.rotation": "quat", "transform.scale": "vec3",
}


def _bindings(data, owners, sources):
    for owner, source in zip(data.get(owners, []), data.get(sources, []), strict=True):
        yield runtime_uuid(owner), source


# The native serializer orders entries by PrefabStructuralOverrideKind and source ID.
# Plan using UUIDs from the full layer, since a hidden member may have no live handle.
_KINDS = ("suppress_entity", "suppress_component", "place_entity", "place_component")


def _next(items, item):
    index = items.index(item) + 1
    return items[index] if index < len(items) else None


def _reference(uid, source, component=None):
    if uid is None:
        return {"kind": "end"}
    if source:
        return {"kind": "source", "source_id": source}
    ref = {"kind": "local", "entity": {"uuid": uid}}
    if component is not None:
        ref["component_source_id"] = component
    return ref


def _component_next(view, uid, sid):
    items = [c["source_id"] for c in view.document.entities[uid]["components"]]
    return _next(items, sid)


def _check_parent(view, uid, root):
    parent = view.parents[uid]
    while parent != root:
        if parent is None or (parent, PREFAB_STATE) in view.document.components:
            raise ValueError(f"Cannot move prefab member {uid} outside the instance {root}")
        parent = view.parents[parent]


def _capture_structure(before, after, root, state, moved, removed, removed_component):
    entities = dict(_bindings(state, "runtime_entities", "source_entity_ids"))
    components = set(_bindings(state, "component_owners", "source_component_ids"))
    rules = {}
    for rule in state.get("structural_overrides", []):
        source = rule["source_component_id"] or rule["source_entity_id"]
        key = (rule["kind"], source)
        if key in rules:
            raise ValueError(f"Duplicate prefab structural override on {root}: {key}")
        rules[key] = rule

    def place(kind, source, **refs):
        if ("suppress_" + kind, source) in rules:
            raise ValueError(f"Cannot place suppressed prefab {kind} {source}")
        rules["place_" + kind, source] = {
            "kind": "place_" + kind, "source_entity_id": "", "source_component_id": "",
            "source_" + kind + "_id": source, **refs,
        }

    def suppress(kind, source):
        rules.pop(("place_" + kind, source), None)
        rules["suppress_" + kind, source] = {
            "kind": "suppress_" + kind, "source_entity_id": "", "source_component_id": "",
            "source_" + kind + "_id": source,
        }

    for uid, source in entities.items():
        if uid == root:
            continue
        if uid in removed:
            suppress("entity", source)
            continue
        if uid not in after.parents:
            continue
        if moved is not None and not moved.component:
            _check_parent(after, uid, root)
        parent = after.parents[uid]
        if moved != FieldAddress.after(uid):
            if ("place_entity", source) not in rules:
                continue
            if before.siblings(parent) == after.siblings(parent):
                continue
        following = _next(after.siblings(parent), uid)
        place("entity", source, parent=_reference(parent, entities.get(parent)),
              before=_reference(following, entities.get(following)))

    for uid, sid in components:
        if uid in removed:
            rules.pop(("place_component", sid), None)
            continue
        if removed_component == (uid, sid):
            suppress("component", sid)
            continue
        if uid not in after.parents:
            continue
        if not (moved and moved.component and moved.entity == uid
                and after.document.components[uid, moved.component]["source_id"] == sid):
            if ("place_component", sid) not in rules:
                continue
            if _component_next(before, uid, sid) == _component_next(after, uid, sid):
                continue
        following = _component_next(after, uid, sid)
        anchor = _reference(uid if following else None, following if (uid, following) in components else None, following)
        place("component", sid, before=anchor)

    if removed or removed_component:
        prune_prefab_mappings(root, state, removed, {removed_component} if removed_component else set())
    state["structural_overrides"] = [rules[key] for key in sorted(rules, key=lambda k: (_KINDS.index(k[0]), k[1]))]


def capture_local_structure(session, layer, *, moved=None, removed=frozenset(), removed_component=None):
    """Keep placement overrides and bindings in the same immutable edit as the hierarchy."""
    patch = layer.local
    states = local_prefab_states(patch)
    if not states:
        return layer
    after = SceneDocumentView(layer, session._resolve(layer))
    for root, state in states.items():
        _capture_structure(session.view, after, root, state, moved, removed, removed_component)
    return SceneOverrides(str(session.document.path), patch)


def capture_local_properties(session, layer: SceneOverrides, changes: dict) -> tuple[SceneOverrides, set[str]]:
    """Prepare instance metadata without touching live handles or the layer being edited."""
    local = {a: v for a, v in changes.items() if a.entity and layer.owns(a)}
    roots = set()
    if not local:
        return layer, roots

    # Read only this layer's placements. Live bindings omit suppressed children, and
    # parent traversal cannot identify an instance after a placement edit.
    components = {
        (item["entity"]["uuid"], record["type"]): record
        for item in layer.local.get("added_entities", [])
        for record in item["entity"].get("components", [])
    }
    for (uid, name), record in components.items():
        if name != PREFAB_STATE:
            continue
        data = record["data"]
        entities = dict(_bindings(data, "runtime_entities", "source_entity_ids"))
        mapped = set(_bindings(data, "component_owners", "source_component_ids"))
        state = None
        for address, value in local.items():
            if address.entity not in entities:
                continue
            if address.component:
                source_id = components[address.entity, address.component]["source_id"]
                if (address.entity, source_id) not in mapped:
                    continue
                kind = session._kind(address.component, address.field)
            else:
                source_id = ""
                kind = _ENTITY_KINDS[address.field]
                if address.field == "flags":
                    value = int(value, 16)
            if state is None:
                state = PrefabInstanceState()
                state.deserialize_data({"property_overrides": data.get("property_overrides", [])})
            state.set_property_override(
                entities[address.entity], source_id, address.field, kind, PrefabOverrideValue.from_python(value, kind),
            )
        if state is not None:
            overrides = FieldAddress(uid, name, "property_overrides")
            layer = layer.set(overrides, state.serialize_data()["property_overrides"], source_id=record["source_id"])
            roots.add(uid)
    return layer, roots


def write_local_properties(scene, expected, roots: set[str], layer: SceneOverrides) -> None:
    if not roots:
        return
    states = local_prefab_states(layer.local)
    applied = []
    try:
        for uid in roots:
            record = expected.components.get((uid, PREFAB_STATE))
            if record is None:
                continue  # Hidden root. Its next projection comes from the updated layer.
            root = scene.get_entity(uid)
            ref = root.get_tc_component(PREFAB_STATE) if root is not None else None
            if ref is None or ref.source_id != record["source_id"]:
                raise ValueError(f"Missing or replaced prefab state on {uid}")
            data = ref.serialize_data()
            if data["property_overrides"] != record["data"]["property_overrides"]:
                raise ValueError(f"Unrecorded prefab override changes on {uid}")
            properties = states[uid].get("property_overrides", [])
            if properties == data["property_overrides"]:
                continue
            # Keep live bindings (including projection filtering) and structural overrides.
            applied.append((ref, data, record))
            ref.deserialize_data({**data, "property_overrides": properties}, scene)
            if ref.serialize_data()["property_overrides"] != properties:
                raise ValueError(f"Cannot record prefab overrides on {uid}")
            record["data"]["property_overrides"] = properties
    except Exception:
        log.exception("[SceneOverrides] Cannot update local prefab instance")
        for ref, data, record in reversed(applied):
            ref.deserialize_data(data, scene)
            record["data"]["property_overrides"] = data["property_overrides"]
        raise
