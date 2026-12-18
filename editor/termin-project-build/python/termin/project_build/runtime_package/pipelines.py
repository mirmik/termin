"""Compile authored pipelines into canonical runtime template descriptors."""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from termin.project_build.common import iter_project_resource_files
from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic
from termin.project_build.runtime_package.package_files import (
    append_project_file_diagnostic,
    project_relative_path,
)
from termin.project_build.runtime_package.shaders import (
    ENGINE_ATMOSPHERE_RECONSTRUCT_CLOUDS_SHADER_UUID,
    ENGINE_ATMOSPHERE_RECONSTRUCT_SHADER_UUID,
    ENGINE_ATMOSPHERE_SHADER_UUID,
    ENGINE_CLOUD_SHADOW_SHADER_UUID,
    ENGINE_DEPTH_SHADER_UUID,
    ENGINE_HOMOGENEOUS_FOG_SCENE_MSAA4_SHADER_UUID,
    ENGINE_HOMOGENEOUS_FOG_SCENE_SHADER_UUID,
    ENGINE_HOMOGENEOUS_FOG_SHADER_UUID,
    ENGINE_STANDARD_DEFERRED_LIGHTING_CLOUDS_SHADER_UUID,
    ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_CLOUDS_SHADER_UUID,
    ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_SHADER_UUID,
    ENGINE_STANDARD_DEFERRED_LIGHTING_SHADER_UUID,
    ENGINE_SUNLIT_ATMOSPHERE_CLOUDS_SHADER_UUID,
    ENGINE_SUNLIT_ATMOSPHERE_SCENE_MSAA4_SHADER_UUID,
    ENGINE_SUNLIT_ATMOSPHERE_SCENE_SHADER_UUID,
    ENGINE_SUNLIT_ATMOSPHERE_SHADER_UUID,
)
from termin.stdlib import stdlib_root


PIPELINE_TEMPLATE_SUFFIX = ".pipeline-template"


