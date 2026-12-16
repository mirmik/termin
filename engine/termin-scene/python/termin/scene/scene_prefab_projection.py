"""Serialized PrefabInstanceState bindings in scene documents and their projections."""

from __future__ import annotations

PREFAB_STATE = "PrefabInstanceState"
MAPPING_PAIRS = (
    ("source_entity_ids", "runtime_entities"),
    ("source_component_ids", "component_owners"),
)


def prefab_states(data: dict) -> dict[str, dict]:
    """Index state payloads by runtime root. Several roots can share all source IDs."""
    states = {}

    def visit(nodes):
        for node in nodes:
            for record in node.get("components", []):
                if record["type"] == PREFAB_STATE and isinstance(record.get("data"), dict):
                    states[node["uuid"]] = record["data"]
            visit(node.get("children", []))

    visit(data.get("entities", []))
    return states


def local_prefab_states(patch: dict) -> dict[str, dict]:
    """Only instances placed in this patch, including hidden ones."""
    return prefab_states({"entities": [item["entity"] for item in patch.get("added_entities", [])]})


def runtime_uuid(ref: str | dict) -> str:
    uid = ref.get("uuid") if isinstance(ref, dict) else ref
    if not isinstance(uid, str) or not uid:
        raise ValueError(f"{PREFAB_STATE}: invalid binding to runtime entity {ref!r}")
    return uid


def prune_prefab_mappings(
    root: str, state: dict, removed: set[str] | frozenset[str], components: set[tuple[str, str]],
) -> None:
    """Keep each surviving source ID paired with the same runtime owner."""
    for sources, targets in MAPPING_PAIRS:
        if sources not in state and targets not in state:
            continue
        ids, owners = state.get(sources), state.get(targets)
        if not isinstance(ids, list) or not isinstance(owners, list) or len(ids) != len(owners):
            raise ValueError(f"{root} / {PREFAB_STATE}: inconsistent {sources} and {targets}")
        state[sources], state[targets] = [], []
        for sid, owner in zip(ids, owners, strict=True):
            uid = runtime_uuid(owner)
            if not isinstance(sid, str) or not sid:
                raise ValueError(f"{root} / {PREFAB_STATE}: invalid binding in {sources} and {targets}")
            if uid in removed or (targets == "component_owners" and (uid, sid) in components):
                continue
            state[sources].append(sid)
            state[targets].append(owner)


def project_prefab_mappings(
    data: dict, hidden_entities: set[str], hidden_components: set[tuple[str, str]],
) -> None:
    """Remove only intentionally hidden targets. Missing references still need validation."""
    def hidden(ref):
        if ref.get("kind") != "local":
            return False
        uid = runtime_uuid(ref["entity"])
        return uid in hidden_entities or (uid, ref.get("component_source_id")) in hidden_components

    for root, state in prefab_states(data).items():
        prune_prefab_mappings(root, state, hidden_entities, hidden_components)
        # Local structural references need a live handle. Omit a dormant
        # placement from this projection only. The full layer keeps its anchors.
        if "structural_overrides" in state:
            state["structural_overrides"] = [
                rule for rule in state["structural_overrides"]
                if not hidden(rule.get("parent", {})) and not hidden(rule.get("before", {}))
            ]
