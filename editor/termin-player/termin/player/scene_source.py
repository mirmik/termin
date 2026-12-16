"""One read-only source graph for inspection, validation and preview."""

from __future__ import annotations

from dataclasses import dataclass
from functools import cache
from pathlib import Path
from typing import TYPE_CHECKING

from termin.inspect import InspectRegistry
from termin.player.authoring_cli import resolve_authoring_project
from termin.prefab.scene_layers import reconcile_scene_prefabs
from termin.scene import ComponentRegistry
from termin.scene.scene_document import SceneDocument, read_scene_chain, read_scene_document
from termin.scene.scene_overrides import FieldAddress, ResolvedSceneDocument, resolve_scene_chain
from termin.scene.scene_structure import ProjectionIssue, projection_issues

if TYPE_CHECKING:
    from termin.default_assets.resource_manager import DefaultResourceManager


def read_scene_sources(path: Path, project_root: Path | None = None) -> tuple[SceneDocument, ...]:
    """Only derived documents need a project boundary. Keep external trial scenes readable."""
    if path.suffix.lower() != ".scene":
        raise ValueError(f"{path}: expected a .scene file")
    document = read_scene_document(path)
    if document.scene is not None:
        return (document,)
    if project_root is None:
        project_root = resolve_authoring_project(None, document.path).parent
    return read_scene_chain(project_root, document)


def _location(file: str, address: FieldAddress) -> dict:
    location = {"file": file, "field": address.field}
    if address.entity:
        location["entity_uuid"] = address.entity
    if address.component:
        location["component_type"] = address.component
    return location


@dataclass(frozen=True)
class SceneSource:
    documents: tuple[SceneDocument, ...]
    data: dict
    resolved: ResolvedSceneDocument | None = None
    issues: tuple[ProjectionIssue, ...] = ()
    unverified_types: tuple[str, ...] = ()

    @property
    def chain(self) -> list[dict]:
        return [{"file": str(doc.path), "uuid": doc.uuid} for doc in self.documents]

    def owner(self, address: FieldAddress) -> str:
        if self.resolved is None:
            return str(self.documents[-1].path)
        return self.resolved.origin(address)

    def diagnostics(self) -> list[dict]:
        if self.resolved is None:
            return []
        rows = []
        for problem in self.resolved.diagnostics:
            address = problem.address
            code, reason = "unapplied_override", problem.reason
            if problem.missing_kind and address.component in self.unverified_types:
                code = "unverified_override"
                reason = f"project type unavailable, field not checked: {reason}"
            rows.append({"code": code, **_location(problem.source, address), "message": reason})
        for issue in self.issues:
            rows.append({"code": issue.code, **_location(self.owner(issue.address), issue.address),
                         "message": issue.reason})
        return rows

    def checked_data(self) -> dict:
        """An invalid projection can still be inspected as a document, but cannot be instantiated."""
        if self.issues:
            issue = self.issues[0]
            path = str(self.documents[-1].path)
            owner = self.owner(issue.address)
            location = path if path == owner else f"{path} (from {owner})"
            raise ValueError(f"{location}: {issue}")
        return self.data


def assemble_scene(
    documents: tuple[SceneDocument, ...], resources: DefaultResourceManager | None = None,
) -> SceneSource:
    """Use the current type registry. Only a project session can refresh prefab revisions."""
    top = documents[-1]
    if top.scene is not None:
        # Legacy full graphs may lack entity IDs. Their existing readers accept
        # them without the stable identities required by scene inheritance.
        return SceneSource(documents, top.scene)

    registry = ComponentRegistry.instance()

    @cache
    def fields(name: str) -> dict[str, str]:
        return {info.path: info.kind for info in InspectRegistry.instance().all_fields(name)}

    def kind_of(name: str, field: str) -> str | None:
        return fields(name).get(field)

    try:
        # Keep the original documents for --document, even when a prefab changed.
        sources = documents
        if resources is not None:
            sources = reconcile_scene_prefabs(documents, resources.get_prefab_by_uuid, kind_of)
        graph = resolve_scene_chain(sources, kind_of)
        data = graph.to_scene_data(top.uuid)
        issues = tuple(projection_issues(data, kind_of, registry.requirements_of))
    except (ValueError, RuntimeError) as error:
        raise ValueError(f"{top.path}: {error}") from error

    unverified = ()
    if resources is None:
        unverified = tuple(sorted({name for _, name in graph.components if not registry.has(name)}))
    return SceneSource(documents, data, graph, issues, unverified)
