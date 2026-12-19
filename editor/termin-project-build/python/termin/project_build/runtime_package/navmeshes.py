"""Package baked Detour assets without loading them into the editor registry."""

from pathlib import Path

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic
from termin.project_build.runtime_package.package_files import append_project_file_diagnostic, index_descriptor_sources


def write_navmeshes(
    project_root: Path,
    package_dir: Path,
    navmeshes: dict[str, str],
    resources: list[dict[str, str]],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> None:
    if not navmeshes:
        return

    from termin.navmesh import validate_detour_navmesh

    sources = index_descriptor_sources(
        project_root, set(navmeshes), diagnostics, "*", "navmesh", suffixes={".navmesh"},
    )
    for uid, name in sorted(navmeshes.items()):
        source = sources.get(uid)
        if source is None:
            diagnostics.append(RuntimePackageExportDiagnostic(
                "error", "navmeshes", f"No baked navmesh source for '{name}' with UUID '{uid}'",
            ))
            continue
        path = f"navmeshes/{uid}.navmesh"
        try:
            payload = source.read_bytes()
            validate_detour_navmesh(payload.decode("utf-8"))
            (package_dir / path).parent.mkdir(parents=True, exist_ok=True)
            (package_dir / path).write_bytes(payload)
        except (OSError, RuntimeError, ValueError) as exc:
            append_project_file_diagnostic(
                diagnostics, project_root, source, f"Cannot export navmesh '{uid}': {exc}", level="error",
            )
            continue
        resources.append({"type": "navmesh", "uuid": uid, "name": name, "path": path})
