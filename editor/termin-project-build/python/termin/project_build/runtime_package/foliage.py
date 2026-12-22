"""Export referenced foliage placements without touching the live asset registry."""

from pathlib import Path
import shutil

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic
from termin.project_build.runtime_package.package_files import append_project_file_diagnostic, index_descriptor_sources


def write_foliage_data(
    project_root: Path,
    package_dir: Path,
    foliage_data: dict[str, str],
    resources: list[dict[str, str]],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> None:
    if not foliage_data:
        return

    from termin.foliage import validate_foliage_file

    sources = index_descriptor_sources(
        project_root, set(foliage_data), diagnostics, "*", "foliage_data", suffixes={".tfoliage"},
    )
    for uid, name in sorted(foliage_data.items()):
        source = sources.get(uid)
        if source is None:
            diagnostics.append(RuntimePackageExportDiagnostic(
                "error", "foliage", f"No foliage data source for '{name}' with UUID '{uid}'",
            ))
            continue
        path = f"foliage/{uid}.tfoliage"
        target = package_dir / path
        try:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
            validate_foliage_file(target)
        except (OSError, RuntimeError, ValueError) as exc:
            append_project_file_diagnostic(
                diagnostics, project_root, source, f"Cannot export foliage data '{uid}': {exc}", level="error",
            )
            target.unlink(missing_ok=True)
            continue
        resources.append({"type": "foliage_data", "uuid": uid, "name": name, "path": path})
