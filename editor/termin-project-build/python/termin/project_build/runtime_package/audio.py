"""Export external AudioSource clips for the native audio registry."""

from __future__ import annotations

import shutil
from pathlib import Path

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic
from termin.project_build.runtime_package.package_files import (
    append_project_file_diagnostic,
    index_descriptor_sources,
)


def write_audio_clips(
    project_root: Path,
    package_dir: Path,
    clips: dict[str, str],
    resources: list[dict[str, str]],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> None:
    if not clips:
        return

    from termin.default_assets.audio.asset import AudioClipAsset

    sources = index_descriptor_sources(
        project_root, set(clips), diagnostics, "*", "audio clip", suffixes=AudioClipAsset.SUPPORTED_EXTENSIONS,
    )
    (package_dir / "audio").mkdir(parents=True, exist_ok=True)
    for uuid, name in sorted(clips.items()):
        source = sources.get(uuid)
        if source is None:
            diagnostics.append(RuntimePackageExportDiagnostic(
                "error", "audio", f"No project audio source for AudioSource.clip '{name}' with UUID '{uuid}'",
            ))
            continue
        path = f"audio/{uuid}{source.suffix.lower()}"
        try:
            shutil.copyfile(source, package_dir / path)
        except OSError as exc:
            append_project_file_diagnostic(
                diagnostics, project_root, source, f"Failed to copy audio clip '{uuid}': {exc}", level="error",
            )
            continue
        resources.append({"type": "audio_clip", "uuid": uuid, "name": name, "path": path})
