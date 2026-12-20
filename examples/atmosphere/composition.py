"""Check opaque MSAA samples and overlapping transparent surfaces against CPU rays."""

import json
from dataclasses import dataclass
from math import cos, radians, sin, tan

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.image import write_png_rgba8_file
from termin.render import scene_render_mount, scene_render_state
from termin.render_framework import RenderPipeline
from termin.render_passes import TONEMAP_NONE

from render import offscreen, srgb8


WIDTH, HEIGHT = 300, 180
ROLL = 0.173
PIXEL = 6 / HEIGHT
SKY = (1.0, 0.94, 0.8)
AIR = (0.32, 0.52, 0.72)
EXTINCTION = 0.066
DISTANCE = 60.0
# Standard Vulkan sample locations in units of one pixel, from its top left.
OFFSETS = {1: [(0.5, 0.5)], 4: [(3/8, 1/8), (7/8, 3/8), (1/8, 5/8), (5/8, 7/8)]}


@dataclass(frozen=True)
class Panel:
    name: str
    x: float
    y: float
    z: float
    width: float
    height: float
    rgb: tuple
    alpha: float = 1.0
    material: str = "CookTorrancePBR"


# Front faces are parallel to the camera. The roll keeps edges oblique.
PANELS = (
    Panel("wall", 0, 24, 0, 7.6, 4.1, (0.22, 0.33, 0.82)),
    Panel("final", 3.18, 12, 0, 1.02, 2.45, (1, 0.62, 0.09), material="BlinnPhong"),
    Panel("far", 0.65, 14, 0.42, 2.64, 2.9, (0.07, 0.98, 0.42), 0.55),
    Panel("near", -0.65, 6, -0.44, 2.64, 2.9, (0.96, 0.08, 0.28), 0.4),
    Panel("rod", -3.1, 4, 0, 0.048, 5.85, (0.09, 0.08, 0.12)),
)

# A second view looks straight ahead from a translated eye. A closer opaque
# panel hides the left half of a transparent panel in front of a distant wall.
SECOND_EYE = (50.0, -3.0, 5.0)
SECOND_FOV = 60.0
WALL = Panel("back", 50, 11, 5, 40, 40, (0.25, 0.6, 0.92))
GLASS = Panel("pane", 50, 5, 5, 24, 18, (0.93, 0.25, 0.12), 0.45)
BLOCK = Panel("front", 48, 0, 5, 4, 10, (0.10, 0.09, 0.15))


class Setup:
    def __init__(self, path, *, pipeline="HomogeneousFogMSAA4", lighting=None):
        self.path = path
        self.pipeline = pipeline
        self.lighting = lighting

    def __call__(self, builder):
        state = scene_render_state(builder.scene)
        state.skybox_type = "solid"
        state.skybox_srgb_color = SrgbColor(*SKY, 1)
        state.ambient_intensity = 1
        if self.lighting:
            self.lighting(builder, state)
        if not builder.asset("mesh", "Cube").ensure_loaded():
            raise RuntimeError("Cannot load Cube")
        for p in (*PANELS, WALL, GLASS, BLOCK):
            if not builder.asset("material", p.material).ensure_loaded():
                raise RuntimeError(f"Cannot load {p.material}")
            entity = builder.mesh(p.name, material=p.material, position=(p.x, p.y + 0.01, p.z),
                                  scale=(p.width, 0.02, p.height))
            renderer = entity.get_tc_component("MeshRenderer").to_python()
            renderer.set_override_material(True)
            surface = renderer.get_overridden_material()
            uniform = "u_diffuse_color" if p.material == "BlinnPhong" else "u_color"
            surface.set_uniform_srgb_color(uniform, SrgbColor(*p.rgb, p.alpha))
            if p.alpha < 1:
                phase = next(phase for phase in surface.phases if phase.phase_mark == "opaque")
                phase.set_phase_mark("transparent")
                if not phase.state.blend or phase.state.depth_write:
                    raise RuntimeError("The material requires ordinary alpha blending without depth writes")
        eye = builder.camera("camera", eye=(0, 0, 0), target=(0, 1, 0), fov_y=SECOND_FOV)
        eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(0, 1, 0), ROLL))
        camera = eye.get_tc_component("CameraComponent").to_python()
        camera.projection_type = "orthographic"
        camera.ortho_size = HEIGHT * PIXEL / 2
        camera.near_clip = 0.1
        camera.far_clip = 50
        mount = scene_render_mount(builder.scene)
        config = mount.render_target_config_at(0)
        config.pipeline_name = self.pipeline
        mount.clear_render_target_configs()
        mount.add_render_target_config(config)
        manager = builder.project.scene_manager
        if not manager.save_scene(builder.key, str(self.path)):
            raise RuntimeError(f"Cannot save {self.path}")
        manager.close_scene(builder.key)
        scene = manager.load_scene(builder.key, str(self.path))
        for name in ("near", "far", "pane"):
            renderer = scene.find_entity_by_name(name).get_tc_component("MeshRenderer").to_python()
            phases = renderer.get_overridden_material().phases
            glass = [p for p in phases if p.phase_mark == "transparent"]
            if len(glass) != 1 or not glass[0].state.blend or glass[0].state.depth_write:
                raise RuntimeError(f"The saved material of {name} lost its transparent phase")
        mount = scene_render_mount(scene)
        mount.clear_viewport_configs()
        mount.clear_render_target_configs()
        self.state = scene_render_state(scene)
        self.eye = scene.find_entity_by_name("camera")
        self.camera = self.eye.get_tc_component("CameraComponent").to_python()
        return self.camera


