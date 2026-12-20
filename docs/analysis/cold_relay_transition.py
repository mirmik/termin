"""Exercise source Player on a disposable ChronoSquad copy with game modules."""

import argparse
import time
from pathlib import Path

import numpy as np

from termin.animation._animation_native import tc_animation_is_loaded
from termin.engine import SceneKey, SceneLoadState, SceneRole, SceneTransitionState, world_context
from termin.player import PlayerRuntime
from termin.render import scene_render_state
from termin.stdlib import sync_stdlib

MENU = "Scenes/MainMenu.scene"
MISSION = "Scenes/ColdRelay.scene"
PASS_MATERIALS = {"TimeSpection": "TimeSpection", "NavMeshPost": "NavMeshDraw"}


class TransitionProbe(PlayerRuntime):
    def check_prepared(self):
        target = self._engine.scene_manager.get_scene(SceneKey(MISSION, SceneRole.RUNTIME))
        clips = {clip.uuid: clip for player in target.get_components_of_type("AnimationPlayer")
                 for clip in player.clips if clip.is_valid}
        rigs = {rig.uuid: rig for controller in target.get_components_of_type("SkeletonController")
                if (rig := controller.skeleton) is not None and rig.is_valid}
        assert clips and all(tc_animation_is_loaded(clip) for clip in clips.values())
        assert rigs and all(rig.is_loaded for rig in rigs.values())
        materials = {key: self.resource_manager.get_material_asset(name).cached_data
                     for key, name in PASS_MATERIALS.items()}
        assert all(material.is_loaded for material in materials.values())
        self.versions = {name: material.version for name, material in materials.items()}
        print("SMOKE prepared", len(clips), "clips", len(rigs), "rigs", flush=True)
        return materials

    def check_parameters(self, materials):
        for name, material in materials.items():
            assert material.version > self.versions[name], name
            self.versions[name] = material.version
        time_effect = materials["TimeSpection"].uniforms
        navigation = materials["NavMeshPost"].uniforms
        assert np.isclose(time_effect["u_grid_line_width"], 0.03)
        assert time_effect["u_time_frozen"] in (0., 1.)
        assert navigation["u_fov_enabled"] in (0., 1.)
        assert navigation["u_fov_half_enabled"] == navigation["u_fov_enabled"]
        assert 0 < time_effect["u_near"] < time_effect["u_far"]
        for key in ("u_near", "u_far"):
            assert time_effect[key] == navigation[key]

    def check_active(self, materials):
        found = set()
        for target in self.rendering_manager.managed_render_targets:
            if target.pipeline is None:
                continue
            for entry in target.pipeline.passes:
                if entry.pass_name in materials:
                    assert entry.to_python().material._same_record(materials[entry.pass_name])
                    found.add(entry.pass_name)
        assert found == set(materials), found
        poses = []
        for player in self.scene.get_components_of_type("AnimationPlayer"):
            if player.current is None or player.target_skeleton is None:
                continue
            matrices = np.asarray(player.target_skeleton.get_bone_matrices())
            assert matrices.size and np.isfinite(matrices).all()
            assert np.all(np.abs(np.linalg.det(matrices[:, :3, :3])) > 1e-8)
            poses.append(player.current.name)
        assert poses
        print("SMOKE material identity and initial poses", sorted(set(poses)), flush=True)

    def frame(self):
        self.last_time = time.perf_counter() - 1 / 60
        super()._tick()
        if not self.running:
            raise RuntimeError("Player stopped during the transition")

    def _tick(self):
        for _ in range(4):
            self.frame()
        menu = self.scene
        assert menu.name == MENU
        world = world_context(menu)
        assert world.preload_scene(MISSION)
        started = time.monotonic()
        frames = 0
        while world.scene_load_status.pending:
            self.frame()
            frames += 1
            assert world.primary_scene.equal(menu)
            if time.monotonic() - started > 60:
                raise TimeoutError("ColdRelay did not finish loading")
        status = world.scene_load_status
        assert status.state == SceneLoadState.READY, status.error
        assert len(self._engine.runtime_scenes()) == 2
        materials = self.check_prepared()
        print("SMOKE ready", frames, world.scene_identities, flush=True)
        assert world.transition_to(MISSION)
        self.frame()
        status = world.scene_load_status
        assert status.transition == SceneTransitionState.SUCCEEDED, status.error
        assert self.scene_name == MISSION
        assert scene_render_state(self.scene).has_sky_visibility
        assert self.scene.count_components_of_type("UnknownComponent") == 0
        assert self.viewport and self._input_manager
        self.check_active(materials)
        self.check_parameters(materials)
        print("SMOKE switched", self.scene_name, self.scene.entity_count(), flush=True)
        for _ in range(10):
            self.frame()
            assert self.scene_name == MISSION
            self.check_parameters(materials)
        print("SMOKE finished", flush=True)
        self.request_quit()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("mode", choices=("inline", "background"))
    args = parser.parse_args()
    sync_stdlib(args.project)
    game = TransitionProbe(args.project, MENU, width=960, height=540, fullscreen=False)
    game._background_scene_loading = args.mode == "background"
    return game.run()


if __name__ == "__main__":
    raise SystemExit(main())
