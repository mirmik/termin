"""Review a separately generated base and an edited layer as a single proposed change."""

from __future__ import annotations

from collections import defaultdict, deque
from dataclasses import dataclass, replace
import json
from pathlib import Path
from typing import TYPE_CHECKING

from termin.base import log
from termin.project_build.common import iter_project_resource_files
from termin.scene.scene_document import SceneDocument, read_scene_chain, read_scene_document
from termin.scene.scene_overrides import LocalEdit, ResolvedSceneDocument, SceneOverrides

from .scene_projection import projection_changes, snapshot_difference
from .undo_stack import UndoCommand

if TYPE_CHECKING:
    from .scene_document_view import SceneDocumentView
    from .scene_editing_session import SceneEditingSession


_MISSING = object()


def _display(value) -> str:
    if value is _MISSING:
        return "(absent)"
    return json.dumps(value, ensure_ascii=False, separators=(", ", ": "))


@dataclass(frozen=True)
class TransferEntry:
    view: SceneDocumentView
    edit: LocalEdit
    base_value: object
    value: object

    @property
    def title(self) -> str:
        address = self.edit.address
        entity = self.view.document.entities.get(address.entity, {})
        name = entity.get("name") or address.entity or "Scene"
        field = address.field or ("Added component" if address.component else "Added entity")
        return " · ".join(part for part in (name, address.component, field) if part)

    @property
    def label(self) -> str:
        before, after = _display(self.base_value), _display(self.value)
        details = f"{self.edit.path}\nBase: {before}\nResult: {after}"
        if snapshot_difference(self.value, self.edit.value) is not None:
            details += f"\nStored: {_display(self.edit.value)}"
        return f"{self.title}\n{details}"


def _value(graph: ResolvedSceneDocument, edit: LocalEdit):
    address = edit.address
    if address.entity and (address.entity, address.component) not in graph.owners:
        return _MISSING
    try:
        return graph.value(address)
    except KeyError:
        # A missing serialized field or detached addition still has a stored edit.
        return _MISSING


def transfer_entries(session: SceneEditingSession) -> tuple[TransferEntry, ...]:
    view = session.view
    rows = []
    for edit in session.layer.local_edits():
        before = _MISSING if edit.addition else _value(session.base, edit)
        after = edit.value if edit.addition else _value(view.document, edit)
        rows.append(TransferEntry(view, edit, before, after))
    return tuple(rows)


def _dependents(root: Path, sources: tuple[SceneDocument, ...]) -> tuple[SceneDocument, ...]:
    """Visit descendants and branches sharing the generated base in parent-first order."""
    children = defaultdict(list)
    known = {doc.path for doc in sources}
    for path in iter_project_resource_files(root, "*.scene"):
        if path in known:
            continue
        # Index only the links. A broken component in an unrelated full scene
        # does not invalidate this branch. Unreadable links cannot be ignored.
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as error:
            raise ValueError(f"{path}: cannot inspect scene dependencies: {error}") from error
        layer = data.get("derived_scene") if isinstance(data, dict) else None
        base = layer.get("base") if isinstance(layer, dict) else None
        if isinstance(base, dict) and isinstance(base.get("path"), str):
            children[root / base["path"]].append(path)
    queue = deque(sources)
    result = []
    lineage = {doc.path: {a.uuid for a in sources[:i]} for i, doc in enumerate(sources, 1)}
    while queue:
        parent = queue.popleft()
        for path in children[parent.path]:
            child = read_scene_document(path)
            expected_path = parent.path.relative_to(root).as_posix()
            if child.scene is not None or child.data["derived_scene"]["base"]["path"] != expected_path:
                raise ValueError(f"{path}: base path changed during dependency discovery")
            if child.data["derived_scene"]["base"]["uuid"] != parent.uuid:
                raise ValueError(f"{child.path}: base UUID mismatch for {parent.path}")
            if child.path in known or child.path != path:
                raise ValueError(f"{child.path}: invalid dependent scene path")
            if child.uuid in lineage[parent.path]:
                raise ValueError(f"{child.path}: duplicate scene UUID {child.uuid!r}")
            lineage[child.path] = lineage[parent.path] | {child.uuid}
            known.add(child.path)
            result.append(child)
            queue.append(child)
    return tuple(result)