def graph(resources, path, samples, *, bypass=False, lit=False, opaque_only=False):
    name = "HomogeneousFogDeferredMSAA4" if path == "Deferred" else "HomogeneousFogMSAA4"
    if lit:
        name = "CloudShadowsDeferredMSAA4"
    pipeline = resources.get_pipeline_asset(name).pipeline
    try:
        data = pipeline.serialize()
    finally:
        pipeline.destroy()

    # The reference needs no environment probes or geometry shadows.
    passes = [p for p in data["passes"] if p["type"] not in ("EnvironmentLightingPass", "ShadowPass")]
    for p in passes:
        if p["type"] in ("ColorPass", "StandardDeferredLightingPass"):
            p["data"].update(environment_res="", shadow_res="")
        if p["type"] == "SunlitAtmospherePass":
            p["data"]["shadow_res"] = ""
    fog = next(p for p in passes if p["type"] in ("HomogeneousFogPass", "SunlitAtmospherePass"))
    transparent = next(p for p in passes if p["pass_name"] == "Forward Transparent")
    tone = next(p for p in passes if p["type"] == "ColorGradingPass")
    tone["data"]["method"] = int(TONEMAP_NONE)
    if lit:
        cloud = next(p for p in passes if p["type"] == "CloudShadowPass")
        cloud["data"].update(size_m=80.0, center_y=28.0, resolution=320, light_steps=96)
        fog["data"].update(max_distance=DISTANCE, step_size=0.25, local_step_size=0.0)
        if opaque_only:
            fog["data"]["atmosphere_res"] = transparent["data"]["atmosphere_res"] = ""
    else:
        fog["data"].update(max_distance=DISTANCE, extinction=EXTINCTION, scattering_color=list(AIR))
    if samples == 1:
        for spec in data["pipeline_specs"]:
            if spec.get("samples") == 4:
                spec["samples"] = 1
        passes = [p for p in passes if p["type"] != "ResolvePass"]
        tone["data"]["input_res"] = transparent["data"]["output_res"]
    if bypass:
        # Keep the identical opaque and transparent phases, with their original
        # shared depth, and go directly to the ordinary resolve or grading.
        transparent["data"].update(input_res=fog["data"]["input_res"], fog_res="", atmosphere_res="")
        opaque = next(p for p in passes if p["type"] == "ColorPass" and p["data"]["phase_mark"] == "opaque")
        passes = [p for i, p in enumerate(passes)
                  if i <= passes.index(opaque) or i >= passes.index(transparent) or p["type"] == "CloudShadowPass"]
    data["passes"] = passes
    data["name"] = f"{path}{samples}" + ("WithoutFog" if bypass else "OpaqueOnly" if opaque_only else "")
    return RenderPipeline.deserialize(data, resources)


def linear(rgb):
    rgb = np.array(rgb)
    return np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)


