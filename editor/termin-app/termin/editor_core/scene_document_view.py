"""Addressable rows of the complete authoring graph, including suppressed branches."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING

from termin.geombase import GeneralPose3, Quat, Vec3
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, SceneOverrides

if TYPE_CHECKING:
    from .scene_editing_session import SceneEditingSession


@dataclass(frozen=True)
class DocumentEntity:
    session: SceneEditingSession
    uuid: str

    def value(self, field: str):
        return self.session.view.document.value(FieldAddress(self.uuid, None, field))

    def pose(self) -> GeneralPose3:
        return GeneralPose3(
            lin=Vec3(*self.value("transform.position")),
            ang=Quat(*self.value("transform.rotation")),
            scale=Vec3(*self.value("transform.scale")),
        )


@dataclass(frozen=True)
class DocumentComponent:
    session: SceneEditingSession
    uuid: str
    type_name: str

    @property
    def source_type(self) -> str:
        return self.type_name

    def get_field(self, path: str):
        return self.session.view.document.value(FieldAddress(self.uuid, self.type_name, path))

    def supports(self, path: str) -> bool:
        return self.session.can_edit_scalar(FieldAddress(self.uuid, self.type_name, path))


@dataclass(frozen=True)
class Suppression:
    own: bool
    local: bool
    source: str
    ancestor: str
    editable: bool

    @property
    def hidden(self) -> bool:
        return self.own or bool(self.ancestor)

    @property
    def label(self) -> str:
        parts = []
        if self.source:
            action = "Suppressed" if self.own else "Restored"
            parts.append(f"{action} · {self.source}")
        if self.ancestor:
            parts.append(f"Hidden by {self.ancestor}")
        return " · ".join(parts)

    def actions(self) -> list[tuple[str, str]]:
        if not self.editable:
            return []
        actions = [("restore", "Restore") if self.own else ("suppress", "Suppress")]
        if self.local:
            actions.append(("reset-suppression", "Reset Suppression"))
        return actions


SUPPRESSION_VALUES = {"suppress": True, "restore": False, "reset-suppression": None}


class SceneDocumentView:
    """A view for one immutable layer. Missing-parent orphans are not scene roots."""

    def __init__(self, layer: SceneOverrides, document: ResolvedSceneDocument):
        self.layer = layer
        self.document = document
        self.parents: dict[str, str | None] = {}
        self._hidden_by: dict[str, str | None] = {}

        def visit(nodes, parent, hidden_by):
            for node in nodes:
                uid = node["uuid"]
                self.parents[uid] = parent
                self._hidden_by[uid] = hidden_by
                cause = uid if (uid, None) in document.suppressed else hidden_by
                visit(node.get("children", ()), uid, cause)

        visit(document.data.get("entities", ()), None, None)

    def siblings(self, parent: str | None) -> list[str]:
        nodes = (self.document.data.get("entities", ()) if parent is None
                 else self.document.entities[parent].get("children", ()))
        return [node["uuid"] for node in nodes]

    def branch_ownership(self, uid: str) -> tuple[list[str], list[str]]:
        """Local deletions and inherited suppressions, in tree order including hidden rows."""
        local, inherited = [], []

        def visit(item):
            owned = self.layer.owns(FieldAddress.after(item))
            (local if owned else inherited).append(item)
            for child in self.siblings(item):
                visit(child)

        visit(uid)
        return local, inherited

    def suppression(self, uid: str, component: str | None = None) -> Suppression:
        address = FieldAddress(uid, component, "suppressed")
        doc = self.document
        owner = self._hidden_by[uid]
        editable = True
        if component:
            record = doc.components[uid, component]
            editable = bool(record.get("source_id"))
            if (uid, None) in doc.suppressed:
                owner = uid
        source = doc.origins.get(address)
        ancestor = ""
        if owner is not None:
            reason = FieldAddress(owner, None, "suppressed")
            name = doc.entities[owner].get("name") or owner
            ancestor = f"{name} · {Path(doc.origin(reason)).name}"
        return Suppression(
            own=doc.value(address), local=self.layer.contains(address),
            source=Path(source).name if source else "", ancestor=ancestor,
            editable=editable and not any(issue.address == address for issue in doc.diagnostics),
        )
