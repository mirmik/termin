"""Plan explicit repairs of unapplied entries without touching inherited documents."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING

from termin.scene import ComponentRegistry
from termin.scene.scene_overrides import FieldAddress, TRANSFORM_DEFAULTS
from termin.scene.scene_structure import Diagnostic, local_components

from .scene_structure_command import StructureCommand
from .undo_stack import UndoCommand

if TYPE_CHECKING:
    from .scene_editing_session import SceneEditingSession


@dataclass(frozen=True)
class RepairTarget:
    address: FieldAddress
    anchor: str | None = None
    source_id: str = ""
    related_fields: tuple[str, ...] = ()


def _address_label(address: FieldAddress) -> str:
    return " / ".join(part for part in (address.entity or "scene", address.component, address.field) if part)


def describe_issue(session: SceneEditingSession, issue: Diagnostic) -> str:
    source = Path(issue.source)
    scope = "Current layer" if source == session.document.path else "Inherited, read only"
    name = session.view.document.entities.get(issue.address.entity, {}).get("name")
    label = f"{name} · " if name else ""
    return (
        f"{source.name} · {label}{issue.reason}\n"
        f"{_address_label(issue.address)}\n{scope} · {source}"
    )


class OverrideRepair:
    """One diagnostic in a specific immutable layer. Selection never changes the layer."""

    def __init__(self, session: SceneEditingSession, issue: Diagnostic):
        self.session = session
        self.issue = issue
        self.address = issue.address
        self.layer = session.layer
        self.view = session.view
        self._check()
        address = self.address
        self.orphan = address.placement_key == "parent" and self.layer.owns(address)
        self.addition = address.field == "added_components" and self.layer.owns(address)
        self.patch = self.layer.local
        self.change_anchor = bool(address.placement_key and (self.orphan or self._has_owner()))

    def _check(self):
        if self.issue.source != str(self.session.document.path):
            raise ValueError("Open the owning scene to edit an inherited override.")
        if self.layer is not self.session.layer or self.issue not in self.session.diagnostics:
            raise ValueError("The scene changed. Review the current unapplied overrides again.")

    def _stored(self):
        value = self.patch
        for key in self.address.keys():
            value = value[key]
        return value

    def _added_component(self):
        records = local_components(self.patch, self.address.entity)
        return next(record for record in records if record["type"] == self.address.component)

    @property
    def saved_value(self) -> str:
        if self.addition or self.change_anchor or self.layer.owns(self.address):
            return ""
        value = self._stored()
        if self.address.component and self.address.field != "suppressed" and not self.address.placement_key:
            return f"Saved value ({value['kind']}) = {value['value']!r}"
        return f"Saved value = {value!r}"

    @property
    def removal_message(self) -> str:
        if self.orphan:
            local, _ = self.view.branch_ownership(self.address.entity)
            return f"Remove deletes the entire local branch ({len(local)} entities)."
        if self.addition:
            return f"Remove deletes the local {self.address.component} component."
        return "Remove deletes this override from the open layer."

    def remove_action(self) -> UndoCommand:
        self._check()
        address = self.address
        transition = None
        if self.orphan:
            local, inherited = self.view.branch_ownership(address.entity)
            if inherited:
                raise ValueError("Rebind the parent before deleting a branch containing inherited entities.")
            self.view.document.check_removal(set(local), self.session._kind)
            after = self.layer.remove_entities(set(local))
        elif self.addition:
            after = self.layer.remove_component(address.entity, address.component, self._added_component()["source_id"])
        else:
            after = self.layer.reset(address)
            if address.placement_key:
                transition = address
        return StructureCommand(self.session, transition, "Remove unapplied override", lambda: after)

    def _has_owner(self) -> bool:
        address = self.address
        if address.entity not in self.view.parents:
            return False
        if not address.component:
            return True
        record = self.view.document.components.get((address.entity, address.component))
        if record is None:
            return False
        if self.layer.owns(address):
            return True
        spec = self.patch["entities"][address.entity]["components"][address.component]
        return record.get("source_id") == spec["source_id"]

    def _anchors(self):
        address = self.address
        uid, name = address.entity, address.component
        if address.placement_key == "parent":
            yield RepairTarget(address)
            for parent in self.view.parents:
                cursor = parent
                while cursor is not None and cursor != uid:
                    cursor = self.view.parents[cursor]
                if cursor is None:
                    yield RepairTarget(address, parent)
            return
        if name:
            items = {r["type"]: r.get("source_id") for r in self.view.document.entities[uid]["components"]}
        else:
            items = {u: u for u in self.view.siblings(self.view.parents[uid])}
        # Valid explicit links are contiguous in the resolved sibling list.
        # Inserting after a claimed anchor is ambiguous, and inserting after
        # the end of our own chain would make a cycle.
        successors = {}
        previous = None
        for item, anchor in items.items():
            link = FieldAddress.after(uid, item) if name else FieldAddress.after(item)
            if (link != address and self.layer.contains(link)
                    and self.view.document.origins.get(link) == str(self.session.document.path)):
                successors[previous] = anchor
            previous = anchor
        tail = items[name or uid]
        while tail in successors:
            tail = successors[tail]
        for anchor in [None, *filter(None, items.values())]:
            if anchor != tail and anchor not in successors:
                yield RepairTarget(address, anchor, items[name] if name else "")

    def _destinations(self):
        address = self.address
        name, field = address.component, address.field
        if not address.entity:
            return
        if self.addition:
            requirements = ComponentRegistry.instance().requirements_of(name)
            for uid in self.view.parents:
                if (uid, name) in self.view.document.components:
                    continue
                if self.view.suppression(uid).hidden or all(
                    (uid, required) in self.view.document.components and not self.view.suppression(uid, required).hidden
                    for required in requirements
                ):
                    yield RepairTarget(FieldAddress(uid, name, field))
            return
        if self.change_anchor:
            yield from self._anchors()
            return
        if address.placement_key and self.layer.owns(address):
            return

        # A replaced component can be chosen explicitly, even at the same
        # address. Never change the identity of its other unresolved fields.
        remaining = self.layer.reset(address)
        records = remaining.local.get("entities", {})
        value = self._stored()
        for uid in self.view.parents:
            sid = ""
            fields = [field]
            if name:
                component = self.view.document.components.get((uid, name))
                if not component or not component.get("source_id"):
                    continue
                sid = component["source_id"]
                other = records.get(uid, {}).get("components", {}).get(name)
                if other and other["source_id"] != sid:
                    # All fields at this address share one source_id. Offer the
                    # replacement as a group only when every field matches.
                    if (uid == address.entity and field != "suppressed" and not address.placement_key
                            and other.keys() == {"source_id", "fields"}):
                        group = self.patch["entities"][uid]["components"][name]["fields"]
                        if all(self.session.supports_scalar(FieldAddress(uid, name, key))
                               and self.session._kind(name, key) == spec["kind"] for key, spec in group.items()):
                            related = tuple(key for key in group if key != field)
                            yield RepairTarget(address, source_id=sid, related_fields=related)
                    continue
                if field != "suppressed" and not address.placement_key:
                    if not isinstance(component.get("data"), dict):
                        continue
                    # A known property keeps its meaning even when its kind
                    # changes. Only a retired path needs a new property name.
                    keys = [field] if self.session._kind(name, field) is not None else component["data"]
                    fields = [
                        key for key in keys
                        if self.session._kind(name, key) == value["kind"]
                        and self.session.supports_scalar(FieldAddress(uid, name, key))
                    ]
            elif field not in (*TRANSFORM_DEFAULTS, "name", "visible", "flags", "layer", "suppressed", "parent", "after"):
                continue
            for key in fields:
                target = FieldAddress(uid, name, key)
                if remaining.contains(target):
                    continue
                if address.placement_key:
                    if remaining.owns(target):
                        continue
                    candidate = remaining.set(target, value, source_id=sid)
                    try:
                        resolved = self.session._resolve(candidate)
                    except ValueError:
                        continue
                    if any(d.address == target and d.source == str(self.session.document.path)
                           for d in resolved.diagnostics):
                        continue
                yield RepairTarget(target, value if address.placement_key else None, sid)

    def targets(self) -> list[RepairTarget]:
        self._check()
        return sorted(self._destinations(), key=lambda t: (
            t.address.field != self.address.field, self.target_label(t).casefold(),
        ))

    def target_label(self, target: RepairTarget) -> str:
        address = target.address
        uid = address.entity
        if self.change_anchor:
            if target.anchor is None:
                return "Scene root" if address.placement_key == "parent" else "First in list"
            if address.component:
                records = self.view.document.entities[uid]["components"]
                name = next(c["type"] for c in records if c.get("source_id") == target.anchor)
                return f"After {name}\nsource_id {target.anchor}"
            uid = target.anchor
        name = self.view.document.entities[uid].get("name") or "(unnamed)"
        if self.change_anchor:
            role = "Parent" if address.placement_key == "parent" else "After"
            hidden = self.view.suppression(uid).hidden
            return f"{role} · {name}{' · Suppressed' if hidden else ''}\n{uid}"
        hidden = self.view.suppression(uid, None if self.addition else address.component).hidden
        field = f"{address.component}.{address.field}" if address.component else address.field
        if target.related_fields:
            field += " + " + ", ".join(target.related_fields) + " (rebind together)"
        sid = f" · source_id {target.source_id}" if target.source_id else ""
        return f"{name} · {field}{' · Suppressed' if hidden else ''}\n{uid}{sid}"

    def rebind_action(self, target: RepairTarget) -> UndoCommand:
        if target not in self.targets():
            raise ValueError("This override cannot be rebound to the selected target.")
        address = target.address
        if self.addition:
            record = self._added_component()
            layer = self.layer.remove_component(self.address.entity, address.component, record["source_id"])
            after = layer.add_component(address.entity, record)
        elif address.placement_key:
            layer = self.layer if self.change_anchor else self.layer.reset(self.address)
            after = layer.set(address, target.anchor, source_id=target.source_id)
        elif address.field == "suppressed":
            after = self.layer.reset(self.address).set(address, self._stored(), source_id=target.source_id)
        else:
            stored = self._stored()
            value = stored["value"] if address.component else stored
            changes = {address: value}
            sources = [self.address]
            for key in target.related_fields:
                sibling = FieldAddress(address.entity, address.component, key)
                spec = self.patch["entities"][address.entity]["components"][address.component]["fields"][key]
                sources.append(sibling)
                changes[sibling] = spec["value"]
            return self.session._rebind_field_action(tuple(sources), changes)
        return StructureCommand(self.session, address, "Rebind override", lambda: after)
