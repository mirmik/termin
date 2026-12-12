"""Тесты динамики твёрдых тел и контактов между коллайдерами."""

import math

import pytest

from termin.geombase import AABB, Pose3, Quat, Ray3, Vec3
from termin.physics import RigidBody, PhysicsWorld


def add_static_floor(world: PhysicsWorld) -> int:
    """Create a regular static box whose top face is at z=0."""
    return world.add_box(
        20.0,
        20.0,
        1.0,
        1.0,
        Pose3(lin=Vec3(0.0, 0.0, -0.5)),
        is_static=True,
    )


def _check_sphere_geometry(world, z):
    geometry = world.collision_world()
    hit = geometry.raycast_closest(Ray3(Vec3(0, 0, 8), Vec3(0, 0, -1)))
    assert hit.hit
    assert hit.point.z == pytest.approx(z + 0.5)
    bounds = hit.collider.aabb()
    assert bounds.min_point.z == pytest.approx(z - 0.5)
    assert bounds.max_point.z == pytest.approx(z + 0.5)


def test_step_publishes_falling_sphere_pose_and_bounds():
    world = PhysicsWorld()
    index = world.add_sphere(0.5, 2, Pose3(lin=Vec3(0, 0, 3)))
    ball = world.get_body(index)
    ball.linear_damping = 0
    for z in (2.9019, 2.7057):
        world.step(0.1)
        assert ball.shape_pose().lin.z == pytest.approx(z)
        _check_sphere_geometry(world, z)

    # The new bottom lies beyond the previous padded BVH bounds.
    bottom = AABB(Vec3(-0.01, -0.01, 2.20), Vec3(0.01, 0.01, 2.22))
    assert len(world.collision_world().query_aabb(bottom)) == 1


def test_collision_queries_include_the_final_penetration_correction():
    world = PhysicsWorld()
    world.gravity = Vec3(0, 0, 0)
    add_static_floor(world)
    index = world.add_sphere(0.5, 2, Pose3(lin=Vec3(0, 0, 0.48)))
    ball = world.get_body(index)
    world.step(0.06)
    assert world.contact_count() == 1
    z = ball.shape_pose().lin.z
    assert z > 0.48 + ball.linear_velocity.z * 0.06
    _check_sphere_geometry(world, z)


def test_attached_shape_still_follows_its_entity_transform():
    from termin.colliders import AttachedCollider, SphereCollider
    from termin.collision import CollisionWorld
    from termin.scene import GeneralTransform3

    transform = GeneralTransform3()
    transform.set_global_position(Vec3(0, 0, 3))
    shape = AttachedCollider(SphereCollider(0.5), transform)
    geometry = CollisionWorld()
    geometry.add(shape)
    world = PhysicsWorld()
    world.set_collision_world(geometry)
    index = world.add_body(RigidBody.create_sphere(0.5, 2, Pose3(lin=Vec3(0, 0, 3))))
    world.register_collider(index, shape)
    world.step(0.1)
    assert world.get_body(index).shape_pose().lin.z < 3
    _check_sphere_geometry(world, 3)
    transform.set_global_position(Vec3(0, 0, 5))
    world.step(0.1)
    _check_sphere_geometry(world, 5)


def test_drop_cube():
    """Тест: падение кубика и отскок от статического коллайдера."""
    world = PhysicsWorld()
    world.gravity = Vec3(0, 0, -9.81)
    world.solver_iterations = 10
    world.restitution = 0.5
    world.friction = 0.3
    add_static_floor(world)

    # Кубик на высоте 2
    pose = Pose3()
    pose.lin = Vec3(0, 0, 2.0)
    idx = world.add_box(1, 1, 1, 1.0, pose)

    # Симуляция 2 секунды
    dt = 1.0 / 60.0
    for _ in range(120):
        world.step(dt)

    cube = world.get_body(idx)

    # Кубик должен лежать на земле (z ≈ 0.5 для единичного кубика)
    assert cube.position().z < 1.0, "Кубик должен упасть"
    assert cube.position().z > 0.4, "Кубик должен лежать на земле"
    assert abs(cube.linear_velocity.z) < 0.5, "Кубик должен быть в покое"


def test_tilted_cube():
    """Тест: падение наклонённого кубика."""
    world = PhysicsWorld()
    world.gravity = Vec3(0, 0, -9.81)
    world.solver_iterations = 20
    world.restitution = 0.3
    world.friction = 0.5
    add_static_floor(world)

    # Кубик наклонён на 30 градусов вокруг оси X
    angle = math.radians(30)
    pose = Pose3(
        Quat(math.sin(angle / 2), 0, 0, math.cos(angle / 2)),
        Vec3(0, 0, 2.0)
    )
    idx = world.add_box(1, 1, 1, 1.0, pose)

    # Симуляция 3 секунды
    dt = 1.0 / 60.0
    for _ in range(180):
        world.step(dt)

    cube = world.get_body(idx)

    # Кубик должен упасть и успокоиться
    assert cube.position().z < 1.0, "Кубик должен упасть"
    assert cube.position().z > 0.4, "Кубик должен лежать на земле"


def test_box_box_collision():
    """Тест: столкновение двух кубиков."""
    world = PhysicsWorld()
    world.gravity = Vec3(0, 0, -9.81)
    world.solver_iterations = 10
    world.restitution = 0.2
    world.friction = 0.5
    add_static_floor(world)

    # Нижний кубик (на земле)
    pose_bottom = Pose3()
    pose_bottom.lin = Vec3(0, 0, 0.5)
    idx_bottom = world.add_box(1, 1, 1, 1.0, pose_bottom)

    # Верхний кубик (падает на нижний)
    pose_top = Pose3()
    pose_top.lin = Vec3(0, 0, 3.0)
    idx_top = world.add_box(1, 1, 1, 1.0, pose_top)

    # Симуляция
    dt = 1.0 / 60.0
    for _ in range(120):
        world.step(dt)

    cube_bottom = world.get_body(idx_bottom)
    cube_top = world.get_body(idx_top)

    # Нижний кубик остаётся на месте
    assert cube_bottom.position().z > 0.4, "Нижний кубик на земле"
    assert cube_bottom.position().z < 0.6, "Нижний кубик на земле"

    # Верхний кубик лежит на нижнем (z ≈ 1.5)
    assert cube_top.position().z > 1.3, "Верхний кубик на нижнем"
    assert cube_top.position().z < 1.7, "Верхний кубик на нижнем"


def test_sphere_creation():
    """Тест: создание сферы с правильной инерцией."""
    sphere = RigidBody.create_sphere(0.5, 2.0)

    assert sphere.mass == 2.0
    # I = (2/5) * m * r^2 = (2/5) * 2 * 0.25 = 0.2
    expected_I = (2.0 / 5.0) * 2.0 * 0.5**2
    assert abs(sphere.inertia.x - expected_I) < 1e-10


def test_static_body():
    """Тест: статическое тело не двигается."""
    world = PhysicsWorld()
    world.gravity = Vec3(0, 0, -9.81)

    pose = Pose3()
    pose.lin = Vec3(0, 0, 5.0)
    idx = world.add_box(1, 1, 1, 1.0, pose, is_static=True)

    static_box = world.get_body(idx)
    initial_z = static_box.position().z

    dt = 1.0 / 60.0
    for _ in range(60):
        world.step(dt)

    # Статическое тело не должно упасть
    assert static_box.position().z == initial_z
