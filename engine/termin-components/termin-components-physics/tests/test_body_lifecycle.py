import gc

import pytest

from termin.bootstrap import bootstrap_player, shutdown_runtime
from termin.colliders.collider_component import ColliderComponent
from termin.geombase import Vec3
from termin.physics_components import PhysicsWorldComponent, RigidBodyComponent
from termin.scene import SceneMode, TcScene


@pytest.fixture
def scene():
    bootstrap_player()
    scene = TcScene.create("body lifecycle")
    try:
        yield scene
    finally:
        if scene.is_alive():
            scene.destroy()
        shutdown_runtime()


def add_body(scene, x, enabled=True):
    entity = scene.create_entity("Box")
    entity.transform.set_local_position(Vec3(x, 0, 0))
    shape = ColliderComponent()
    entity.add_component(shape)
    component = RigidBodyComponent()
    component.enabled = enabled
    entity.add_component(component)
    return entity, component, shape


def play(scene):
    owner = scene.create_entity("Physics")
    world = PhysicsWorldComponent(gravity=Vec3(0, 0, 0))
    owner.add_component(world)
    scene.set_mode(SceneMode.PLAY)
    scene.update(0)
    assert world.initialized
    return owner, world


def test_removal_keeps_survivor_state_and_retires_only_removed_handles(scene, capfd):
    first, a, _ = add_body(scene, -5)
    last, b, _ = add_body(scene, 5)
    owner, world = play(scene)
    physics = world.physics_world
    assert a.body_index == 0 and b.body_index == 1
    old = a.rigid_body
    kept = b.rigid_body
    old_from_world = physics.get_body(0)
    kept.linear_damping = 0
    kept.linear_velocity = Vec3(2, 0, 0)
    kept.add_force(Vec3(3, 0, 0))
    first.remove_component(a)
    scene.update(0)
    assert not a.initialized and a.rigid_body is None
    assert physics.body_count() == 1 and b.body_index == 0
    assert kept.force.x == 3 and kept.linear_velocity.x == 2
    for expired in (old, old_from_world):
        with pytest.raises(RuntimeError, match="no longer registered"):
            expired.position()
    world.fixed_update(0.1)
    assert kept.linear_velocity.x == pytest.approx(2.3)
    assert last.transform.global_position.x == pytest.approx(5.23)
    first.add_component(a)
    scene.update(0)
    assert a.initialized and a.body_index == 1
    assert a.rigid_body.linear_velocity.x == 0
    scene.remove_entity(first)
    del a
    gc.collect()
    scene.update(0.02)
    assert physics.body_count() == 1 and kept.position().x > 5.23
    owner.remove_component(world)
    scene.update(0.02)
    assert not b.initialized and not world.initialized
    assert physics.body_count() == 0 and physics.collision_world() is None
    with pytest.raises(RuntimeError, match="no longer registered"):
        kept.position()
    owner.add_component(world)
    scene.update(0.02)
    assert world.initialized and b.initialized and physics.body_count() == 1
    final = b.rigid_body
    scene.destroy()
    with pytest.raises(RuntimeError, match="no longer registered"):
        final.position()
    assert "owner entity is invalid" not in capfd.readouterr().err


@pytest.mark.parametrize("initial", [True, False])
def test_disabled_body_is_frozen_and_skips_contacts(scene, initial):
    entity, body, shape = add_body(scene, 5, enabled=not initial)
    shape.collider_offset_enabled = True
    shape.collider_offset_position = (2, 0, 0)
    other, second, _ = add_body(scene, 10)
    _, world = play(scene)
    ref = body.rigid_body
    ref.linear_damping = 0
    ref.linear_velocity = Vec3(1, 0, 0)
    if not initial:
        world.fixed_update(0.1)
        body.enabled = False
    start = entity.transform.global_position.x
    other.transform.set_global_position(Vec3(start + 2.8, 0, 0))
    for _ in range(4):
        world.fixed_update(0.1)
    assert world.physics_world.contact_count() == 0
    assert second.rigid_body.linear_velocity.x == 0
    assert ref.position().x == pytest.approx(start + 2)
    assert ref.linear_velocity.x == 1
    assert shape.attached_collider.linear_velocity.x == 0
    assert entity.transform.global_position.x == start
    shape.box_size = (1.2, 1, 1)
    world.fixed_update(0.1)
    other.transform.set_global_position(Vec3(10, 0, 0))
    body.enabled = True
    scene.update(0)
    world.fixed_update(0.1)
    assert entity.transform.global_position.x == pytest.approx(start + 0.1)
    other.transform.set_global_position(Vec3(start + 3, 0, 0))
    world.fixed_update(0.01)
    assert world.physics_world.contact_count() > 0