def _verify_files(expected: tuple[SceneDocument, ...], actual: tuple[SceneDocument, ...]) -> None:
    by_path = {doc.path: doc for doc in actual}
    for document in expected:
        other = by_path.pop(document.path, None)
        if other is None or snapshot_difference(document.data, other.data) is not None:
            raise ValueError(f"{document.path}: file differs from the reviewed version. Check the transfer again.")
    if by_path:
        raise ValueError(f"{next(iter(by_path))}: new dependent scene. Check the transfer again.")


@dataclass(frozen=True)
class TransferGuard:
    root: Path
    dependents: tuple[SceneDocument, ...]

    def verify(self, session: SceneEditingSession, *, alternate_base: SceneDocument | None = None) -> None:
        """Neither Apply nor Save may silently publish against an unreviewed generation."""
        disk = self.check_sources(self.root, session, alternate_base)
        _verify_files(self.dependents, _dependents(self.root, disk))

    @staticmethod
    def check_sources(root, session, alternate_base):
        disk = read_scene_chain(root, session.document.path)
        expected = (*session.source_files, session.document)
        if alternate_base is not None and snapshot_difference(disk[0].data, alternate_base.data) is None:
            expected = (alternate_base, *expected[1:])
        if snapshot_difference(disk[0].data, expected[0].data) is not None:
            raise ValueError(f"Publish the reviewed generation at {expected[0].path} before saving this layer.")
        _verify_files(expected, disk)
        return disk


def _differences(before: ResolvedSceneDocument, after: ResolvedSceneDocument):
    # Origins deliberately change. Compare everything the layers can still
    # address, even when it is absent from both visible engine projections.
    for uid, component in sorted(before.suppressed ^ after.suppressed, key=lambda pair: (pair[0], pair[1] or "")):
        state = "suppressed" if (uid, component) in after.suppressed else "restored"
        yield f"{uid}{'/' + component if component else ''}: {state}"
    mismatch = snapshot_difference(before.data, after.data)
    if mismatch is not None:
        changes = list(projection_changes(before, after, lambda _: False))
        if not changes:
            yield f"scene{mismatch}: serialized data differs"
        for change in changes:
            yield f"{change.path}: {change.description}"


def _check_scene(session: SceneEditingSession) -> None:
    graph = session.view.document
    if graph.diagnostics:
        issue = graph.diagnostics[0]
        raise ValueError(f"{issue.source} / {'/'.join(issue.address.keys())}: {issue.reason}")
    session.project()  # Validate required components and typed references after suppression.


@dataclass(frozen=True)
class TransferReview:
    session: SceneEditingSession
    selected: tuple[TransferEntry, ...]
    candidate_path: Path
    details: str
    checked_paths: tuple[Path, ...]
    differences: tuple[str, ...]
    proposal: SceneEditingSession | None = None
    guard: TransferGuard | None = None

    @property
    def matches(self) -> bool:
        return self.proposal is not None and not self.differences

    def action(self) -> UndoCommand:
        if not self.matches:
            raise ValueError(self.details)
        return TransferCommand(self)


