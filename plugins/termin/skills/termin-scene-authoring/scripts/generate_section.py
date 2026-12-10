"""Write a small example scene and prefab to a separate output directory."""

import argparse
from pathlib import Path
from uuid import UUID, uuid5

from termin.bootstrap import bootstrap_runtime
from termin.default_assets.builtin_uuids import BUILTIN_UUIDS
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.materials import TcMaterial
from termin.mesh import tc_mesh_declare
from termin.mesh.components import MeshComponent
from termin.prefab.persistence import PrefabPersistence
from termin.render_components import MeshRenderer
from termin.scene import Entity


NAMESPACE = UUID("c7dce665-e8ea-4f3d-af93-9e5535d12574")


def generate(output: Path) -> None:
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError(f"Example output directory must be empty: {output}")

    bootstrap_runtime()
    manager = SceneManager()
    try:
        key = SceneKey("Section", SceneRole.AUTHORING)
        scene = manager.create_scene(key)
        scene.uuid = str(uuid5(NAMESPACE, "scene"))
        section = scene.add(Entity("Section", uuid=str(uuid5(NAMESPACE, "section"))))
        section.transform.set_local_scale(6.0, 2.0, 0.25)
        mesh = MeshComponent()
        mesh.mesh = tc_mesh_declare(BUILTIN_UUIDS["Cube"], "Cube")
        section.add_component(mesh).source_id = str(uuid5(NAMESPACE, "mesh"))
        material = TcMaterial.declare("00000000-0001-0000-0001-000000000003", "NormalizedPBR")
        section.add_component(MeshRenderer(material=material)).source_id = str(uuid5(NAMESPACE, "renderer"))

        scene_path = output / "Section.scene"
        prefab_path = output / "Section.prefab"
        if not manager.save_scene(key, str(scene_path)):
            raise OSError(f"Could not save {scene_path}")
        PrefabPersistence().save(section, prefab_path, uuid=str(uuid5(NAMESPACE, "prefab")))
        print(scene_path)
        print(prefab_path)
    finally:
        manager.close_all_scenes()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    generate(parser.parse_args().output.resolve())
