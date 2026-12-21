"""Scene reading and runtime resource reference collection."""

from __future__ import annotations

import json
from collections.abc import Iterator
from pathlib import Path
from typing import Any

from termin.project_build.common import iter_project_resource_files
from termin.project_build.runtime_package.models import (
    RuntimePackageExportDiagnostic,
    RuntimeRefs,
)
from termin.project_build.runtime_package.package_files import project_relative_path
from termin.scene.scene_file import matches_scene_resource_reference


def resolve_entry_scene(project_root: Path, entry_scene: Path) -> Path:
    scene_path = entry_scene
    if not scene_path.is_absolute():
        scene_path = project_root / scene_path
    scene_path = scene_path.resolve()
    if not scene_path.exists():
        raise FileNotFoundError(f"Entry scene does not exist: {scene_path}")
    if scene_path.suffix.lower() != ".scene":
        raise ValueError(f"Entry scene must be a .scene file: {scene_path}")
    try:
        scene_path.relative_to(project_root)
    except ValueError as exc:
        raise ValueError(f"Entry scene is outside project root: {scene_path}") from exc
    return scene_path


def collect_runtime_refs(
    scene_data: dict[str, Any],
    diagnostics: list[RuntimePackageExportDiagnostic] | None = None,
    diagnostic_path: str = "scene.json",
    *,
    refs: RuntimeRefs | None = None,
) -> RuntimeRefs:
    if refs is None:
        refs = RuntimeRefs()
    collect_refs_recursive(scene_data, refs, "", diagnostics, "$", diagnostic_path)
    return refs


def collect_refs_recursive(
    value: Any,
    refs: RuntimeRefs,
    field_name: str,
    diagnostics: list[RuntimePackageExportDiagnostic] | None = None,
    ref_path: str = "$",
    diagnostic_path: str = "scene.json",
) -> None:
    if isinstance(value, dict):
        for kind, uid, name, _ in component_references(value, diagnostics, f"{diagnostic_path}:{ref_path}"):
            target = {
                "animation_clip": refs.animation_clips,
                "skeleton": refs.skeletons,
                "navmesh": refs.navmeshes,
                "foliage_data": refs.foliage_data,
                "audio_clip": refs.audio_clips,
            }[kind]
            target[uid] = name
        collect_pipeline_refs(value, refs, field_name)
        collect_typed_ref(value, refs, field_name, diagnostics, ref_path, diagnostic_path)
        for key, child in value.items():
            child_path = f"{ref_path}.{key}" if ref_path != "$" else f"$.{key}"
            collect_refs_recursive(
                child, refs, key, diagnostics, child_path, diagnostic_path
            )
        return
    if isinstance(value, list):
        for index, child in enumerate(value):
            collect_refs_recursive(
                child,
                refs,
                field_name,
                diagnostics,
                f"{ref_path}[{index}]",
                diagnostic_path,
            )


def _component_resource_ref(ref: object) -> tuple[str, str] | None:
    if not isinstance(ref, dict):
        return None
    uid = ref.get("uuid")
    if not isinstance(uid, str) or not uid or any(c in uid for c in "/\\:\0") or len(uid.encode()) >= 64:
        return None
    name = ref.get("name")
    return uid, name if isinstance(name, str) and name else uid


def component_references(
    component: dict[str, Any],
    diagnostics: list[RuntimePackageExportDiagnostic] | None,
    context: str,
) -> Iterator[tuple[str, str, str, str]]:
    """Only interpret references without a kind marker in their owning component fields."""
    data = component.get("data")
    if not isinstance(data, dict):
        return
    component_type = component.get("type")
    if component_type == "AnimationPlayer":
        clips = data.get("clips", [])
        if not isinstance(clips, list):
            if diagnostics is not None:
                diagnostics.append(RuntimePackageExportDiagnostic(
                    "error", f"{context}.data.clips", "AnimationPlayer.clips must be a list",
                ))
            return
        kind = "animation_clip"
        entries = [(f"clips[{i}]", clip) for i, clip in enumerate(clips)]
    elif component_type == "SkeletonController" and data.get("skeleton") is not None:
        kind = "skeleton"
        entries = [("skeleton", data["skeleton"])]
    elif component_type in ("NavMeshKeeperComponent", "DetourPathfindingWorldComponent"):
        navmesh = data.get("navmesh")
        if navmesh is None or navmesh == {} or navmesh == {"type": "none"}:
            return
        kind = "navmesh"
        entries = [("navmesh", navmesh)]
    elif component_type == "FoliageLayerComponent":
        foliage = data.get("foliage")
        # foliage_data_handle reads a bare UUID as well as the saved {uuid, name}.
        if isinstance(foliage, str):
            foliage = {"uuid": foliage}
        if foliage is None or (isinstance(foliage, dict) and foliage.get("uuid") == ""):
            return
        kind = "foliage_data"
        entries = [("foliage", foliage)]
    elif component_type == "AudioSource" and data.get("clip") is not None:
        kind = "audio_clip"
        entries = [("clip", data["clip"])]
    else:
        return
    for field, ref in entries:
        path = f"{context}.data.{field}"
        resource = _component_resource_ref(ref)
        if resource is None:
            if diagnostics is not None:
                label = kind.replace("_", " ")
                diagnostics.append(RuntimePackageExportDiagnostic(
                    "error", path, f"{component_type}.{field} requires a valid {label} UUID",
                ))
            continue
        yield kind, resource[0], resource[1], path


