"""Vulkan regression for glTF sidedness, slot isolation and back-face lighting."""

import os
from pathlib import Path
import sys

import numpy as np

os.environ["TERMIN_BACKEND"] = "vulkan"
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "examples/atmosphere"))

from termin.geombase import Quat, SrgbColor, Vec3
from termin.glb_adapters.instantiator import instantiate_glb
from termin.graphics import backend_is_compiled
from termin.render import scene_render_state
from termin.render_passes import TONEMAP_NONE
from termin_assets import PluginPreLoader

from composition import graph
from glb_mesh_fixtures import write_glb
from render import offscreen


def make_panels(path):
    data = bytearray()
    views, accessors = [], []

    def store(rows, indices=False):
        values = np.asarray(rows, dtype="<u2" if indices else "<f4")
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": values.nbytes})
        data.extend(values.tobytes())
        accessors.append({"bufferView": len(views) - 1, "componentType": 5123 if indices else 5126,
                          "count": len(rows), "type": "SCALAR" if indices else f"VEC{values.shape[1]}"})
        return len(accessors) - 1

    def panel(x, z, material):
        # glTF XY becomes Termin XZ. The right column faces away from the first camera.
        points = [(x + dx, z + dz, 0) for dx, dz in ((-.4, -.4), (.4, -.4), (.4, .4), (-.4, .4))]
        attrs = {"POSITION": store(points), "NORMAL": store([(0, 0, 1 if x < 0 else -1)] * 4)}
        if x > 0:
            attrs["TEXCOORD_0"] = store([(0, 0), (1, 0), (1, 1), (0, 1)])
        indices = [0, 1, 2, 0, 2, 3] if x < 0 else [0, 2, 1, 0, 3, 2]
        return {"attributes": attrs, "indices": store(indices, True), "material": material}

    # SolidPBR overrides on the left, two CookTorrancePBR slots on the right.
    groups = [[panel(-.5, .5, 0)], [panel(-.5, -.5, 1)], [panel(.5, .5, 0), panel(.5, -.5, 2)]]
    pbr = {"metallicFactor": 0., "roughnessFactor": 1.}
    write_glb(path, {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1, 2]}],
        "nodes": [{"mesh": i, "name": f"Node{i}"} for i in range(len(groups))],
        "meshes": [{"name": f"Mesh{i}", "primitives": group} for i, group in enumerate(groups)],
        "materials": [{"name": "Sheet", "doubleSided": True, "pbrMetallicRoughness": pbr},
                      {"name": "Front", "doubleSided": False, "pbrMetallicRoughness": pbr},
                      {"name": "Default", "pbrMetallicRoughness": pbr}],
        "bufferViews": views, "accessors": accessors,
    }, data)


class Setup:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0, 0, 0, 1)
        self.state.ambient_intensity = 0
        path = builder.project.project_root / "panels.glb"
        make_panels(path)
        rm = builder.project.resource_manager
        plugin = rm.asset_type_plugins.get_import("glb")
        entry = rm.register_file(PluginPreLoader(plugin, rm).preload(str(path)))
        asset = rm.get_asset_by_uuid(entry.uuid)
        assert asset.ensure_loaded()
        self.model = instantiate_glb(asset, scene=builder.scene)
        for name in ("SolidPBR", "CookTorrancePBR"):
            assert all(p.state.cull for p in rm.get_material(name).read_phases())
        slots = builder.scene.find_entity_by_name("Node2").get_tc_component("MeshRenderer").to_python().materials
        assert len(slots) == 2
        assert all(not p.state.cull for p in slots[0].read_phases())
        assert all(p.state.cull for p in slots[1].read_phases())
        self.sun = builder.sun(direction=(0, 1, 0), intensity=3, shadows=False)
        self.eye = builder.entity("Eye")
        camera = builder.component(self.eye, "CameraComponent").to_python()
        camera.projection_type = "orthographic"
        camera.ortho_size = 1.
        camera.near_clip = .1
        camera.far_clip = 12.
        return camera

    def look_from(self, side):
        rotation = Quat.look_rotation(Vec3(0, -side, 0), Vec3(0, 0, 1))
        self.eye.transform.set_global_position(Vec3(0, side * 3, 0))
        self.eye.transform.set_local_rotation(rotation)
        self.sun.transform.set_local_rotation(rotation)


def run():
    setup = Setup()
    with offscreen(128, 128, setup) as (resources, frame):
        for path in ("Forward", "Deferred"):
            pipeline = graph(resources, path, 1, bypass=True)
            try:
                for side in (-1, 1):
                    setup.look_from(side)
                    # Mirroring the view keeps the front-facing column on the left.
                    samples = frame(pipeline)[32::64, 32::64, :3]
                    print(path, side, samples, flush=True)
                    assert samples[0, 0].min() > .2
                    np.testing.assert_allclose(samples[0, 1], samples[0, 0], atol=.015)
                    np.testing.assert_allclose(samples[1, 0], samples[0, 0], atol=.015)
                    np.testing.assert_allclose(samples[1, 1], 0, atol=.001)
            finally:
                pipeline.destroy()

        # With lighting disabled the fog value measures the independent depth pass.
        pipeline = resources.get_pipeline_asset("HomogeneousFog").pipeline
        try:
            pipeline.get_pass("ColorGrading").set_field("method", int(TONEMAP_NONE))
            fog = pipeline.get_pass("Fog")
            fog.set_field("scattering_color", [1., 1., 1.])
            fog.set_field("max_distance", 12.)
            fog.set_field("extinction", .2)
            setup.sun.get_tc_component("LightComponent").set_field_checked("intensity", 0.)
            for side in (-1, 1):
                setup.look_from(side)
                depth = frame(pipeline)[32::64, 32::64, 0]
                np.testing.assert_allclose(depth, 1 - np.exp(-.2 * np.array([[3., 3.], [3., 12.]])), atol=.002)
        finally:
            pipeline.destroy()


if __name__ == "__main__":
    if not backend_is_compiled("vulkan"):
        raise SystemExit(77)
    run()
