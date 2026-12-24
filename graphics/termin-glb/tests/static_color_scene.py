"""Offscreen SDK regression for untextured, textured and vertex-coloured GLB triangles."""

import os
from pathlib import Path
import struct
import sys
from time import monotonic

import numpy as np

os.environ["TERMIN_BACKEND"] = "vulkan"
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "examples/atmosphere"))

from termin.geombase import SrgbColor
from termin.glb_adapters.instantiator import instantiate_glb
from termin.graphics import backend_is_compiled
from termin.image import write_png_rgba8_file
from termin.lighting import ShadowSettings
from termin.render import scene_render_state
from termin.render_passes import TONEMAP_NONE
from termin_assets import PluginPreLoader

from composition import graph
from glb_mesh_fixtures import write_glb
from render import offscreen, srgb8


BASE = np.array([0.75, 0.5, 0.375])
COLORS = np.array([[1., .125, .25], [.25, 1., .25], [.5, .25, 1.]])
CENTERS = (-2, -1, 0, 1, 2)
WIDTH, HEIGHT = 500, 200


def make_model(path):
    data = bytearray()
    accessors, views = [], []

    def store(rows):
        values = np.asarray(rows, dtype="<f4")
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": values.nbytes})
        data.extend(values.tobytes())
        accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": len(rows),
                          "type": f"VEC{values.shape[1]}"})
        return len(accessors) - 1

    # Single sheets must cast shadows even from the side normally culled by ShadowPass.
    data.extend(struct.pack("<3Hxx", 0, 1, 2))
    views.append({"buffer": 0, "byteOffset": 0, "byteLength": 6})
    accessors.append({"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR"})
    normals = store([(0, 0, 1)] * 3)
    coords = store([(0, 0), (1, 0), (.5, 1)])
    color = store(COLORS)

    def triangle(center, *, uv=False, rgb=False, textured=False):
        attrib = {"POSITION": store([(center - .4, .1, 0), (center + .4, .1, 0), (center, .9, 0)]),
                  "NORMAL": normals}
        if uv:
            attrib["TEXCOORD_0"] = coords
        if rgb:
            attrib["COLOR_0"] = color
        return {"attributes": attrib, "indices": 0, "material": int(textured), "mode": 4}

    # Alternate the small and full mesh interfaces. The right pair shares
    # a vertex layout but the last primitive has no COLOR_0.
    primitives = [
        [triangle(-2)],
        [triangle(-1, rgb=True)],
        [triangle(0, uv=True, textured=True)],
        [triangle(1, uv=True, rgb=True), triangle(2, uv=True)],
    ]
    material = {"baseColorFactor": [*BASE, 1.], "metallicFactor": 0., "roughnessFactor": 1.}
    doc = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": list(range(len(primitives)))}],
        "nodes": [{"mesh": i, "name": f"Node{i}"} for i in range(len(primitives))],
        "meshes": [{"name": f"Patch{i}", "primitives": group} for i, group in enumerate(primitives)],
        "materials": [{"name": "Plain", "doubleSided": True, "pbrMetallicRoughness": material},
                      {"name": "Mapped", "doubleSided": True,
                       "pbrMetallicRoughness": {**material, "baseColorTexture": {"index": 0}}}],
        "textures": [{"source": 0}], "images": [{"uri": "green.png"}],
        "bufferViews": views, "accessors": accessors,
    }
    write_png_rgba8_file(path.with_name("green.png"), np.array([[[0, 255, 0, 255]]], dtype=np.uint8))
    write_glb(path, doc, data)


