"""Default built-in runtime resource registration."""

from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING

from termin.default_assets.builtin_uuids import BUILTIN_UUIDS

if TYPE_CHECKING:
    from termin.default_assets.resource_api import DefaultAssetsResourceApiMixin


def register_builtin_shaders(rm: DefaultAssetsResourceApiMixin) -> None:
    """Register all built-in shaders.

    Material shaders are loaded from stdlib assets, not synthesized here.
    """
    return


def register_builtin_textures(rm: DefaultAssetsResourceApiMixin) -> None:
    """Register built-in placeholder textures."""
    from termin.default_assets.render.texture_asset import TextureAsset
    from termin.render.texture_handle import (
        get_normal_texture_handle,
        get_white_texture_handle,
    )

    if rm._texture_registry.get_asset("__white_1x1__") is None:
        white_texture = get_white_texture_handle()
        if white_texture.is_valid:
            white_asset = TextureAsset(
                texture_data=white_texture,
                name="__white_1x1__",
                source_path="__white_1x1__",
                uuid=white_texture.uuid,
                encoding="linear",
            )
            rm.register_texture_asset("__white_1x1__", white_asset, uuid=white_texture.uuid)

    if rm._texture_registry.get_asset("__white_srgb_1x1__") is None:
        white_srgb_texture = get_white_texture_handle("srgb")
        if white_srgb_texture.is_valid:
            white_srgb_asset = TextureAsset(
                texture_data=white_srgb_texture,
                name="__white_srgb_1x1__",
                source_path="__white_srgb_1x1__",
                uuid=white_srgb_texture.uuid,
                encoding="srgb",
            )
            rm.register_texture_asset(
                "__white_srgb_1x1__",
                white_srgb_asset,
                uuid=white_srgb_texture.uuid,
            )

    if rm._texture_registry.get_asset("__normal_1x1__") is None:
        normal_texture = get_normal_texture_handle()
        if normal_texture.is_valid:
            normal_asset = TextureAsset(
                texture_data=normal_texture,
                name="__normal_1x1__",
                source_path="__normal_1x1__",
                uuid=normal_texture.uuid,
                encoding="linear",
            )
            rm.register_texture_asset("__normal_1x1__", normal_asset, uuid=normal_texture.uuid)


def register_builtin_materials(rm: DefaultAssetsResourceApiMixin) -> None:
    """Register dependencies for built-in materials.

    Built-in material registration intentionally does not synthesize material
    assets. Standard materials live in ``termin.stdlib`` resources and must
    be registered by the asset pipeline from their ``.material`` files.
    """
    register_builtin_shaders(rm)
    register_builtin_textures(rm)


def register_builtin_meshes(rm: DefaultAssetsResourceApiMixin) -> list[str]:
    """Register built-in primitive meshes."""
    from termin.default_assets.mesh.asset import MeshAsset
    from termin.mesh import CylinderMesh, PlaneMesh, TexturedCubeMesh, UVSphereMesh

    registered: list[str] = []

    if "Cube" not in rm._mesh_assets:
        cube = MeshAsset.from_mesh3(
            TexturedCubeMesh(size=1.0), name="Cube", uuid=BUILTIN_UUIDS["Cube"]
        )
        rm.register_mesh_asset("Cube", cube, uuid=BUILTIN_UUIDS["Cube"])
        registered.append("Cube")

    if "Sphere" not in rm._mesh_assets:
        sphere = MeshAsset.from_mesh3(
            UVSphereMesh(radius=0.5, n_meridians=32, n_parallels=16),
            name="Sphere",
            uuid=BUILTIN_UUIDS["Sphere"],
        )
        rm.register_mesh_asset("Sphere", sphere, uuid=BUILTIN_UUIDS["Sphere"])
        registered.append("Sphere")

    if "Plane" not in rm._mesh_assets:
        plane = MeshAsset.from_mesh3(
            PlaneMesh(width=1.0, height=1.0), name="Plane", uuid=BUILTIN_UUIDS["Plane"]
        )
        rm.register_mesh_asset("Plane", plane, uuid=BUILTIN_UUIDS["Plane"])
        registered.append("Plane")

    if "Cylinder" not in rm._mesh_assets:
        cylinder = MeshAsset.from_mesh3(
            CylinderMesh(radius=0.5, height=1.0), name="Cylinder", uuid=BUILTIN_UUIDS["Cylinder"]
        )
        rm.register_mesh_asset("Cylinder", cylinder, uuid=BUILTIN_UUIDS["Cylinder"])
        registered.append("Cylinder")

    return registered


def register_default_pipeline(rm: DefaultAssetsResourceApiMixin) -> None:
    """Default pipeline is created by native RenderingManager on demand."""
    return


def register_triangle_pipeline(rm: DefaultAssetsResourceApiMixin) -> None:
    """Register built-in diagnostic triangle render pipeline."""
    if rm.get_pipeline_asset("Triangle") is not None:
        return

    from termin.render_framework import RenderPipeline
    from termin.render_passes import DebugTrianglePass

    pipeline = RenderPipeline(
        name="Triangle",
        _init_passes=[
            DebugTrianglePass(output_res="triangle_color", pass_name="DebugTriangle"),
        ],
    )
    pipeline.set_color_export("triangle_color", "display_linear")
    rm.register_pipeline("Triangle", pipeline, uuid=BUILTIN_UUIDS.get("TrianglePipeline"))


def deferred_prototype_pipeline_path() -> Path:
    """Return the authored graph used by the built-in deferred prototype."""
    from termin.stdlib import stdlib_root

    return stdlib_root() / "pipelines" / "DeferredPrototype.pipeline"


def register_deferred_prototype_pipeline(rm: DefaultAssetsResourceApiMixin) -> None:
    """Make the built-in prototype available through the pipeline registry."""
    name = "DeferredPrototype"
    if rm.get_pipeline_asset(name) is not None:
        return

    path = deferred_prototype_pipeline_path()
    asset = rm.get_or_create_runtime_asset(
        "pipeline",
        name=name,
        source_path=str(path),
        uuid=BUILTIN_UUIDS["DeferredPrototypePipeline"],
    )
    asset.bind_resource_manager(rm)


def register_all_builtins(rm: DefaultAssetsResourceApiMixin) -> None:
    """Register all built-in resources."""
    register_builtin_shaders(rm)
    register_builtin_textures(rm)
    register_builtin_materials(rm)
    register_builtin_meshes(rm)
    register_default_pipeline(rm)
    register_triangle_pipeline(rm)
    register_deferred_prototype_pipeline(rm)


__all__ = [
    "register_all_builtins",
    "register_builtin_materials",
    "register_builtin_meshes",
    "register_builtin_shaders",
    "register_builtin_textures",
    "register_default_pipeline",
    "register_deferred_prototype_pipeline",
    "register_triangle_pipeline",
]
