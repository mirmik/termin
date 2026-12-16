"""Compare two native authoring snapshots by object identity, never by array index."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Callable

from termin.editor_core.editor_state_io import EditorStateIO
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides

_MISSING = object()


def authoring_snapshot(scene) -> dict:
    data = scene.serialize()
    # Attachment can consume embedded editor state after the session is bound.
    EditorStateIO.take_legacy_state({}, data)
    return data


def snapshot_difference(left, right) -> str | None:
    """Return a diagnostic suffix for strict command guards, or None for equal snapshots."""
    if isinstance(left, dict) and isinstance(right, dict):
        if left.keys() != right.keys():
            return f".{min(left.keys() ^ right.keys())}"
        for key, value in left.items():
            suffix = snapshot_difference(value, right[key])
            if suffix is not None:
                return f".{key}{suffix}"
    elif isinstance(left, list) and isinstance(right, list):
        if len(left) != len(right):
            return ""
        for index, (a, b) in enumerate(zip(left, right, strict=True)):
            suffix = snapshot_difference(a, b)
            if suffix is not None:
                return f"[{index}]{suffix}"
    # Native serialization can round-trip 1.0 as 1, but True is not a number.
    elif left != right or isinstance(left, bool) != isinstance(right, bool):
        return ""
    return None


def _display(value) -> str:
    if value is _MISSING:
        return "(missing)"
    text = repr(value)
    return text if len(text) <= 100 else text[:97] + "..."


@dataclass(frozen=True)
class ProjectionChange:
    path: str
    description: str
    address: FieldAddress | None = None
    value: Any = None


@dataclass(frozen=True)
class ProjectionReview:
    layer: SceneOverrides
    observed: dict
    changes: tuple[ProjectionChange, ...]

    @property
    def edits(self) -> dict[FieldAddress, Any]:
        return {c.address: c.value for c in self.changes if c.address is not None}

    @property
    def unsupported(self) -> bool:
        return any(c.address is None for c in self.changes)

    @property
    def details(self) -> str:
        return "\n".join(
            f"{'Cannot record' if c.address is None else 'Can record'}  {c.path}  {c.description}"
            for c in self.changes
        )

    def verify(self, layer: SceneOverrides, scene) -> None:
        if layer is not self.layer or snapshot_difference(self.observed, authoring_snapshot(scene)) is not None:
            raise ValueError("The scene changed during review. Review the current changes again.")


def _fields(path, before, after, *, skip=(), address_of=None):
    for key in sorted((before.keys() | after.keys()) - set(skip)):
        old, new = before.get(key, _MISSING), after.get(key, _MISSING)
        if snapshot_difference(old, new) is None:
            continue
        label = f"{path}.{key}"
        if isinstance(old, dict) and isinstance(new, dict):
            yield from _fields(label, old, new)
            continue
        if old is _MISSING and isinstance(new, dict) and new:
            yield from _fields(label, {}, new)
            continue
        if new is _MISSING and isinstance(old, dict) and old:
            yield from _fields(label, old, {})
            continue
        address = None
        if address_of is not None and old is not _MISSING and new is not _MISSING:
            address = address_of(key)
        yield ProjectionChange(label, f"{_display(old)} -> {_display(new)}", address, new)


def _order(before, after):
    """Report changed predecessors among surviving siblings only."""
    common = set(before) & set(after)

    def predecessors(sequence):
        previous = None
        result = {}
        for key in sequence:
            if key in common:
                result[key] = previous
                previous = key
        return result

    old, new = predecessors(before), predecessors(after)
    for key in new:
        if new[key] != old[key]:
            yield ProjectionChange(f"{key}.after", f"{_display(old[key])} -> {_display(new[key])}")


def _components(uid, path, old, new, can_edit_scalar):
    left = {c["type"]: c for c in old.get("components", [])}
    right = {c["type"]: c for c in new.get("components", [])}
    yield from _order([f"{uid}/{n}" for n in left], [f"{uid}/{n}" for n in right])
    for name in sorted(left.keys() | right.keys()):
        label = f"{path}/{name}"
        if name not in left or name not in right:
            yield ProjectionChange(label, "added component" if name in right else "removed component")
            continue
        a, b = left[name], right[name]
        if (a.get("source_id") != b.get("source_id") or not isinstance(a.get("data"), dict)
                or not isinstance(b.get("data"), dict)):
            yield from _fields(label, a, b)
            continue

        def component_field(key, component=name):
            address = FieldAddress(uid, component, key)
            return address if can_edit_scalar(address) else None

        yield from _fields(label, a, b, skip={"data"})
        yield from _fields(label, a["data"], b["data"], address_of=component_field)


def _entity(uid, before, after, can_edit_scalar):
    old, new = before.entities.get(uid), after.entities.get(uid)
    if old is None or new is None:
        action = "added" if old is None else "removed"
        yield ProjectionChange(uid, f"{action} entity {_display((old or new).get('name'))}")
        return
    path = f"{_display(old['name'])}  {uid}" if old.get("name") else uid
    moved = before.parents[uid] != after.parents[uid]
    if moved:
        yield ProjectionChange(f"{path}.parent", f"{before.parents[uid]} -> {after.parents[uid]}")

    def entity_field(key):
        if key == "scale" and not moved:
            return FieldAddress(uid, None, "transform.scale")
        return FieldAddress(uid, None, key) if key in ("name", "visible", "layer", "flags") else None

    def pose_field(key):
        if not moved and key in ("position", "rotation"):
            return FieldAddress(uid, None, f"transform.{key}")
        return None

    yield from _fields(path, old, new, skip={"pose", "components", "children"}, address_of=entity_field)
    yield from _fields(f"{path}.transform", old.get("pose", {}), new.get("pose", {}), address_of=pose_field)
    yield from _order([n["uuid"] for n in old.get("children", [])], [n["uuid"] for n in new.get("children", [])])
    yield from _components(uid, path, old, new, can_edit_scalar)


def projection_changes(before, after, can_edit_scalar):
    """Compare graph contents by stable IDs, including parent and sibling order."""
    def setting(key):
        return FieldAddress("", None, key) if key in ("time_scale", "fixed_timestep") else None

    yield from _fields("scene", before.data, after.data, skip={"entities"}, address_of=setting)
    yield from _order(
        [n["uuid"] for n in before.data.get("entities", [])], [n["uuid"] for n in after.data.get("entities", [])],
    )
    for uid in sorted(before.entities.keys() | after.entities.keys()):
        yield from _entity(uid, before, after, can_edit_scalar)


def review_projection(
    expected: ResolvedSceneDocument, scene, layer: SceneOverrides, can_edit_scalar: Callable[[FieldAddress], bool],
) -> ProjectionReview | None:
    data = authoring_snapshot(scene)
    if snapshot_difference(expected.data, data) is None:
        return None
    try:
        observed = ResolvedSceneDocument(data, "live scene")
    except ValueError as error:
        changes = (ProjectionChange("scene", str(error)),)
    else:
        changes = tuple(projection_changes(expected, observed, can_edit_scalar))
    if not changes:
        # Keep unfamiliar native formats fail-closed.
        changes = (ProjectionChange("scene", "unrecognized structural change"),)
    return ProjectionReview(layer, data, changes)
