"""Run in a separate SDK process so the Player owns the renderer and registries."""

import json
from pathlib import Path
import sys

import numpy as np

from termin.glb_adapters.asset import GLBAsset
from termin.glb_adapters.instantiator import instantiate_glb
from termin.player import PlayerRuntime
from termin.stdlib import sync_stdlib


def write_project(project):
    project.mkdir()
    (project / "Colors.terminproj").write_text(json.dumps({"name": "Colors", "version": 1}))
    scene = {
        "uuid": "color-scene",
        "entities": [{
            "uuid": "camera",
            "name": "Camera",
            "pose": {"position": [0, -3, 0], "rotation": [0, 0, 0, 1]},
            "components": [{"type": "CameraComponent", "data": {"fov_y_degrees": 55}}],
        }, {
            "uuid": "light",
            "name": "Key",
            "pose": {"position": [0, -3, 0], "rotation": [0, 0, 0, 1]},
            "components": [{"type": "LightComponent", "data": {
                "light_type": "directional", "color": [1, 1, 1], "intensity": 2.0, "shadows_enabled": False,
            }}],
        }],
        "extensions": {
            "render_mount": {
                "viewport_configs": [{
                    "name": "View", "display_name": "Main", "render_target": {"name": "Target"},
                    "region": [0, 0, 1, 1], "enabled": True,
                }],
                "render_target_configs": [{
                    "name": "Target", "camera_uuid": "camera", "pipeline_name": "Default",
                    "dynamic_resolution": True, "enabled": True,
                }],
            },
            "render_state": {
                "lighting": {"ambient_color": [1, 1, 1], "ambient_intensity": 1.0},
                "skybox": {"type": 0, "color": [0, 0, 0]},
            },
        },
    }
    (project / "Main.scene").write_text(json.dumps({"version": "1.0", "scene": scene}))


class ColorProbe(PlayerRuntime):
    def capture_poses(self, morph_backend=None):
        asset = GLBAsset(source_path=self.project_path.parent / "colors.glb", name="Colors")
        asset.set_resource_manager(self.resource_manager)
        if morph_backend:
            asset.parse_spec({"import_backend": morph_backend})
        assert asset.ensure_loaded()
        model = instantiate_glb(asset, scene=self.scene)
        player = model.animation_player
        poses = [("Move", 0.0), ("Move", 0.75)]
        if morph_backend:
            from termin.mesh.components import MeshComponent

            first = player.node_targets[1].get_component(MeshComponent)
            other = player.node_targets[3].get_component(MeshComponent)
            assert first.mesh.uuid == other.mesh.uuid
            assert first.morph_weights == []
            np.testing.assert_allclose(other.serialize_data()["morph_weights"], [.9, 0])
            poses = [("Move", 0.0), ("Expression", .75), ("Expression", .25),
                     ("Expression", .75), ("Move", 0.0)]
        for index, (name, seconds) in enumerate(poses):
            player.set_current(name)
            player.playing = False
            player.update_bones_at_time(seconds)
            if morph_backend and name == "Expression":
                assert first.serialize_data()["morph_weights"] == []
                assert other.animated_morph_weights == []
            # PlayerSession owns the continuous loop. Render each sampled pose
            # explicitly so the probe cannot wait for an obsolete Python hook.
            self.scene.request_render()
            assert self._engine.tick_and_render(0.0)
            width, height = self.display.framebuffer_size()
            pixels = np.empty((height, width, 4), dtype=np.float32)
            device = self.rendering_manager.render_engine.tgfx2_device
            assert device.read_texture_rgba_float(self.display.color_tex, pixels.ravel())
            np.save(self.project_path.parent / f"frame{index}.npy", pixels[:, :, :3])


if __name__ == "__main__":
    path = Path(sys.argv[1]) / "project"
    write_project(path)
    sync_stdlib(path)
    probe = ColorProbe(path, "Main.scene", width=384, height=256, fullscreen=False)
    try:
        assert probe.initialize()
        probe.capture_poses(sys.argv[2] if len(sys.argv) > 2 else None)
    finally:
        probe.shutdown()
    raise SystemExit(probe.exit_code)
