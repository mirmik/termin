"""Resolve source documents before runtime resource discovery and serialization."""

from __future__ import annotations

from functools import cached_property
from pathlib import Path
from typing import TYPE_CHECKING

from termin.project_build.common import iter_project_resource_files
from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
from termin.scene.scene_document import read_scene_chain

if TYPE_CHECKING:
    from termin.prefab import PrefabAsset
    from termin.project_modules.scene_source import SceneSource


def _check_active_overrides(source: SceneSource) -> None:
    graph = source.resolved
    if graph is None or not graph.diagnostics:
        return

    order = {str(doc.path): index for index, doc in enumerate(source.documents)}
    for issue in graph.diagnostics:
        address = issue.address
        applied = graph.origins.get(address)
        if applied is not None and order[applied] > order[issue.source]:
            continue  # A later layer supplied the effective value.
        uid = address.entity
        if address.field != "suppressed" and (uid, address.component) in graph.suppressed:
            continue
        # A detached addition with a missing parent is absent from the projection
        # too. Only an explicit suppression in its final ancestry excuses a loss.
        while uid and (uid, None) not in graph.suppressed:
            uid = graph.parents.get(uid)
        if uid:
            continue
        raise ValueError(
            f"{source.documents[-1].path}: unapplied override in {issue.source} "
            f"at {'/'.join(address.keys())}: {issue.reason}"
        )


class PackageSceneReader:
    """One project and one set of explicit scene roots per export."""

    def __init__(self, project_root: Path):
        self._root = project_root
        self.layer_materials: set[str] = set()

    @cached_property
    def _prefab_paths(self) -> dict[str, list[Path]]:
        # Direct package exports need no running editor or global asset catalogue.
        from termin.prefab import create_import_plugin

        plugin = create_import_plugin()
        paths: dict[str, list[Path]] = {}
        for path in iter_project_resource_files(self._root, "*.prefab"):
            result = plugin.preload(str(path))
            if result is not None and result.uuid:
                paths.setdefault(result.uuid, []).append(path)
        return paths

    def _lookup_prefab(self, uuid: str) -> PrefabAsset | None:
        from termin.prefab import PrefabAsset

        paths = self._prefab_paths.get(uuid)
        if not paths:
            return None
        if len(paths) > 1:
            raise ValueError(f"duplicate prefab UUID {uuid!r}: {', '.join(map(str, paths))}")
        return PrefabAsset.from_file(paths[0])

    def read(self, path: Path) -> dict:
        from termin.bootstrap import bootstrap_player
        from termin.project_modules.scene_source import assemble_scene

        documents = read_scene_chain(self._root, path)
        if documents[-1].scene is None:
            bootstrap_player()
        source = assemble_scene(documents, self._lookup_prefab)
        _check_active_overrides(source)
        data = source.checked_data()
        if source.resolved is not None:
            # Distinguish references removed by composition from unrelated
            # materials loaded by name. Never merge source refs into the package.
            for document in documents:
                payload = document.scene if document.scene is not None else document.overrides
                self.layer_materials.update(collect_runtime_refs(payload).materials)
            self.layer_materials.update(collect_runtime_refs(source.resolved.data).materials)
        return data