def attenuate(color, distance):
    transmission = np.exp(-EXTINCTION * distance)
    return color * transmission + np.array(AIR) * (1 - transmission)


def reference(eye, samples, transport=None):
    # Independent ray/rectangle intersection and back-to-front composition.
    # Average the samples only after transmittance and alpha are accounted for.
    rows, cols = np.indices((HEIGHT, WIDTH))
    shape = (HEIGHT, WIDTH, 3)
    clear, expected = np.zeros(shape), np.zeros(shape)
    counts = {p.name: np.zeros(shape[:2], dtype=np.int32) for p in PANELS}
    stable = np.ones(shape[:2], dtype=bool)
    center_depth = np.full(shape[:2], DISTANCE)
    opaque_depth = center_depth.copy()

    def coverage(u, v, p):
        dx, dz = (cols + u - WIDTH / 2) * PIXEL, (HEIGHT / 2 - rows - v) * PIXEL
        x = eye[0] + cos(ROLL) * dx + sin(ROLL) * dz
        z = eye[2] - sin(ROLL) * dx + cos(ROLL) * dz
        edge = np.maximum(np.abs(x - p.x) - p.width / 2, np.abs(z - p.z) - p.height / 2)
        # Exclude only the subpixel tie band, independently of the GPU result.
        # Rasterizers snap vertex positions to a finite fixed-point grid.
        stable[np.abs(edge) < PIXEL / 64] = False
        return edge < 0

    panels = sorted(PANELS, key=lambda panel: -panel.y)
    for p in panels:
        mask = coverage(0.5, 0.5, p)
        center_depth[mask] = p.y - eye[1]
        if p.alpha == 1:
            opaque_depth[mask] = p.y - eye[1]
    for u, v in OFFSETS[samples]:
        base = np.broadcast_to(linear(SKY), shape).copy()
        if transport is not None:
            images = transport(eye, u, v)
            mist = images["sky"].copy()
        else:
            mist = attenuate(base, DISTANCE)
        for p in panels:
            mask = coverage(u, v, p)
            counts[p.name] += mask
            color = linear(p.rgb)
            base[mask] = p.alpha * color + (1 - p.alpha) * base[mask]
            lit = images[p.name][mask] if transport is not None else attenuate(color, p.y - eye[1])
            mist[mask] = p.alpha * lit + (1 - p.alpha) * mist[mask]
        clear += base / samples
        expected += mist / samples

    rod, near, far = counts["rod"], counts["near"], counts["far"]
    partial = np.logical_or.reduce([(n > 0) & (n < samples) for n in counts.values()])
    no_glass = (near == 0) & (far == 0)
    solid = ~partial & no_glass
    masks = {
        "clear": stable,
        "visible": stable,
        "sky": stable & solid & (center_depth == DISTANCE),
        "wall": stable & solid & (counts["wall"] > 0) & (rod == 0) & (counts["final"] == 0),
        "final": stable & solid & (counts["final"] == samples),
        "rod": stable & solid & (rod == samples),
        "near": stable & ~partial & (near == samples) & (far == 0),
        "far": stable & ~partial & (near == 0) & (far == samples),
        "overlap": stable & ~partial & (near == samples) & (far == samples),
    }
    if samples == 4:
        masks["rod_edge_sky"] = stable & (rod > 0) & (rod < samples) & (counts["wall"] == 0)
        masks["rod_edge_wall"] = stable & (rod > 0) & (rod < samples) & (counts["wall"] == samples)
    return clear, expected, center_depth, opaque_depth, masks


def summarize(values):
    combined = np.concatenate(values)
    return {"pixels": int(combined.size), "mean": float(combined.mean()), "max": float(combined.max())}


