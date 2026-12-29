from unittest.mock import Mock, call

from termin.editor_core.scene_structure_observer import SceneStructureObserver
from termin.scene import TcScene


def test_scene_structure_observer_coalesces_and_switches_safely(scene):
    events = Mock()
    observer = SceneStructureObserver(events.rebuild, events.redraw)
    second = TcScene.create("second")
    try:
        observer.set_scene(scene)
        scene.create_entity("One")
        scene.create_entity("Two")
        assert observer.pending and observer.poll()
        assert not observer.poll()
        assert events.mock_calls == [call.redraw(), call.redraw(), call.rebuild(), call.redraw()]

        observer.set_scene(second)
        scene.create_entity("Detached")
        assert not observer.pending
        second.create_entity("New")
        assert observer.pending
        observer.close()
        second.create_entity("Closed")
        assert not observer.pending
    finally:
        observer.close()
        second.destroy()