def resolve_named_pipeline_refs(
    project_root: Path,
    scene_data: dict[str, Any],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> None:
    """Resolve name-only render targets to authored assets before packaging."""
    from termin.default_assets.render.pipeline_plugin import PipelineImportPlugin

    scene = scene_data.get("scene", scene_data)
    if not isinstance(scene, dict):
        return
    extensions = scene.get("extensions")
    if not isinstance(extensions, dict):
        return
    mount = extensions.get("render_mount")
    if not isinstance(mount, dict):
        return
    targets = mount.get("render_target_configs")
    if not isinstance(targets, list):
        return
    preloader = PipelineImportPlugin()
    for target in targets:
        if not isinstance(target, dict) or target.get("pipeline_uuid"):
            continue
        name = target.get("pipeline_name")
        # RenderingManager creates these aliases directly.
        if not isinstance(name, str) or name in {"", "Default", "(Default)"}:
            continue
        source = find_pipeline_source(project_root, "", name, diagnostics)
        if source is None:
            continue
        result = preloader.preload(str(source))
        if result is None or not result.uuid:
            append_project_file_diagnostic(
                diagnostics,
                project_root,
                _project_pipeline_path(project_root, source),
                f"Runtime exporter could not resolve the UUID of pipeline '{name}'",
                level="error",
            )
            continue
        target["pipeline_uuid"] = result.uuid


@dataclass(frozen=True)
class CompiledPipelineExport:
    """A compiled asset kept alive for shader-closure collection."""

    uuid: str
    name: str
    resource_path: str
    asset: Any
    builtin_shader_uuids: frozenset[str]


def _pipeline_builtin_shaders(template: Any) -> frozenset[str]:
    """Include graph-specific engine programs and select the deferred sample variant."""
    samples = {resource["name"]: resource["samples"] for resource in template.resources}
    views = template.resource_views
    shaders = set()

    def sample_count(name: str) -> int:
        return samples.get(views[name]["parent"] if name in views else name, 1)

    for item in template.passes:
        if item["type"] == "DepthPass":
            shaders.add(ENGINE_DEPTH_SHADER_UUID)
        if item["type"] == "HomogeneousFogPass":
            params = json.loads(item["parameters"] or "{}")
            output = params["output_res"]
            if output in template.fbo_compositions:
                output = template.fbo_compositions[output]["color"]
            count = sample_count(output)
            if params.get("linear_depth_res"):
                if count != 1:
                    raise ValueError(f"{item['name']} requires a 1x output with linear inverse depth")
                shaders.add(ENGINE_HOMOGENEOUS_FOG_SHADER_UUID)
            elif count in (1, 4):
                shaders.add(ENGINE_HOMOGENEOUS_FOG_SCENE_MSAA4_SHADER_UUID if count == 4
                            else ENGINE_HOMOGENEOUS_FOG_SCENE_SHADER_UUID)
            else:
                raise ValueError(f"{item['name']} requires a 1x or 4x output with scene depth")
        if item["type"] == "AtmospherePass":
            shaders.add(ENGINE_ATMOSPHERE_SHADER_UUID)
        if item["type"] == "CloudShadowPass":
            shaders.add(ENGINE_CLOUD_SHADOW_SHADER_UUID)
        if item["type"] == "SunlitAtmospherePass":
            params = json.loads(item["parameters"] or "{}")
            scene_depth = not params.get("linear_depth_res", "linear_depth")
            if scene_depth or params.get("atmosphere_res"):
                if not params.get("cloud_shadow_res") or params.get("half_resolution") or params.get("show_sample_count"):
                    raise ValueError(f"{item['name']} requires a cloud map and full-resolution colour output")
            if scene_depth:
                output = params["output_res"]
                if output in template.fbo_compositions:
                    output = template.fbo_compositions[output]["color"]
                count = sample_count(output)
                if count not in (1, 4):
                    raise ValueError(f"{item['name']} requires a 1x or 4x output with scene depth")
                shaders.add(ENGINE_SUNLIT_ATMOSPHERE_SCENE_MSAA4_SHADER_UUID if count == 4
                            else ENGINE_SUNLIT_ATMOSPHERE_SCENE_SHADER_UUID)
                continue
            shaders.add(
                ENGINE_SUNLIT_ATMOSPHERE_CLOUDS_SHADER_UUID
                if params.get("cloud_shadow_res") else ENGINE_SUNLIT_ATMOSPHERE_SHADER_UUID
            )
            if params.get("half_resolution"):
                shaders.add(
                    ENGINE_ATMOSPHERE_RECONSTRUCT_CLOUDS_SHADER_UUID
                    if params.get("cloud_shadow_res") else ENGINE_ATMOSPHERE_RECONSTRUCT_SHADER_UUID
                )
        if item["type"] != "StandardDeferredLightingPass":
            continue
        params = json.loads(item["parameters"] or "{}")
        count = sample_count(params["output_res"])
        if count not in (1, 4) or sample_count(params["background_res"]) != 1 or any(
            sample_count(params[field]) != count
            for field in ("base_ao_res", "normal_rough_res", "metal_emit_res", "depth_res")
        ):
            raise ValueError(f"{item['name']} requires matching 1x or 4x G-buffer and HDR samples and a 1x background")
        if params.get("cloud_shadow_res"):
            shaders.add(
                ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_CLOUDS_SHADER_UUID
                if count == 4 else ENGINE_STANDARD_DEFERRED_LIGHTING_CLOUDS_SHADER_UUID
            )
        else:
            shaders.add(
                ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_SHADER_UUID
                if count == 4 else ENGINE_STANDARD_DEFERRED_LIGHTING_SHADER_UUID
            )
    return frozenset(shaders)


def write_pipelines(
    project_root: Path,
    package_dir: Path,
    pipelines: dict[str, str],
    resources: list[dict[str, str]],
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> list[CompiledPipelineExport]:
    if not pipelines:
        return []

    pipeline_dir = package_dir / "pipelines"
    pipeline_dir.mkdir(parents=True, exist_ok=True)

    compiled: list[CompiledPipelineExport] = []
    resource_manager = _pipeline_resource_manager(diagnostics)
    if resource_manager is None:
        return compiled

    for uuid_value, name in sorted(pipelines.items()):
        source = find_pipeline_source(project_root, uuid_value, name, diagnostics)
        if source is None or not source.is_file():
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=f"pipelines/{uuid_value}{PIPELINE_TEMPLATE_SUFFIX}",
                    message=(
                        f"Runtime exporter could not find pipeline asset "
                        f"'{name}' ({uuid_value})"
                    ),
                )
            )
            continue

        try:
            from termin.default_assets.render.pipeline_asset import PipelineAsset

            asset = PipelineAsset(name=name, source_path=source, uuid=uuid_value)
            asset.bind_resource_manager(resource_manager)
            pipeline_template = asset.canonical_resource
            if pipeline_template is None:
                raise ValueError("authored pipeline did not produce a compiled template")
            passes = pipeline_template.passes
            unsupported = [
                item.get("name") or item.get("type") or "<unnamed>"
                for item in passes
                if item.get("type") == "UnknownPass"
            ]
            if unsupported:
                raise ValueError(
                    "pipeline contains unsupported pass contracts: " + ", ".join(unsupported)
                )
            builtin_shader_uuids = _pipeline_builtin_shaders(pipeline_template)
            payload = bytes(pipeline_template.serialize())
            if not payload:
                raise ValueError("compiled pipeline template descriptor is empty")
        except Exception as exc:
            diagnostics.append(
                RuntimePackageExportDiagnostic(
                    level="error",
                    path=project_relative_path(project_root, _project_pipeline_path(project_root, source)),
                    message=f"Runtime exporter failed to compile pipeline asset: {exc}",
                )
            )
            continue

        target_name = safe_package_stem(uuid_value or name)
        resource_path = f"pipelines/{target_name}{PIPELINE_TEMPLATE_SUFFIX}"
        target = package_dir / resource_path
        target.write_bytes(payload)
        resources.append(
            {
                "type": "pipeline",
                "uuid": uuid_value,
                "name": name,
                "path": resource_path,
            }
        )
        compiled.append(
            CompiledPipelineExport(
                uuid=uuid_value,
                name=name,
                resource_path=resource_path,
                asset=asset,
                builtin_shader_uuids=builtin_shader_uuids,
            )
        )
    return compiled