class Setup:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0, 0, 0, 1)
        self.state.ambient_srgb_color = SrgbColor(1, 1, 1, 1)
        self.state.ambient_intensity = 1
        self.state.shadow_settings = ShadowSettings(ShadowSettings.METHOD_HARD, 1, 0)
        source = builder.project.project_root / "patches.glb"
        make_model(source)
        rm = builder.project.resource_manager
        plugin = rm.asset_type_plugins.get_import("glb")
        entry = rm.register_file(PluginPreLoader(plugin, rm).preload(str(source)))
        asset = rm.get_asset_by_uuid(entry.uuid)
        assert asset.ensure_loaded()
        self.model = instantiate_glb(asset, scene=builder.scene)
        self.builder = builder
        eye = builder.entity("Eye", position=(0, -3, 0))
        camera = builder.component(eye, "CameraComponent").to_python()
        camera.projection_type = "orthographic"
        camera.ortho_size = 1.0
        camera.near_clip = .1
        camera.far_clip = 12.
        return camera

    def add_receiver(self):
        self.state.ambient_intensity = 0
        assert self.builder.asset("mesh", "Cube").ensure_loaded()
        self.receiver = self.builder.mesh("Receiver", position=(0, 1.05, 0), scale=(6, .1, 3),
                                          color=(.7, .7, .7))
        sun = self.builder.sun(direction=(0, 1, -1), intensity=4, shadows=True)
        light = sun.get_tc_component("LightComponent")
        light.set_field_checked("shadows_map_resolution", 2048)
        light.set_field_checked("cascade_count", 1)
        light.set_field_checked("max_distance", 10.)


def run(directory):
    started = monotonic()

    def report_stage(name):
        print(f"{monotonic() - started:.2f}s: rendering {name}", flush=True)

    setup = Setup()
    row, col = np.indices((HEIGHT, WIDTH))
    x, z = (col + .5 - WIDTH / 2) / 100, (HEIGHT / 2 - row - .5) / 100
    expected = np.zeros((HEIGHT, WIDTH, 3))
    mask = np.zeros((HEIGHT, WIDTH), dtype=bool)
    interior = np.zeros_like(mask)
    exterior = np.ones_like(mask)
    for center in CENTERS:
        c = (z - .1) / .8
        a = (1 - c) / 2 - (x - center) / .8
        b = 1 - c - a
        barycentric = np.stack((a, b, c), axis=-1)
        edge = barycentric.min(axis=2)
        covered = edge > 0
        mask |= covered
        interior |= edge > .075
        exterior &= edge < -.075
        if center in (-1, 1):
            expected[covered] = BASE * (barycentric[covered] @ COLORS)
        else:
            expected[covered] = BASE * ((0, 1, 0) if center == 0 else (1, 1, 1))

    with offscreen(WIDTH, HEIGHT, setup) as (resources, frame):
        errors = []
        for path in ("Forward", "Deferred"):
            report_stage(path)
            pipeline = graph(resources, path, 1, bypass=True)
            try:
                image = frame(pipeline)
                write_png_rgba8_file(directory / (path + ".png"), srgb8(image))
                differences = np.abs(image[:, :, :3] - expected)
                errors.append(differences.max())
                print(path, "max RGB error per triangle",
                      [float(part.max()) for part in np.split(differences, len(CENTERS), axis=1)], flush=True)
            finally:
                pipeline.destroy()

        # The auxiliary depth pass traverses the same triangles independently.
        report_stage("depth")
        pipeline = resources.get_pipeline_asset("HomogeneousFog").pipeline
        try:
            pipeline.get_pass("ColorGrading").set_field("method", int(TONEMAP_NONE))
            fog = pipeline.get_pass("Fog")
            fog.set_field("scattering_color", [1., 1., 1.])
            fog.set_field("max_distance", 12.)
            fog.set_field("extinction", .2)
            setup.state.ambient_intensity = 0
            depth = frame(pipeline)[:, :, 0]
            np.testing.assert_array_equal(depth < .7, mask)
            np.testing.assert_allclose(depth, 1 - np.exp(-.2 * np.where(mask, 3., 12.)), atol=.002)
            report_stage("shadow")
            setup.add_receiver()
            fog.set_field("fog_enabled", False)
            lit = frame(pipeline)
            write_png_rgba8_file(directory / "Shadow.png", srgb8(lit))
            # The light moves the silhouette one metre down on the receiver.
            shadow = lit[100:, :, 0]
            assert shadow[interior[:100]].max() < .02
            assert shadow[exterior[:100]].min() > .1
        finally:
            pipeline.destroy()
        assert max(errors) < .003, errors


if __name__ == "__main__":
    if not backend_is_compiled("vulkan"):
        raise SystemExit(77)
    output = Path(sys.argv[1])
    output.mkdir(exist_ok=True, parents=True)
    run(output)