def perspective(pipeline, frame, setup, *, pass_name="Fog"):
    setup.eye.transform.set_global_position(Vec3(*SECOND_EYE))
    setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(0, 1, 0), 0))
    setup.camera.projection_type = "perspective"
    rows, cols = np.indices((HEIGHT, WIDTH))
    scale = 2 * tan(radians(SECOND_FOV) / 2) / HEIGHT
    dx = (cols + 0.5 - WIDTH / 2) * scale
    dz = (rows + 0.5 - HEIGHT / 2) * scale
    factor = np.sqrt(1 + dx ** 2 + dz ** 2)
    tests = {}
    for limit in (DISTANCE, 10.0):
        pipeline.get_pass(pass_name).set_field("max_distance", limit)
        actual = frame(pipeline)[..., :3]

        def at(panel, limit=limit):
            distance = (panel.y - SECOND_EYE[1]) * factor
            return attenuate(linear(panel.rgb), np.minimum(distance, limit)[..., None])

        expected = GLASS.alpha * at(GLASS) + (1 - GLASS.alpha) * at(WALL)
        expected[dx < 0] = at(BLOCK)[dx < 0]
        error = np.max(np.abs(actual - expected), axis=-1)
        tests[f"perspective_{limit:g}"] = summarize([error[dx > 0]])
        tests[f"occluded_{limit:g}"] = summarize([error[dx < 0]])
    return tests


def measure(pipeline, baseline, frame, setup, samples, output):
    errors = {}
    node = pipeline.get_pass("Fog")
    setup.camera.projection_type = "orthographic"
    setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(0, 1, 0), ROLL))
    for index in range(5):
        eye = (index * 0.027, index * 0.06, index * 0.016)
        setup.eye.transform.set_global_position(Vec3(*eye))
        clear, expected, center_depth, opaque_depth, masks = reference(eye, samples)
        node.set_field("fog_enabled", False)
        disabled = frame(pipeline)
        np.testing.assert_array_equal(disabled, frame(baseline), err_msg="disabled vs ordinary resolve")
        actual_clear = disabled[..., :3]
        node.set_field("fog_enabled", True)
        active = frame(pipeline)
        np.testing.assert_array_equal(active[..., 3], disabled[..., 3], err_msg="alpha changed with fog")
        actual = active[..., :3]
        if not np.isfinite(actual).all() or not np.isfinite(actual_clear).all():
            raise RuntimeError("Non-finite color in composition experiment")
        if masks["clear"].mean() < 0.97:
            raise RuntimeError("Too many ambiguous coverage samples")
        difference = np.max(np.abs(actual - expected), axis=-1)
        for name, mask in masks.items():
            if not mask.any():
                raise RuntimeError(f"No {name} samples in frame {index}")
            delta = np.max(np.abs(actual_clear - clear), axis=-1) if name == "clear" else difference
            errors.setdefault(name, []).append(delta[mask])
        # Reproduce the two incorrect post-resolve models next to the exact
        # result. Neither depth can separate an already blended colour.
        model = attenuate(actual_clear, center_depth[..., None])
        errors.setdefault("center_depth_model", []).append(np.max(np.abs(expected - model), axis=-1)[masks["clear"]])
        opaque_model = attenuate(clear, opaque_depth[..., None])
        errors.setdefault("opaque_model_overlap", []).append(np.max(np.abs(expected - opaque_model), axis=-1)[masks["overlap"]])
        if index == 0:
            heat = np.clip(difference * 4, 0, 1)
            diagnostic = np.stack((heat, heat ** 2, np.zeros_like(heat)), axis=-1)
            pixels = np.hstack((expected, actual, diagnostic))
            write_png_rgba8_file(output, srgb8(np.dstack((pixels, np.ones(pixels.shape[:2])))))
    result = {key: summarize(values) for key, values in errors.items()}
    result.update(perspective(pipeline, frame, setup))
    return result


def run(output):
    setup = Setup((output / "Panels.scene").resolve())
    results = {}
    with offscreen(WIDTH, HEIGHT, setup) as (resources, frame):
        for path in ("Forward", "Deferred"):
            for samples in (1, 4):
                name = f"{path}{samples}"
                pipeline = graph(resources, path, samples)
                baseline = graph(resources, path, samples, bypass=True)
                try:
                    result = measure(pipeline, baseline, frame, setup, samples, output / f"{name}.png")
                    results[name] = result
                    print(name, {k: round(v["max"], 5) for k, v in result.items()}, flush=True)
                finally:
                    baseline.destroy()
                    pipeline.destroy()
    (output / "composition.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    for name, result in results.items():
        for group, values in result.items():
            if group not in ("center_depth_model", "opaque_model_overlap") and not values["max"] <= 0.003:
                raise RuntimeError(f"{name} {group}: unexpected error {values}")
