"""Compare transformed and baked planes with the showcase's real lighting.

Run from the checkout with xvfb-run -a task smoke:scaled-normals
"""

import shutil
import tempfile
from pathlib import Path
from threading import Event
from uuid import uuid4

import numpy as np

from termin.base import ResourceLoadStatus
from termin.engine import collect_scene_resources, preload_resources
from termin.geombase import Quat, Vec3
from termin.graphics import TcTexture
from termin.materials import TcMaterial
from termin.mesh import Mesh3, TcMesh
from termin.mesh.components import MeshComponent
from termin.player import PlayerRuntime
from termin.render_components import MeshRenderer
from termin.stdlib import sync_stdlib


def plane(side, matrix):
    # Two halves share a material and origin, so the batcher can combine them.
    x = side - 1
    vertices = np.array([[x, -1, 0], [x + 1, -1, 0], [x + 1, 1, 0], [x, 1, 0]], np.float32)
    positions = np.ascontiguousarray(vertices @ matrix.T, dtype=np.float32)
    # Independent reference, derived solely from the transformed triangle.
    normal = np.cross(positions[1] - positions[0], positions[3] - positions[0])
    normal /= np.linalg.norm(normal)
    mesh = Mesh3(
        vertices=positions,
        triangles=np.array([[0, 1, 2], [0, 2, 3]], np.uint32),
        uvs=np.array([[0, 0], [1, 0], [1, 1], [0, 1]], np.float32),
        vertex_normals=np.tile(normal, (4, 1)),
    )
    mesh.compute_tangents()
    return TcMesh.from_mesh3(mesh, str(uuid4()))


class Probe(PlayerRuntime):
    def frame(self):
        self.rendering_manager.render_pending(force=True)
        width, height = self.display.framebuffer_size()
        data = np.empty(width * height * 4, np.float32)
        device = self.rendering_manager.render_engine.tgfx2_device
        if not device.read_texture_rgba_float(self.display.color_tex, data):
            raise RuntimeError("Display readback failed")
        rgb = data.reshape(height, width, 4)[:, :, :3]
        assert np.isfinite(rgb).all()
        return rgb

    def verify(self):
        scene = self.scene
        ready = Event()
        preload = preload_resources(collect_scene_resources(scene))
        preload.on_complete(lambda status: ready.set())
        if not ready.wait(30):
            preload.cancel()
            raise TimeoutError("Timed out loading the showcase resources")
        if preload.status != ResourceLoadStatus.LOADED:
            raise RuntimeError(f"Showcase preload failed ({preload.status}): {preload.error}")

        halves = [scene.find_entity_by_name(name) for name in ("Deferred Cube", "Forward Cube")]
        renderers = [entity.get_component(MeshRenderer) for entity in halves]
        materials = [TcMaterial.from_uuid(renderer.material.uuid) for renderer in renderers]
        parent = scene.create_entity("Scaled parent")
        for entity, renderer in zip(halves, renderers, strict=True):
            entity.set_parent(parent)
            entity.transform.set_local_position(Vec3(0, 0, 0))
            renderer.cast_shadow = False

        rotation = Quat.from_axis_angle(Vec3(1, 0, 0), 0.6) * Quat.from_axis_angle(Vec3(0, 0, 1), 0.4)
        basis = np.array([list(rotation.rotate(Vec3(*v))) for v in np.eye(3)]).T
        local = [plane(i, np.eye(3)) for i in range(2)]
        normal_map = TcTexture.from_data(np.array([185, 202, 215, 255], np.uint8), 1, 1)

        def capture(meshes, scale, orientation, batch=False):
            parent.transform.set_local_scale(Vec3(*scale))
            for entity, renderer, mesh in zip(halves, renderers, meshes, strict=True):
                entity.transform.set_local_rotation(orientation)
                entity.get_component(MeshComponent).set_mesh(mesh)
                renderer.static_batching = batch
            return self.frame()

        failures = []

        def compare(label, actual, reference):
            # Allow a few edge samples to move under float32 rounding.
            changed = np.count_nonzero(np.max(abs(actual - reference), axis=2) > 0.01)
            print(label, "differing pixels", changed, flush=True)
            if changed >= 30:
                failures.append((label, changed))

        identity = (1, 1, 1)
        scale = (1.55, 1.35, 0.55)
        baked = [plane(i, np.diag(scale) @ basis) for i in range(2)]
        for label, material, strength in (
            ("BlinnPhong", materials[1], None),
            ("PBR", materials[0], 0.0),
            ("PBR with normal map", materials[0], 1.0),
        ):
            if strength is not None:
                if material.set_texture("u_normal_texture", normal_map) <= 0:
                    raise RuntimeError("Failed to bind normal map")
                if not material.set_uniform_float("u_normal_strength", strength):
                    raise RuntimeError("Failed to set normal map strength")
            for renderer in renderers:
                renderer.material = material
            reference = capture(baked, identity, Quat.identity())
            if strength == 0:
                plain = reference
            if strength == 1:
                assert np.count_nonzero(abs(plain - reference) > 0.01) > 1000, "Normal map had no effect"
            for batch in (False, True):
                actual = capture(local, scale, rotation, batch)
                compare(f"{label} batch {batch}", actual, reference)
        # Preserve the old positive uniform-scale result, including unit scale.
        for uniform in (identity, (1.25, 1.25, 1.25)):
            transformed = [plane(i, np.diag(uniform) @ basis) for i in range(2)]
            reference = capture(transformed, identity, Quat.identity())
            actual = capture(local, uniform, rotation)
            compare(f"Uniform scale {uniform}", actual, reference)
        assert not failures, failures


def main():
    source = Path(__file__).resolve().parents[1] / "test-projects/deferred-prototype-showcase"
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / "showcase"
        shutil.copytree(source, project, ignore=shutil.ignore_patterns("dist", "build", ".*"))
        sync_stdlib(project)
        probe = Probe(project, "Scenes/Main.scene", width=640, height=400, fullscreen=False)
        if not probe.initialize():
            raise RuntimeError("Cannot initialize the showcase Player")
        try:
            probe.verify()
        finally:
            probe.shutdown()
        return probe.exit_code


if __name__ == "__main__":
    raise SystemExit(main())