def compare_transfer(
    session: SceneEditingSession, project_root: Path, candidate_path: Path, selected: tuple[TransferEntry, ...],
) -> TransferReview:
    from .scene_editing_session import SceneEditingSession

    if not selected or len({entry.edit.path for entry in selected}) != len(selected):
        raise ValueError("Select one or more distinct local edits.")
    if any(entry.view is not session.view for entry in selected):
        raise ValueError("The scene changed. Select the local edits again.")
    if session.scene is not None:
        session.check_projection()
    root = project_root.resolve()
    candidate_path = (root / candidate_path).resolve()
    documents = (*session.source_files, session.document)
    original = documents[0]
    checked = []
    differences = []
    try:
        candidate = read_scene_document(candidate_path)
        if candidate.scene is None:
            raise ValueError(f"{candidate_path}: expected a full generated scene")
        if candidate.uuid != original.uuid:
            raise ValueError(f"{candidate_path}: base UUID changed from {original.uuid!r} to {candidate.uuid!r}")
        candidate = replace(candidate, path=original.path)
        TransferGuard.check_sources(root, session, candidate)
        guard = TransferGuard(root, _dependents(root, documents))
        stripped = session.layer.without_edits(entry.edit for entry in selected)
        before = (*session.source_files, session.document.with_overrides(session.layer.local))
        after = (candidate, *session.source_files[1:], session.document.with_overrides(stripped.local))
        # Never instantiate the new base with the old additions. Their stable
        # UUIDs have just moved into the generated file.
        proposal = SceneEditingSession(after, get_prefab_by_uuid=session.prefab_lookup)
        chains = {doc.path: (before[:i], after[:i]) for i, doc in enumerate(documents, 1)}
        for doc in (session.document, *guard.dependents):
            checked.append(doc.path)
            try:
                left, right = session, proposal
                if doc is not session.document:
                    parent = root / doc.data["derived_scene"]["base"]["path"]
                    a, b = chains[parent]
                    chains[doc.path] = ((*a, doc), (*b, doc))
                    left, right = (SceneEditingSession(chain, get_prefab_by_uuid=session.prefab_lookup)
                                   for chain in chains[doc.path])
                _check_scene(left)
                _check_scene(right)
                differences.extend(f"{doc.path.relative_to(root)} · {line}"
                                   for line in _differences(left.view.document, right.view.document))
            except (ValueError, RuntimeError) as error:
                differences.append(f"{doc.path.relative_to(root)} · {error}")
    except (OSError, ValueError, RuntimeError) as error:
        differences.append(str(error))

    if differences:
        details = "Cannot transfer the selected edits.\n\n" + "\n".join(differences)
        log.warn(f"[SceneOverrides] Transfer rejected: {differences[0]}")
        return TransferReview(session, selected, candidate_path, details, tuple(checked), tuple(differences))
    details = (
        f"Selected entries in {session.document.path.name}: {len(selected)}\n"
        f"Compared with {candidate_path}\n\nMatching scenes (including hidden objects):\n"
        + "\n".join(str(path.relative_to(root)) for path in checked)
        + "\n\nApply removes only the selected entries in memory. You can undo it. "
        f"Publish the reviewed generation at {original.path} before saving the layer. "
        "The editor will not write the generator or the base."
        + "\n\n" + "\n".join(f"{row.title} · {row.edit.path}" for row in selected)
    )
    return TransferReview(session, selected, candidate_path, details, tuple(checked), (), proposal, guard)


@dataclass(frozen=True)
class _State:
    files: tuple[SceneDocument, ...]
    sources: tuple[SceneDocument, ...]
    base: ResolvedSceneDocument
    layer: SceneOverrides

    @classmethod
    def capture(cls, session: SceneEditingSession) -> _State:
        return cls(session.source_files, session._sources, session.base, session.layer)


class TransferCommand(UndoCommand):
    """The native graph is identical. Swap ownership and the matching base together."""

    def __init__(self, review: TransferReview):
        super().__init__("Transfer overrides to generator")
        self.session = review.session
        self.review = review
        self.before = _State.capture(self.session)
        self.after = _State.capture(review.proposal)
        self.first = True

    def _switch(self, previous, target):
        session = self.session
        if session.scene is not None:
            session.check_projection()
        if session.base is not previous.base or session.layer.local != previous.layer.local:
            raise ValueError("The layer changed since the transfer was reviewed.")
        session.source_files, session._sources = target.files, target.sources
        session.base, session.layer = target.base, target.layer
        session.transfer_guard = self.review.guard
        session._view = None

    def do(self):
        if self.first:
            if self.review.selected[0].view is not self.session.view:
                raise ValueError("The scene changed. Review the transfer again.")
            candidate = self.after.files[0]
            current = read_scene_document(self.review.candidate_path)
            _verify_files((candidate,), (replace(current, path=candidate.path),))
            self.review.guard.verify(self.session, alternate_base=candidate)
        self._switch(self.before, self.after)
        self.first = False

    def undo(self):
        self._switch(self.after, self.before)
