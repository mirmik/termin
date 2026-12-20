"""Reconcile instances in their placement documents, before upper scene layers."""

from __future__ import annotations

from collections.abc import Callable
from copy import deepcopy
from functools import cache

from termin.base import log
from termin.prefab.asset import PrefabAsset
from termin.prefab.persistence import document_from_data
from termin.scene import TcScene
from termin.scene.scene_document import SceneDocument
from termin.scene.scene_overrides import resolve_scene_chain
from termin.scene.scene_prefab_projection import local_prefab_states, prefab_states, runtime_uuid
from termin.scene.scene_structure import FieldKind, flatten_addition

PrefabLookup = Callable[[str], PrefabAsset | None]


def _placements(document: SceneDocument) -> dict[str, dict]:
    # This scan precedes structural validation by the layer resolver.
    try:
        if document.scene is not None:
            return prefab_states(document.scene)
        return local_prefab_states(document.overrides)
    except (KeyError, TypeError, AttributeError) as error:
        raise ValueError(f"{document.path}: invalid entity or component record: {error}") from error


def _mapped_ids(state: dict) -> set[str]:
    return {runtime_uuid(ref) for ref in state["runtime_entities"]}


def _update_additions(document: SceneDocument, trees: dict[str, dict], states: dict[str, dict]) -> SceneDocument:
    """Replace only mapped records. Local neighbors and inherited children stay in their own layers."""
    patch = document.overrides
    additions = patch["added_entities"]
    original = {item["entity"]["uuid"]: item for item in additions}
    mapped = set()
    replacements = {}
    for uid, tree in trees.items():
        mapped.update(_mapped_ids(states[uid]))
        state = prefab_states({"entities": [tree]})[uid]
        updated = _mapped_ids(state)
        rules = state.get("structural_overrides", [])
        placed = {rule["source_entity_id"] for rule in rules if rule["kind"] == "place_entity"}
        placed_nodes = {
            runtime_uuid(owner) for sid, owner in zip(state["source_entity_ids"], state["runtime_entities"], strict=True)
            if sid in placed
        }
        placed_components = {rule["source_component_id"] for rule in rules if rule["kind"] == "place_component"}
        last_child = {}
        records = []
        for record in flatten_addition(tree, original[uid]["parent"]):
            node = record["entity"]
            key = node["uuid"]
            parent = record["parent"]
            predecessor = last_child.get(parent)
            last_child[parent] = key
            if key not in updated:
                continue
            previous = original.get(key, {})
            # Native placements name the next sibling. The saved snapshot
            # names its predecessor, which can change on a new source revision.
            if "after" in previous:
                record["after"] = predecessor if key in placed_nodes else previous["after"]
            order = {
                c["source_id"]: c["after"] for c in previous.get("entity", {}).get("components", []) if "after" in c
            }
            predecessor = None
            for component in node.get("components", []):
                sid = component["source_id"]
                if sid in order:
                    component["after"] = predecessor if sid in placed_components else order[sid]
                predecessor = sid
            records.append(record)
        replacements[uid] = records

    result = []
    for item in additions:
        key = item["entity"]["uuid"]
        if key in replacements:
            result.extend(replacements[key])
        elif key not in mapped:
            result.append(item)
    return document.with_overrides({**patch, "added_entities": result})


def _update_document(chain, states, updates, kind_of):
    # Load the complete graph for external references, including objects that
    # will be hidden in the visible projection. Never start the editor here.
    document = chain[-1]
    graph = resolve_scene_chain(chain, kind_of)
    if document.scene is None:
        # A local instance whose parent disappeared stays in the patch with
        # its diagnostic. Retry when the parent returns on a later Reload Base.
        connected = prefab_states(graph.data)
        updates = {uid: source for uid, source in updates.items() if uid in connected}
        if not updates:
            return document
    scene = TcScene.create("prefab-reconcile", document.uuid)
    try:
        scene.load_from_data({"entities": graph.data["entities"]}, update_settings=False)
        for uid, (asset, source) in updates.items():
            root = scene.get_entity(uid)
            if root is None:
                raise ValueError(f"{document.path}: cannot find prefab root {uid}")
            result = asset._reconcile_instance(root, source)
            if result is None or not result.ok:
                raise ValueError(f"{document.path}: cannot reconcile prefab {asset.uuid} at {uid}")
        trees = {uid: scene.get_entity(uid).serialize_hierarchy() for uid in updates}
    finally:
        scene.destroy()

    if document.scene is None:
        return _update_additions(document, trees, states)

    def replace(nodes):
        for index, node in enumerate(nodes):
            if node["uuid"] in trees:
                nodes[index] = trees[node["uuid"]]
            else:
                replace(node.get("children", []))

    updated = deepcopy(document)
    replace(updated.scene["entities"])
    return updated


def reconcile_scene_prefabs(
    documents: tuple[SceneDocument, ...], lookup: PrefabLookup, kind_of: FieldKind, *,
    changed: set[str] | None = None,
) -> tuple[SceneDocument, ...]:
    """Return original sources when unchanged. Never write refreshed ancestors to disk."""
    @cache
    def resolve(uuid):
        asset = lookup(uuid)
        if asset is None or not asset.ensure_loaded():
            log.warn(f"[SceneOverrides] Prefab {uuid} unavailable, retaining its saved instances")
            return None
        return asset, document_from_data(asset.cached_data)

    sources = []
    for document in documents:
        states = _placements(document)
        updates = {}
        for uid, state in states.items():
            uuid = state.get("prefab_asset_uuid")
            if not uuid or (changed is not None and uuid not in changed):
                continue
            source = resolve(uuid)
            if source and source[1].source_revision != state.get("source_revision"):
                updates[uid] = source
        if updates:
            document = _update_document((*sources, document), states, updates, kind_of)
        sources.append(document)
    return tuple(sources)
