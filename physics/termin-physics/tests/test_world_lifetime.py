import gc
import subprocess
import sys
import textwrap

import pytest

from termin.colliders import SphereCollider
from termin.collision import CollisionWorld
from termin.geombase import Pose3
from termin.physics import PhysicsWorld


def test_standalone_world_exposes_its_collision_world_on_a_clean_import():
    program = """
        from termin.geombase import Pose3
        from termin.physics import PhysicsWorld

        world = PhysicsWorld()
        world.add_sphere(1, 1, Pose3())
        assert world.collision_world().size() == 1
    """
    result = subprocess.run(
        [sys.executable, "-c", textwrap.dedent(program)],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_clear_removes_owned_colliders_before_reuse():
    world = PhysicsWorld()
    world.add_box(1, 1, 1, 1, Pose3())
    world.add_sphere(1, 1, Pose3())
    geometry = world.collision_world()
    assert geometry.size() == 2

    world.clear()
    assert world.body_count() == 0
    assert geometry.size() == 0
    assert geometry.bvh.empty()
    assert world.add_sphere(1, 1, Pose3()) == 0
    world.step(0.01)
    assert world.contact_count() == 0
    assert geometry.size() == 1


def test_external_world_keeps_its_own_shapes_after_clear_and_destruction():
    geometry = CollisionWorld()
    other = SphereCollider(1)
    geometry.add(other)
    world = PhysicsWorld()
    world.set_collision_world(geometry)
    world.add_box(1, 1, 1, 1, Pose3())
    assert geometry.size() == 2
    world.clear()
    assert geometry.size() == 1
    assert geometry.contains(other)
    world.add_sphere(1, 1, Pose3())
    assert geometry.size() == 2
    del world
    gc.collect()
    assert geometry.size() == 1
    assert geometry.contains(other)


def test_switching_world_moves_only_automatically_registered_shapes():
    first = CollisionWorld()
    second = CollisionWorld()
    first.add(SphereCollider(1))
    world = PhysicsWorld()
    world.set_collision_world(first)
    world.add_sphere(1, 1, Pose3())
    world.set_collision_world(second)
    assert first.size() == 1
    assert second.size() == 1
    world.set_collision_world(second)
    assert second.size() == 1
    world.clear()
    assert second.size() == 0


def test_get_body_rejects_an_index_after_clear():
    world = PhysicsWorld()
    index = world.add_sphere(1, 1, Pose3())
    world.clear()
    with pytest.raises(IndexError):
        world.get_body(index)