def _pipeline_resource_manager(
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> Any | None:
    try:
        from termin.bootstrap import bootstrap_player
        from termin.default_assets.resource_manager import DefaultResourceManager

        bootstrap_player()
        resource_manager = DefaultResourceManager.instance()
        return resource_manager
    except Exception as exc:
        diagnostics.append(
            RuntimePackageExportDiagnostic(
                level="error",
                path="pipelines",
                message=f"Runtime exporter failed to initialize pipeline compiler: {exc}",
            )
        )
        return None


def safe_package_stem(value: str) -> str:
    result = []
    for ch in value:
        if ch.isalnum() or ch in ("-", "_", "."):
            result.append(ch)
        else:
            result.append("_")
    stem = "".join(result).strip("._")
    return stem or "pipeline"


def find_pipeline_source(
    project_root: Path,
    uuid_value: str,
    name: str,
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> Path | None:
    pipeline_paths = list(_iter_pipeline_sources(project_root))

    if uuid_value:
        matches = [
            path for path in pipeline_paths
            if _read_pipeline_uuid(project_root, path, diagnostics) == uuid_value
        ]
        if matches:
            return _unique_source(project_root, matches, f"UUID '{uuid_value}'", diagnostics)

    if name:
        expected = f"{name}.pipeline"
        matches = [path for path in pipeline_paths if path.name == expected]
        if matches:
            return _unique_source(project_root, matches, f"name '{name}'", diagnostics)

    return None


def _read_pipeline_uuid(
    project_root: Path,
    source: Path,
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> str | None:
    for path, kind in (
        (source.with_suffix(source.suffix + ".meta"), "pipeline metadata"),
        (source, "pipeline asset"),
    ):
        if not path.is_file():
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(data, dict):
                raise ValueError("JSON root is not an object")
        except (OSError, ValueError) as exc:
            append_project_file_diagnostic(
                diagnostics,
                project_root,
                _project_pipeline_path(project_root, path),
                f"Runtime exporter failed to inspect {kind}: {exc}",
            )
            continue
        uuid_value = data.get("uuid")
        if isinstance(uuid_value, str) and uuid_value:
            return uuid_value
    return None


def _unique_source(
    project_root: Path,
    matches: list[Path],
    identity: str,
    diagnostics: list[RuntimePackageExportDiagnostic],
) -> Path | None:
    if len(matches) == 1:
        return matches[0]
    paths = [
        project_relative_path(project_root, _project_pipeline_path(project_root, path))
        for path in matches
    ]
    diagnostics.append(RuntimePackageExportDiagnostic(
        level="error",
        path=paths[0],
        message=f"Duplicate pipeline {identity}: {', '.join(paths)}",
    ))
    return None


def _project_pipeline_path(project_root: Path, source: Path) -> Path:
    """Use the synchronized asset path in diagnostics for an SDK source."""
    if source.is_relative_to(project_root):
        return source
    return project_root / "stdlib" / source.relative_to(stdlib_root())


def _iter_pipeline_sources(project_root: Path):
    project_paths = set(iter_project_pipeline_paths(project_root))
    yield from sorted(project_paths)

    standard_library = stdlib_root()
    for source in sorted((standard_library / "pipelines").rglob("*.pipeline")):
        synchronized = project_root / "stdlib" / source.relative_to(standard_library)
        if synchronized not in project_paths:
            yield source


def iter_project_pipeline_paths(project_root: Path):
    yield from iter_project_resource_files(project_root, "*.pipeline")
