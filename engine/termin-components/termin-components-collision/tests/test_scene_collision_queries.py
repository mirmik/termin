import subprocess
import sys
import textwrap

import pytest


@pytest.mark.parametrize("query", ["world", "bounds", "ray", "pairs"])
def test_query_borrows_colliders_until_next_step_and_scene_teardown(query):
    # A mistaken transfer to the result list can crash during the next query
    # or when the component releases its own collider. Keep the runner alive.
    program = """
        import gc
        import sys

        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.colliders.collider_component import ColliderComponent
        from termin.collision import CollisionWorld
        from termin.engine import scene as engine_scene
        from termin.geombase import AABB, Ray3, Vec3
        from termin.scene import TcScene

        def query_shapes(world, mode):
            area = AABB(Vec3(-2, -2, -2), Vec3(2, 2, 2))
            if mode == "world":
                return world.query_aabb(area)
            if mode == "bounds":
                return world.bvh.query_aabb(area)
            if mode == "ray":
                ray = Ray3(Vec3(-3, 0, 0), Vec3(1, 0, 0))
                return [item[0] for item in world.bvh.query_ray(ray)]
            pairs = world.bvh.query_all_pairs()
            assert len(pairs) == 1
            return list(pairs[0])

        bootstrap_player()
        scene = TcScene.create("borrowed colliders")
        try:
            components = []
            for x in (0, 0.5):
                entity = scene.create_entity("Box")
                entity.transform.set_local_position(Vec3(x, 0, 0))
                component = ColliderComponent()
                component.box_size = (2, 2, 2)
                entity.add_component(component)
                components.append(component)
            scene.set_mode(engine_scene.SceneMode.PLAY)
            world = CollisionWorld.from_scene(scene)
            for _ in range(3):
                # Query first. Looking up the components' attached colliders
                # beforehand would create non-owning wrappers and mask the bug.
                found = query_shapes(world, sys.argv[1])
                assert len(found) == 2
                assert all(c.attached_collider in found for c in components)
                assert sorted(c.center().x for c in found) == [0, 0.5]
                del found
                gc.collect()
                scene.update(1 / 60)
        finally:
            scene.destroy()
            shutdown_player()
    """
    result = subprocess.run(
        [sys.executable, "-c", textwrap.dedent(program), query],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stdout + result.stderr
