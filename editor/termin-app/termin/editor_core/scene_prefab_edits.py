"""Record fields on prefab instances placed in the editable scene layer."""

from __future__ import annotations

from termin.base import log
from termin.prefab import PrefabInstanceState, PrefabOverrideValue
from termin.scene.scene_overrides import FieldAddress, SceneOverrides
from termin.scene.scene_prefab_projection import PREFAB_STATE, local_prefab_states, runtime_uuid

_ENTITY_KINDS = {
    "name": "string", "visible": "bool", "flags": "uint64", "layer": "uint64",
    "enabled": "bool", "pickable": "bool", "selectable": "bool",
    "transform.position": "vec3", "transform.rotation": "quat", "transform.scale": "vec3",
}


def _bindings(data, owners, sources):
    for owner, source in zip(data.get(owners, []), data.get(sources, []), strict=True):
        yield runtime_uuid(owner), source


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
