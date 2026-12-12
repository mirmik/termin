from __future__ import annotations

from importlib.util import find_spec

from termin.tween import TweenManagerComponent
from termin.tween_components import TweenManagerComponent as CanonicalComponent
from termin_tween_component_specs import COMPONENT_SPECS


def test_tween_component_uses_its_own_package_boundary() -> None:
    assert TweenManagerComponent is CanonicalComponent
    assert COMPONENT_SPECS == (
        ("termin.tween_components.component", "TweenManagerComponent"),
    )
    assert find_spec("termin.tween.component") is None


def test_tween_controls_resolve_repeated_transform_views():
    from termin.scene import Entity
    from termin.tween import TweenState

    manager = CanonicalComponent()
    first = Entity(name="Panel")
    second = Entity(name="Panel")
    motion = manager.move(first.transform, (4, 0, 0), 2.0)
    other = manager.move(second.transform, (4, 0, 0), 2.0)
    assert manager.pause_all(first.transform) == 1
    assert motion.state == TweenState.PAUSED
    assert other.state == TweenState.RUNNING
    assert manager.resume_all(first.transform) == 1
    assert motion.state == TweenState.RUNNING
    assert manager.kill_entity(first) == 1
    manager.update(0.5)
    assert manager.count == 1
    assert motion.state == TweenState.KILLED
    assert second.transform.local_position().x == 1.0


def test_removed_target_is_cancelled_even_while_paused():
    from termin.scene import TcScene
    from termin.tween import TweenState

    scene = TcScene.create("Removed tween target")
    try:
        target = scene.create_entity("Disappearing panel")
        manager = CanonicalComponent()
        completed = []
        motion = manager.move(target.transform, (4, 0, 0), 1.0).pause()
        motion.on_complete(lambda: completed.append(True))
        scene.remove(target)
        manager.update(1.0)
        assert motion.state == TweenState.KILLED
        assert manager.count == 0
        assert completed == []
    finally:
        scene.destroy()
