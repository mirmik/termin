"""Report the vertical limits of the first MeshComponent on each entity."""

import argparse
from pathlib import Path

from termin.engine import SceneKey, SceneRole
from termin.geombase import Vec3
from termin.mesh.components import MeshComponent
from termin.player import open_authoring_project
from termin.project import project_scene_identity
from termin_assets.data_asset import without_implicit_asset_metadata_writes


def measure(scene):
    meshes = {}
    for entity in scene.get_all_entities():
        component = entity.get_component(MeshComponent)
        if component is None:
            continue
        mesh = component.get_mesh()
        if not mesh.is_valid:
            raise RuntimeError(f"No mesh for {entity.name} ({entity.uuid})")
        if mesh.uuid not in meshes:
            vertices = mesh.vertices
            if vertices is None or not len(vertices):
                raise RuntimeError(f"No vertices in mesh {mesh.uuid}")
            meshes[mesh.uuid] = vertices

        offset = component.get_mesh_offset_matrix().to_double()
        world = entity.transform
        heights = [
            world.transform_point(offset.transform_point(Vec3(*v))).z
            for v in meshes[mesh.uuid]
        ]
        yield entity.name, entity.uuid, min(heights), max(heights)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="Trusted .terminproj file")
    parser.add_argument("scene", type=Path, help="Scene path relative to the project")
    args = parser.parse_args()
    with without_implicit_asset_metadata_writes(), open_authoring_project(args.project) as project:
        identity = project_scene_identity(project.project_root, args.scene)
        key = SceneKey(identity, SceneRole.AUTHORING)
        room = project.scene_manager.load_scene(key, str(project.project_root / identity))
        if room is None:
            raise RuntimeError(f"Unable to load {identity}")
        for name, uuid, low, high in measure(room):
            print(f"{name}\t{uuid}\t{low:.6f}\t{high:.6f}")