def test_mass_and_geometry_refresh_is_transactional(scene, capfd):
    entity, component, shape = add_body(scene, 5)
    shape.box_size = (4, 1, 1)
    shape.collider_offset_enabled = True
    shape.collider_offset_position = (2, 0, 0)
    component.mass = 12
    _, world = play(scene)
    ref = component.rigid_body
    assert ref.inertia == Vec3(2, 17, 17)
    assert ref.position().x == pytest.approx(7)
    component.mass = 1
    world.fixed_update(0.1)
    assert ref.mass == 1 and ref.inertia.y == pytest.approx(17 / 12)
    shape.box_size = (1, 1, 1)
    world.fixed_update(0.1)
    assert ref.inertia.y == pytest.approx(1 / 6)
    shape.collider_offset_position = (3, 0, 0)
    world.fixed_update(0.1)
    assert ref.position().x == pytest.approx(8)
    entity.transform.set_local_scale(Vec3(2, 1, 1))
    world.fixed_update(0.1)
    assert ref.inertia.y == pytest.approx(5 / 12)
    assert ref.position().x == pytest.approx(11)
    assert entity.transform.global_position.x == pytest.approx(5)
    ref.linear_velocity = Vec3(1, 0, 0)
    ref.linear_damping = 0
    shape.box_size = (0, 1, 1)
    component.mass = 2
    world.fixed_update(0.1)
    assert "mass properties" in capfd.readouterr().err
    assert ref.mass == 1 and ref.inertia.y == pytest.approx(5 / 12)
    assert ref.position().x == pytest.approx(11)
    shape.box_size = (1, 1, 1)
    world.fixed_update(0.1)
    assert ref.mass == 2 and ref.inertia.y == pytest.approx(5 / 6)
    assert entity.transform.global_position.x == pytest.approx(5.1)


def test_scene_owns_registration_and_rebuild_invalidates_old_body(scene):
    _, component, _ = add_body(scene, 0)
    _, owner = play(scene)
    world = owner.physics_world
    previous = component.rigid_body
    with pytest.raises(RuntimeError, match="PhysicsWorldComponent"):
        world.clear()
    with pytest.raises(RuntimeError, match="PhysicsWorldComponent"):
        world.add_body(previous)
    with pytest.raises(RuntimeError, match="PhysicsWorldComponent"):
        world.remove_body(0)
    owner.start()
    assert component.initialized and component.body_index == 0
    assert component.rigid_body.mass == 1
    with pytest.raises(RuntimeError, match="no longer registered"):
        previous.position()


@pytest.mark.parametrize("initial", [True, False])
def test_disabled_body_added_during_play_does_not_act_as_a_static_obstacle(scene, initial):
    _, first, _ = add_body(scene, 0)
    _, world = play(scene)
    _, second, _ = add_body(scene, 0.8, enabled=not initial)
    second.enabled = False
    scene.update(0.02)
    assert second.initialized
    assert world.physics_world.contact_count() == 0
    assert first.rigid_body.linear_velocity.x == 0
    second.enabled = True
    scene.update(0.02)
    assert world.physics_world.contact_count() > 0


def test_detaching_moving_body_leaves_a_stationary_shape_at_its_final_pose(scene):
    mover, body, shape = add_body(scene, 0)
    target, other, _ = add_body(scene, 4)
    _, world = play(scene)
    body.rigid_body.linear_velocity = Vec3(4, 0, 0)
    world.fixed_update(0.1)
    assert shape.attached_collider.linear_velocity.x > 3
    mover.remove_component(body)
    assert shape.attached_collider.linear_velocity.x == 0
    # Touch within the solver slop, beyond the pre-step BVH bounds.
    target.transform.set_global_position(Vec3(mover.transform.global_position.x + 0.999, 0, 0))
    world.fixed_update(0.01)
    assert world.physics_world.contact_count() > 0
    assert other.rigid_body.linear_velocity.x == pytest.approx(0)
