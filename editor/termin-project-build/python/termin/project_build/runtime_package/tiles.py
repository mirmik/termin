"""Export the map, tileset and sprite closure of scene tilemap references."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from typing import TypeVar
from urllib.parse import quote

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic
from termin.project_build.runtime_package.package_files import append_project_file_diagnostic, index_descriptor_sources


_DescriptorT = TypeVar("_DescriptorT")


def _read_descriptors(
    project_root: Path,
    required: set[str],
    extension: str,
    label: str,
    parse: Callable[[str], _DescriptorT],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> dict[str, tuple[Path, str, _DescriptorT]]:
    result = {}
    sources = index_descriptor_sources(project_root, required, diagnostics, f"*{extension}", label)
    for uuid in sorted(required):
        source = sources.get(uuid)
        if source is None:
            diagnostics.append(RuntimePackageExportDiagnostic(
                level="error", path=f"tiles/{quote(uuid, safe='')}{extension}",
                message=f"Runtime exporter could not find {label} UUID '{uuid}'",
            ))
            continue
        try:
            text = source.read_text(encoding="utf-8")
            parsed = parse(text)
        except (OSError, ValueError, RuntimeError) as exc:
            append_project_file_diagnostic(
                diagnostics, project_root, source, f"Runtime exporter rejected {label}: {exc}", level="error",
            )
            continue
        result[uuid] = source, text, parsed
    return result


def _write_descriptor(
    package_dir: Path,
    uuid: str,
    name: str,
    extension: str,
    type_id: str,
    text: str,
    resources: list[dict[str, str]],
) -> None:
    output_rel = f"tiles/{quote(uuid, safe='')}{extension}"
    output = package_dir / output_rel
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(text, encoding="utf-8")
    resources.append({"type": type_id, "uuid": uuid, "name": name, "path": output_rel})


def write_tile_assets(
    project_root: Path,
    package_dir: Path,
    maps: dict[str, str],
    sprites: dict[str, str],
    resources: list[dict[str, str]],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> None:
    if not maps:
        return

    from termin.render_components import parse_tile_map_json, parse_tile_set_json

    descriptors = _read_descriptors(
        project_root, set(maps), ".tilemap", "TileMapAsset", parse_tile_map_json, diagnostics,
    )
    tilesets = _read_descriptors(
        project_root, {refs[0] for _, _, refs in descriptors.values()},
        ".tileset", "TileSetAsset", parse_tile_set_json, diagnostics,
    )
    for uuid, (source, text, tiles) in tilesets.items():
        for sprite_uuid in tiles.values():
            sprites.setdefault(sprite_uuid, sprite_uuid)
        _write_descriptor(package_dir, uuid, source.stem, ".tileset", "tile_set_asset", text, resources)
    for uuid, (source, text, (tileset_uuid, tiles)) in descriptors.items():
        tileset = tilesets.get(tileset_uuid)
        if tileset is None:
            continue
        missing = sorted(set(tiles) - tileset[2].keys())
        if missing:
            append_project_file_diagnostic(
                diagnostics, project_root, source,
                f"TileMapAsset references unknown tile IDs in tileset '{tileset_uuid}': {', '.join(missing)}",
                level="error",
            )
            continue
        _write_descriptor(package_dir, uuid, maps[uuid], ".tilemap", "tile_map_asset", text, resources)
