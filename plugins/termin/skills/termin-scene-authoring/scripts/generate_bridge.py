"""Generate a playable bridge and a reusable span in a new or empty directory."""

import argparse
from pathlib import Path

from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.prefab.asset import PrefabAsset
from termin.prefab.persistence import PrefabPersistence
from termin.render import scene_render_state


SPAN = 3.2
SPAN_UUID = "b040aee8-3603-4898-9d8e-5cea3668379e"
STEEL = (0.13, 0.25, 0.34)
PAINT = (0.96, 0.34, 0.12)


def build_span(builder: SceneBuilder):
    root = builder.entity("span", name="Span")
    deck = builder.mesh("deck", name="Deck", parent=root, position=(0, 0, 1),
                        scale=(SPAN, 2.4, 0.24), color=(0.91, 0.79, 0.59))
    # The unit box inherits the entity's scale just like the unit Cube mesh.
    builder.component(deck, "ColliderComponent", collider_type="Box", box_size=[1, 1, 1])

    for side, y in (("left", -1.08), ("right", 1.08)):
        builder.mesh(f"beam-{side}", parent=root, position=(0, y, 0.78),
                     scale=(SPAN, 0.24, 0.28), color=STEEL)
        builder.mesh(f"rail-{side}", parent=root, position=(0, y, 1.82),
                     scale=(SPAN, 0.11, 0.12), color=PAINT)
        for end, x in (("west", -1.28), ("east", 1.28)):
            builder.mesh(f"post-{side}-{end}", parent=root, position=(x, y, 1.45),
                         scale=(0.14, 0.14, 0.7), color=STEEL)
        builder.mesh(f"pier-{side}", parent=root, position=(0, y, 0.30),
                     scale=(0.55, 0.46, 0.72), color=STEEL)
    return root


def generate(project_file: Path, output: Path) -> None:
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError(f"Example output directory must be empty: {output}")

    with open_authoring_project(project_file) as project:
        # Keep the prototype in memory. All three spans in the level are instances.
        source = SceneBuilder(project, scene_uuid=SPAN_UUID)
        path = output / "Span.prefab"
        PrefabPersistence().save(build_span(source), path, uuid=SPAN_UUID)
        prefab = PrefabAsset.from_file(path)

        builder = SceneBuilder(project, output / "Bridge.scene", scene_uuid="1342ebcc-7430-4043-9799-fb2388424be3")
        for key, x in (("centre", 0), ("west", -SPAN), ("east", SPAN)):
            prefab.instantiate(scene=builder.scene, name=key.title(), position=(x, 0, 0), placement_key=key)

        builder.mesh("water", position=(0, 0, -0.15), scale=(10.8, 5.2, 0.30), color=(0.10, 0.57, 0.64))
        builder.mesh("marker", "Sphere", position=(0, 0, 1.55), scale=(0.86, 0.86, 0.86), color=PAINT)
        builder.sun(direction=(-1, 2, -3), intensity=1.1)
        scene_render_state(builder.scene).ambient_intensity = 0.28
        builder.camera("Camera", eye=(6, -12, 7), target=(0, 0, 0.85))
        print(builder.save())
        print(path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", required=True, type=Path, help="Path to the project's .terminproj")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.project, args.output.resolve())
