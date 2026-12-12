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


def test_body_reference_survives_growth_but_not_clear_or_index_reuse():
    from termin.geombase import Vec3
    from termin.physics import RigidBody

    world = PhysicsWorld()
    index = world.add_body(RigidBody.create_sphere(1, 2))
    body = world.get_body(index)
    velocity = body.linear_velocity
    for _ in range(64):
        world.add_body(body)
        world.add_sphere(1, 1, Pose3())
        world.add_box(1, 1, 1, 1, Pose3())
    body.apply_impulse(Vec3(4, 0, 0))
    assert velocity.x == 2
    velocity.y = 3
    assert world.get_body(index).linear_velocity == Vec3(2, 3, 0)
    world.clear()
    assert world.add_sphere(1, 7, Pose3()) == index
    with pytest.raises(RuntimeError, match="no longer registered"):
        _ = body.mass
    with pytest.raises(RuntimeError, match="no longer registered"):
        body.mass = 4
    with pytest.raises(RuntimeError, match="no longer registered"):
        body.apply_impulse(Vec3(2, 0, 0))
    with pytest.raises(RuntimeError, match="no longer registered"):
        world.add_body(body)
    del body
    gc.collect()
    velocity.x = 5
    assert world.get_body(index).mass == 7
    assert world.get_body(index).linear_velocity == Vec3(0, 0, 0)


def test_body_reference_expires_with_its_world():
    world = PhysicsWorld()
    ref = world.get_body(world.add_sphere(1, 1, Pose3()))
    del world
    gc.collect()
    with pytest.raises(RuntimeError, match="no longer registered"):
        ref.position()


def test_remove_body_compacts_indices_and_removes_only_its_shape():
    from termin.geombase import Vec3

    world = PhysicsWorld()
    world.gravity = Vec3(0, 0, 0)
    world.add_box(1, 1, 1, 1, Pose3())
    world.add_sphere(1, 2, Pose3(lin=Vec3(1, 0, 0)))
    removed = world.get_body(0)
    survivor = world.get_body(1)
    world.step(0.01)
    assert world.contact_count() > 0
    world.remove_body(0)
    assert world.contact_count() == 0
    assert world.collision_world().size() == 1
    assert world.body_count() == 1
    with pytest.raises(RuntimeError, match="no longer registered"):
        removed.inv_mass()
    with pytest.raises(IndexError):
        world.remove_body(1)
    survivor.linear_velocity = Vec3(2, 0, 0)
    world.step(0.1)
    assert survivor.position() == world.get_body(0).position()
    assert survivor.position().x > 1.1
    world.remove_body(0)
    assert world.collision_world().size() == 0
