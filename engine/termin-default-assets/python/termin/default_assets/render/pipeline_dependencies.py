"""Helpers for finding asset dependencies in pipeline graph JSON."""

from __future__ import annotations

from typing import Iterable

from termin.base import log


def material_pass_references(data: dict | None) -> frozenset[tuple[str, str]]:
    """Extract (UUID, display name) without loading a pipeline or resolving a material."""
    refs = set()
    for group in ("nodes", "passes"):
        entries = data.get(group) if data else None
        if not isinstance(entries, list):
            continue
        for item in entries:
            if not isinstance(item, dict) or not any(
                item.get(field) == "MaterialPass" for field in ("type", "pass_class", "graph_type")
            ):
                continue
            for field in ("params", "data"):
                params = item.get(field)
                if not isinstance(params, dict):
                    continue
                value = params.get("material")
                uuid = value.get("uuid") if isinstance(value, dict) else None
                name = value.get("name") if isinstance(value, dict) else value
                uuid = uuid if isinstance(uuid, str) else ""
                name = name if isinstance(name, str) else ""
                if uuid or name:
                    refs.add((uuid, name))
    return frozenset(refs)


def material_pass_materials(graph_data: dict | None) -> set[str]:
    return {name for _, name in material_pass_references(graph_data) if name}


def uses_material_names(graph_data: dict | None, material_names: Iterable[str]) -> bool:
    """Return true if graph_data references any material in material_names."""
    names = set(material_names)
    if not names:
        return False
    return bool(material_pass_materials(graph_data) & names)


def _loaded_shader_materials(resource_manager, shader_name: str, shader_uuid: str):
    # Display names can be ambiguous. A missing shader may initially leave
    # only a name on an empty material, recoverable when the shader appears.
    for asset in tuple(resource_manager.iter_runtime_assets("material")):
        if not asset.is_loaded:
            continue
        material = asset.cached_data
        current = material.read() if material is not None else None
        if current is None:
            continue
        if current.shader_program_uuid:
            if current.shader_program_uuid != shader_uuid:
                continue
        elif current.shader_name != shader_name:
            continue
        yield asset, material, current


def refresh_loaded_materials_for_shader(
    resource_manager,
    shader_name: str,
    shader_uuid: str,
    program,
) -> set[str]:
    """Rebuild loaded materials that use shader_name after shader hot-reload."""
    if program is None:
        return set()

    from termin.default_assets.render.shader_asset import update_material_shader

    updated: set[str] = set()
    for material_asset, material, current in _loaded_shader_materials(resource_manager, shader_name, shader_uuid):
        material_name = material_asset.name
        try:
            update_material_shader(
                material, program, shader_name, shader_uuid, expected_version=current.version
            )
            material_asset._bump_version()
            updated.add(material_name)
        except Exception:
            log.error(
                f"[ShaderAssetPlugin] Failed to refresh material '{material_name}' "
                f"after shader reload '{shader_name}'",
                exc_info=True,
            )

    if updated:
        names = ", ".join(sorted(updated))
        log.info(f"[ShaderAssetPlugin] Refreshed materials after shader reload '{shader_name}': {names}")

    return updated


def sync_loaded_material_shader_version(resource_manager, shader_name: str, program) -> None:
    """Advance dependency versions when phase sources changed without schema changes."""
    for asset, material, current in _loaded_shader_materials(resource_manager, shader_name, program.uuid):
        try:
            material.set_shader_program_dependency(program.uuid, program.version, expected_version=current.version)
        except RuntimeError:
            log.error(
                f"[ShaderAssetPlugin] Failed to update shader dependency of '{asset.name}'",
                exc_info=True,
            )


def reload_pipelines_for_material_dependencies(resource_manager, material_names: set[str]) -> None:
    """Reload loaded pipeline assets whose MaterialPass nodes use material_names."""
    if not material_names:
        return

    reloaded_pipelines: list[str] = []
    for pipeline_name in resource_manager.list_pipeline_names():
        pipeline_asset = resource_manager.get_pipeline_asset(pipeline_name)
        if pipeline_asset is None:
            continue
        if not pipeline_asset.uses_material_names(material_names):
            continue
        if pipeline_asset.reload():
            reloaded_pipelines.append(pipeline_name)
        else:
            log.error(
                f"[ShaderAssetPlugin] Failed to reload pipeline '{pipeline_name}' "
                f"after material dependency update"
            )

    if reloaded_pipelines:
        names = ", ".join(sorted(reloaded_pipelines))
        log.info(f"[ShaderAssetPlugin] Reloaded material-dependent pipelines: {names}")
