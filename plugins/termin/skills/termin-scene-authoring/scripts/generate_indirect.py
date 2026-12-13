"""Generate a small gallery for comparing sky-only and RGB bakes in a scratch project."""

import argparse

from termin.geombase import SrgbColor
from termin.player import GenerationSession, open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state
from termin.render_components import MeshRenderer


def generate(project_file, *, night=False):
    with open_authoring_project(project_file) as project, GenerationSession(project, "generate_indirect") as gen:
        path = "Scenes/Gallery.scene"
        builder = SceneBuilder(project, gen.output(path), scene_uuid="45067d88-5c0d-4471-be1d-b0efcd8b08d1")
        state = scene_render_state(builder.scene)
        state.ambient_srgb_color = SrgbColor(0.85, 0.9, 1, 1)
        state.ambient_intensity = 0.0 if night else 0.7
        stone = (0.75, 0.74, 0.71)
        graphite = (0.19, 0.21, 0.25)

        def box(key, xyz, size, color=stone, *, visible=True):
            return builder.mesh(key, position=xyz, scale=size, color=color, bake_static=True,
                                visible_in_camera=visible, material="CookTorrancePBR")

        box("Floor", (0, 0, -0.15), (13, 9, 0.3))
        box("Gallery wall", (0, 3.2, 3), (13, 0.4, 6))
        box("Lintel", (0, 2.65, 4.4), (12, 0.7, 0.6), graphite)
        for i in range(-4, 5):
            box(f"Flute {i}", (i * 0.32, 2.87, 2.05), (0.17, 0.26, 4.1))
        # A camera cutaway under a roof with a narrow skylight down the middle.
        for side, sign, light, tint in (
            ("West", -1, (1.0, 0.43, 0.12), (0.72, 0.21, 0.085)),
            ("East", 1, (0.07, 0.7, 1.0), (0.065, 0.36, 0.53)),
        ):
            box(side + " wall", (6.1 * sign, 0, 3), (0.4, 6.4, 6), tint)
            box(side + " roof", (3.5 * sign, 0, 4.95), (6.0, 6.8, 0.3), visible=False)
            box(side + " pier", (1.85 * sign, 1.9, 2.4), (0.6, 2.2, 4.8))
            box(side + " recess", (4.0 * sign, 2.85, 2.05), (3.1, 0.3, 4.1), graphite)
            panel = box(side + " emitter", (4.0 * sign, 2.6, 2.0), (2.5, 0.18, 3.2), light)
            material = panel.get_component(MeshRenderer).get_overridden_material()
            material.set_uniform_srgb_color("u_emission_color", SrgbColor(*light, 1))
            material.set_uniform_float("u_emission_intensity", 0.0 if night and sign > 0 else 3.2)
            for i in range(5):
                box(f"{side} rib {i}", ((3.0 + 0.5 * i) * sign, 2.32, 2.05), (0.18, 0.28, 4.1), graphite)
            box(side + " seat", (3.9 * sign, 0.2, 0.24), (2.5, 1.6, 0.48), graphite)
            box(side + " cap", (3.9 * sign, 0.2, 0.56), (2.85, 1.8, 0.16))
            # Movable objects sample indirect light without contributing to the bake.
            builder.mesh(side + " sphere", "Sphere", position=(3.9 * sign, 0.2, 1.48),
                         scale=(1.68, 1.68, 1.68), color=(0.93, 0.93, 0.93))
        for i in range(3):
            box(f"Step {i}", (0, 0.25, 0.105 + 0.21 * i), (2.8 - 0.46 * i, 3.0 - 0.46 * i, 0.21))
        builder.mesh("Centre sphere", "Sphere", position=(0, 0.25, 1.63),
                     scale=(2, 2, 2), color=(0.93, 0.93, 0.93))
        if not night:
            builder.sun(direction=(0.2, 0.16, -1), intensity=2)
        builder.camera("Camera", eye=(0, -12, 3.3), target=(0, 0.8, 1.85), fov_y=31)
        builder.save()
        gen.commit()
        return project.project_root / path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project_file")
    parser.add_argument("--night", action="store_true", help="Only the warm panel emits light")
    print(generate(**vars(parser.parse_args())))
