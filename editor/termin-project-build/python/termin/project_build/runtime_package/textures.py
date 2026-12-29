"""Runtime texture asset export."""

from __future__ import annotations

import json
import shutil
from dataclasses import dataclass
from pathlib import Path

from termin.project_build.common import iter_project_resource_files
from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic
from termin.project_build.runtime_package.package_files import project_relative_path, write_json


# Keep this contract aligned with termin-image, which decodes package texture
# bytes in both the Python and native runtime loaders.
SUPPORTED_TEXTURE_SUFFIXES = {".jpeg", ".jpg", ".png", ".webp"}
_IMPORT_SETTING_NAMES = (
    "flip_x",
    "flip_y",
    "transpose",
    "filter",
    "mipmaps",
    "wrap",
    "encoding",
    "alpha_mode",
)


@dataclass(frozen=True)
class GLBTextureSource:
    name: str
    suffix: str
    data: bytes
    settings: dict


def write_textures(
    project_root: Path,
    package_dir: Path,
    textures: dict[str, str],
    resources: list[dict[str, str]],
    diagnostics: list[RuntimePackageExportDiagnostic],
    glb_sources: dict[str, GLBTextureSource] | None = None,
) -> None:
    if not textures:
        return

    texture_sources, rejected_uuids = index_project_texture_sources(project_root, set(textures), diagnostics)
    texture_dir = package_dir / "textures"
    texture_dir.mkdir(parents=True, exist_ok=True)

    for uuid_value, name in sorted(textures.items()):
        source_path = texture_sources.get(uuid_value)
        dependency = glb_sources.get(uuid_value) if glb_sources else None
        if uuid_value in rejected_uuids:
            continue
        if source_path is not None:
            import_settings = read_texture_import_settings(project_root, source_path, diagnostics)
            suffix = source_path.suffix.lower()
        elif dependency is not None:
            suffix = dependency.suffix
            import_settings = {
                "flip_x": False, "flip_y": True, "transpose": False, "alpha_mode": "straight", **dependency.settings,
            }
        else:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=f"textures/{uuid_value}.texture.json",
                    message=(
                        "Runtime exporter could not export texture because no project texture source "
                        f"with UUID '{uuid_value}' was found"
                    ),
                )
            )
            continue

        if import_settings is None:
            continue

        source_rel_path = f"textures/{uuid_value}{suffix}"
        source_output_path = package_dir / source_rel_path
        spec_rel_path = f"textures/{uuid_value}.texture.json"
        try:
            if source_path is not None:
                shutil.copyfile(source_path, source_output_path)
            else:
                source_output_path.write_bytes(dependency.data)
        except OSError as exc:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=project_relative_path(project_root, source_path) if source_path else source_rel_path,
                    message=f"Runtime exporter failed to copy texture source: {exc}",
                )
            )
            continue

        write_json(
            package_dir / spec_rel_path,
            {
                "uuid": uuid_value,
                "name": name or uuid_value,
                "source_path": source_rel_path,
                "import_settings": import_settings,
            },
        )
        resources.append(
            {
                "type": "texture",
                "uuid": uuid_value,
                "name": name or uuid_value,
                "path": spec_rel_path,
            }
        )


def collect_material_texture_refs(
    material_spec: dict[str, object],
    textures: dict[str, str],
    diagnostics: list[RuntimePackageExportDiagnostic],
    material_path: str,
) -> None:
    textures.update(validate_material_textures(material_spec, material_path, diagnostics))


def validate_material_textures(
    material_spec: dict[str, object],
    material_path: str,
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> dict[str, str]:
    """Validate all slot bindings and return only the assets that need packaging."""
    textures: dict[str, str] = {}
    values = material_spec.get("textures")
    if values is None:
        return textures
    if not isinstance(values, dict):
        diagnostics.append(
            RuntimePackageExportDiagnostic(
                level="error",
                path=material_path,
                message="Runtime material field 'textures' must be an object when present",
            )
        )
        return textures

    for slot_name, value in values.items():
        context = f"{material_path}:textures.{slot_name}"
        if not isinstance(slot_name, str) or slot_name == "":
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=material_path,
                    message="Runtime material texture slot name must be a non-empty string",
                )
            )
            continue
        if not isinstance(value, dict):
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=context,
                    message="Runtime material texture reference must be an object",
                )
            )
            continue
        kind = value.get("kind")
        if kind == "builtin":
            if value.get("name") not in ("normal", "white"):
                diagnostics.append(
                    RuntimePackageExportDiagnostic(
                        "error", context, "Runtime builtin material texture must be 'normal' or 'white'",
                    )
                )
            continue
        if kind == "render_target":
            target = value.get("target")
            if not isinstance(target, str) or not target or "\x00" in target:
                diagnostics.append(
                    RuntimePackageExportDiagnostic(
                        "error", context, "Runtime render_target texture requires a non-empty target name",
                    )
                )
            if value.get("channel") not in ("color", "depth"):
                diagnostics.append(
                    RuntimePackageExportDiagnostic(
                        "error", context, "Runtime render_target texture channel must be 'color' or 'depth'",
                    )
                )
            continue
        if kind != "asset":
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=context,
                    message="Runtime material texture reference kind must be 'asset', 'builtin' or 'render_target'",
                )
            )
            continue
        uuid_value = value.get("uuid")
        if not isinstance(uuid_value, str) or uuid_value == "":
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=context,
                    message="Runtime material asset texture reference must contain a non-empty UUID",
                )
            )
            continue
        name = value.get("name")
        textures[uuid_value] = name if isinstance(name, str) and name != "" else uuid_value
    return textures