def collect_typed_ref(
    value: dict[str, Any],
    refs: RuntimeRefs,
    field_name: str,
    diagnostics: list[RuntimePackageExportDiagnostic] | None = None,
    ref_path: str = "$",
    diagnostic_path: str = "scene.json",
) -> None:
    uuid_value = value.get("uuid")
    type_value = value.get("type")
    if not isinstance(uuid_value, str) or uuid_value == "":
        return
    if type_value != "uuid":
        return

    name_value = value.get("name")
    name = name_value if isinstance(name_value, str) and name_value != "" else uuid_value

    if value.get("kind") == "texture":
        refs.textures[uuid_value] = name
        return

    mesh_reason = resource_ref_match_reason(value, field_name, "mesh")
    if mesh_reason is not None:
        refs.meshes[uuid_value] = name
    else:
        append_rejected_legacy_ref_diagnostic(
            diagnostics,
            legacy_resource_ref_reason(value, field_name, "mesh"),
            "mesh",
            ref_path,
            diagnostic_path,
        )
    material_reason = resource_ref_match_reason(value, field_name, "material")
    if material_reason is not None:
        refs.materials[uuid_value] = name
    else:
        append_rejected_legacy_ref_diagnostic(
            diagnostics,
            legacy_resource_ref_reason(value, field_name, "material"),
            "material",
            ref_path,
            diagnostic_path,
        )
    sprite_reason = resource_ref_match_reason(value, field_name, "sprite_asset")
    if sprite_reason is not None:
        refs.sprites[uuid_value] = name
    if value.get("kind") == "sprite_animation_clip":
        refs.sprite_animation_clips[uuid_value] = name
    if value.get("kind") == "tile_map_asset":
        refs.tile_maps[uuid_value] = name
    ui_document_reason = resource_ref_match_reason(
        value, field_name, "ui_document"
    )
    if ui_document_reason is not None:
        refs.ui_documents[uuid_value] = name


def collect_pipeline_refs(
    value: dict[str, Any], refs: RuntimeRefs, field_name: str = ""
) -> None:
    pipeline_uuid = value.get("pipeline_uuid")
    pipeline_name = value.get("pipeline_name")
    if isinstance(pipeline_uuid, str) and pipeline_uuid != "":
        name = pipeline_name if isinstance(pipeline_name, str) and pipeline_name != "" else pipeline_uuid
        refs.pipelines[pipeline_uuid] = name
        return

    # Canonical render-mount serialization stores strong template references as
    # {"uuid": ...} entries under pipeline_templates.
    if field_name == "pipeline_templates":
        uuid_value = value.get("uuid")
        name_value = value.get("name")
        if isinstance(uuid_value, str) and uuid_value != "":
            name = name_value if isinstance(name_value, str) and name_value != "" else uuid_value
            refs.pipelines[uuid_value] = name


def collect_project_material_refs(
    project_root: Path,
    refs: RuntimeRefs,
    diagnostics: list[RuntimePackageExportDiagnostic],
    *,
    excluded: set[str],
) -> None:
    for path in iter_project_material_paths(project_root):
        try:
            with open(path, "r", encoding="utf-8") as f:
                data = json.load(f)
        except Exception as exc:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="warning",
                    path=project_relative_path(project_root, path),
                    message=f"Runtime exporter failed to inspect material asset: {exc}",
                )
            )
            continue

        if not isinstance(data, dict):
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="warning",
                    path=project_relative_path(project_root, path),
                    message="Runtime exporter skipped material asset because JSON root is not an object",
                )
            )
            continue

        uuid_value = data.get("uuid")
        if not isinstance(uuid_value, str) or uuid_value == "":
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="warning",
                    path=project_relative_path(project_root, path),
                    message="Runtime exporter skipped material asset because it has no uuid",
                )
            )
            continue

        if uuid_value not in excluded:
            refs.materials[uuid_value] = path.stem


def iter_project_material_paths(project_root: Path):
    yield from iter_project_resource_files(project_root, "*.material")


def looks_like_mesh_ref(value: dict[str, Any], field_name: str) -> bool:
    return resource_ref_match_reason(value, field_name, "mesh") is not None


def looks_like_material_ref(value: dict[str, Any], field_name: str) -> bool:
    return resource_ref_match_reason(value, field_name, "material") is not None


def resource_ref_match_reason(
    value: dict[str, Any],
    field_name: str,
    resource_type: str,
) -> str | None:
    try:
        return "explicit" if matches_scene_resource_reference(value, resource_type) else None
    except KeyError as error:
        raise ValueError(f"Unsupported runtime resource ref type: {resource_type}") from error


def legacy_resource_ref_reason(
    value: dict[str, Any],
    field_name: str,
    resource_type: str,
) -> str | None:
    if field_name == resource_type:
        return "legacy field name"

    name_value = value.get("name")
    if isinstance(name_value, str) and resource_type in name_value.lower():
        return "legacy resource name"

    return None


def append_rejected_legacy_ref_diagnostic(
    diagnostics: list[RuntimePackageExportDiagnostic] | None,
    reason: str | None,
    resource_type: str,
    ref_path: str,
    diagnostic_path: str = "scene.json",
) -> None:
    if diagnostics is None or reason is None:
        return
    if resource_type == "mesh":
        canonical_hint = "kind='tc_mesh' or role='mesh'"
    elif resource_type == "material":
        canonical_hint = "kind='tc_material' or role='material'"
    else:
        raise ValueError(f"Unsupported runtime resource ref type: {resource_type}")
    diagnostics.append(
        RuntimePackageExportDiagnostic(
            level="error",
            path=diagnostic_path,
            message=(
                f"Runtime exporter rejected legacy {resource_type} resource ref from {reason} "
                f"at {ref_path}; add {canonical_hint} to the uuid ref"
            ),
        )
    )
