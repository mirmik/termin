"""Half-resolution atmospheric transfer at an exactly one-pixel silhouette."""

import json
from contextlib import ExitStack

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.render import Atmosphere, scene_render_state

from cloud_shadows import configure
from density import flat
from render import offscreen


WIDTH, HEIGHT = 127, 79
PIXEL = 0.05


class Setup:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0, 0, 0, 1)
        self.state.ambient_srgb_color = SrgbColor(1, 1, 1, 1)
        self.state.ambient_intensity = 1
        if not builder.asset("mesh", "Cube").ensure_loaded():
            raise RuntimeError("Cannot load occluders")
        # The centre column is odd, so the low-resolution raster entirely
        # misses this rod. A second edge has a foreground anchor on one side.
        builder.mesh("rod", position=(0, 2.05, 0), scale=(PIXEL, 0.1, 12), color=(0.12, 0.21, 0.35))
        builder.mesh("block", position=(2, 6.05, 0), scale=(2, 0.1, 12), color=(0.18, 0.2, 0.4))
        self.eye = builder.entity("eye")
        camera = builder.component(self.eye, "CameraComponent").to_python()
        camera.projection_type = "orthographic"
        camera.ortho_size = HEIGHT * PIXEL / 2
        camera.near_clip = 0.1
        camera.far_clip = 64
        return camera


def run(output):
    setup = Setup()
    metrics = {}
    with offscreen(WIDTH, HEIGHT, setup) as (resources, frame), ExitStack() as stack:
        for name in ("SunlitAtmosphere", "CloudShadows"):
            graph, node = configure(resources, name, stack)
            data = metrics[name] = {}
            node.set_field("step_size", 0.36)
            node.set_field("light_steps", 8)

            def draw(half, refine=True, skip=False, graph=graph, node=node):
                node.set_field("half_resolution", half)
                node.set_field("refine_edges", refine)
                node.set_field("skip_empty", skip)
                image = frame(graph)
                if not np.isfinite(image).all():
                    raise RuntimeError("Non-finite transfer")
                return image

            def check(label, actual, expected, limit=0, data=data):
                data[label] = float(np.max(np.abs(actual - expected)))
                np.testing.assert_allclose(actual, expected, rtol=0, atol=limit, equal_nan=False, err_msg=label)

            air = Atmosphere()
            setup.state.atmosphere = air
            setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(1, 0, 0), 0))
            clear = draw(False)
            check("empty", draw(True), clear)
            air.scattering_color = (0.8, 0.7, 0.55)
            flat(air.lower, -10, 10, 0.14)
            setup.state.atmosphere = air
            full = draw(False)
            simple, refined = draw(True, False), draw(True)
            center = WIDTH // 2
            data["unresolved"] = float(np.mean(np.abs(simple[:, center, :3] - full[:, center, :3])))
            if data["unresolved"] <= 0.1:
                raise RuntimeError("The reference rod must be invisible to the half-resolution pass")
            check("refined", refined, full, 0.001)
            check("alpha", refined[..., 3], full[..., 3])
            check("switch", draw(False), full)
            node.set_field("fog_enabled", False)
            check("disabled", draw(True), clear)
            node.set_field("fog_enabled", True)
            # Two separated slabs and a glowing ellipsoid in the gap.
            flat(air.lower, 0, 2.1, 0.14)
            flat(air.upper, 6.2, 8.9, 0.25)
            air.local_fog.center = (-1, 7, 4)
            air.local_fog.radii = (1, 1, 1)
            air.local_emission = (0.25, 0.1, 0.02)
            setup.state.atmosphere = air
            setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(1, 0, 0), 0.52))
            check("skip_full", draw(False, skip=True), draw(False))
            check("skip_half", draw(True, skip=True), draw(True))
            print(name, data, flush=True)
    (output / "reconstruction.json").write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")
