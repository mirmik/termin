"""Write a small saved scene for the SDK lighting workflow into a scratch project."""

import sys

from termin.geombase import SrgbColor
from termin.player import GenerationSession, open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state


def generate(project_file):
    with open_authoring_project(project_file) as project, GenerationSession(project, "generate_lighting") as gen:
        path = "Scenes/Probe.scene"
        builder = SceneBuilder(project, gen.output(path), scene_uuid="453df0a1-5499-4ad9-87a2-07aa766ccc9d")
        state = scene_render_state(builder.scene)
        state.ambient_srgb_color = SrgbColor(0.82, 0.9, 1, 1)
        state.ambient_intensity = 0.8
        builder.mesh("floor", name="Floor", position=(0, 0, -0.1), scale=(14, 8, 0.2), bake_static=True,
                     color=(0.68, 0.73, 0.8), material="CookTorrancePBR")
        canopy = builder.entity("canopy", name="Canopy", position=(-3, 0, 0))
        builder.mesh("roof", name="Roof", parent=canopy, position=(0, 0, 2.6), scale=(6, 6, 0.2),
                     bake_static=True, visible_in_camera=False, material="CookTorrancePBR")
        for x in (-2.8, 2.8):
            for y in (-2.8, 2.8):
                builder.mesh(f"pier/{x}/{y}", parent=canopy, position=(x, y, 1.25), scale=(0.25, 0.25, 2.5),
                             color=(0.25, 0.36, 0.53), bake_static=True)
        for key, x in (("indoor", -3), ("outdoor", 3)):
            # These movable objects receive the field and never block the bake.
            builder.mesh(key, "Sphere", position=(x, 0, 0.7), scale=(1.4, 1.4, 1.4), color=(1.0, 0.52, 0.2))
        builder.sun(direction=(0.4, 0.2, -1), intensity=0.65)
        builder.camera("Camera", eye=(0, -12, 11), target=(0, 0, 0.4))
        builder.save()
        gen.commit()
        return project.project_root / path


if __name__ == "__main__":
    print(generate(sys.argv[1]))