def index_project_texture_sources(
    project_root: Path,
    required_uuids: set[str],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> tuple[dict[str, Path], set[str]]:
    result: dict[str, Path] = {}
    rejected_uuids: set[str] = set()
    if not required_uuids:
        return result, rejected_uuids

    for source_path in iter_project_asset_paths(project_root):
        metadata_path = Path(f"{source_path}.meta")
        if not metadata_path.is_file():
            continue
        try:
            metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="warning",
                    path=project_relative_path(project_root, metadata_path),
                    message=f"Runtime exporter failed to inspect asset metadata: {exc}",
                )
            )
            continue
        if not isinstance(metadata, dict):
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="warning",
                    path=project_relative_path(project_root, metadata_path),
                    message="Runtime exporter skipped asset metadata because JSON root is not an object",
                )
            )
            continue
        uuid_value = metadata.get("uuid")
        if not isinstance(uuid_value, str) or uuid_value not in required_uuids:
            continue
        if source_path.suffix.lower() not in SUPPORTED_TEXTURE_SUFFIXES:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=project_relative_path(project_root, source_path),
                    message=(
                        "Runtime exporter does not support texture source format "
                        f"'{source_path.suffix.lower()}' for UUID '{uuid_value}'"
                    ),
                )
            )
            rejected_uuids.add(uuid_value)
            continue
        previous = result.get(uuid_value)
        if previous is not None:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=project_relative_path(project_root, source_path),
                    message=(
                        f"Runtime exporter found duplicate project texture UUID '{uuid_value}' "
                        f"also used by {project_relative_path(project_root, previous)}"
                    ),
                )
            )
            result.pop(uuid_value, None)
            rejected_uuids.add(uuid_value)
            continue
        result[uuid_value] = source_path
    return result, rejected_uuids


def iter_project_asset_paths(project_root: Path):
    for path in sorted(iter_project_resource_files(project_root)):
        if path.suffix.lower() != ".meta":
            yield path


def read_texture_import_settings(
    project_root: Path,
    source_path: Path,
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> dict[str, object] | None:
    metadata_path = Path(f"{source_path}.meta")
    try:
        metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        diagnostics.append(
            RuntimePackageExportDiagnostic(
                level="error",
                path=project_relative_path(project_root, metadata_path),
                message=f"Runtime exporter failed to read texture import settings: {exc}",
            )
        )
        return None
    if not isinstance(metadata, dict):
        diagnostics.append(
            RuntimePackageExportDiagnostic(
                level="error",
                path=project_relative_path(project_root, metadata_path),
                message="Runtime exporter texture metadata root must be an object",
            )
        )
        return None
    if "color_space" in metadata:
        diagnostics.append(
            RuntimePackageExportDiagnostic(
                level="error",
                path=project_relative_path(project_root, metadata_path),
                message=(
                    "Runtime exporter texture metadata field 'color_space' is obsolete; "
                    "rename it to 'encoding'"
                ),
            )
        )
        return None

    defaults: dict[str, object] = {
        "flip_x": False,
        "flip_y": True,
        "transpose": False,
        "filter": "linear",
        "mipmaps": False,
        "wrap": "clamp",
        "encoding": "srgb",
        "alpha_mode": "straight",
    }
    allowed_strings = {
        "filter": {"linear", "nearest"},
        "wrap": {"clamp", "repeat"},
        "encoding": {"srgb", "linear"},
        "alpha_mode": {"straight", "opaque"},
    }
    settings: dict[str, object] = {}
    for key in _IMPORT_SETTING_NAMES:
        value = metadata.get(key, defaults[key])
        expected = defaults[key]
        valid = (
            isinstance(value, bool)
            if isinstance(expected, bool)
            else isinstance(value, str) and value in allowed_strings[key]
        )
        if not valid:
            requirement = (
                "boolean"
                if isinstance(expected, bool)
                else f"one of {sorted(allowed_strings[key])}"
            )
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=project_relative_path(project_root, metadata_path),
                    message=(
                        f"Runtime exporter texture import setting '{key}' "
                        f"must be {requirement}"
                    ),
                )
            )
            return None
        settings[key] = value
    return settings
