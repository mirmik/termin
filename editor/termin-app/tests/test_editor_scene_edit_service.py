import unittest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.editor_commands import RenameEntityCommand
from termin.editor_core.python_executor import EditorPythonExecutor
from termin.editor_core.undo_history_model import UndoHistoryController
from termin.editor_core.scene_edit_service import EditorSceneEditService
from termin.editor_core.undo_stack import UndoStack
from termin.geombase import Quat, Vec3
from termin.scene import TcScene


class TestEditorSceneEditService(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        bootstrap_player()

    @classmethod
    def tearDownClass(cls) -> None:
        shutdown_player()

    def setUp(self) -> None:
        self.scene = TcScene.create("editor-scene-edit-service-test")
        self.entity = self.scene.create_entity("entity")
        self.selected_entity = self.entity
        self.undo_stack = UndoStack()
        self.render_updates = 0
        self.service = EditorSceneEditService(
            get_selected_entity=lambda: self.selected_entity,
            push_undo_command=lambda command, merge: self.undo_stack.push(
                command, merge=merge
            ),
            request_viewport_update=self._request_viewport_update,
        )

    def tearDown(self) -> None:
        self.scene.destroy()

    def _request_viewport_update(self) -> None:
        self.render_updates += 1

    def test_selected_local_transform_round_trips_through_undo_and_redo(self) -> None:
        result = self.service.set_selected_local_transform(
            position=(1.0, 2.0, 3.0),
            rotation=(0.0, 0.0, 0.0, 1.0),
            scale=Vec3(2.0, 3.0, 4.0),
        )

        self.assertTrue(result["changed"])
        self.assertTrue(result["local_space"])
        self.assertEqual(result["entity_uuid"], self.entity.uuid)
        self.assertEqual(result["position"], (1.0, 2.0, 3.0))
        self.assertEqual(result["scale"], (2.0, 3.0, 4.0))
        self.assertEqual(self.render_updates, 1)
        self.assertEqual(len(self.undo_stack), 1)

        self.undo_stack.undo()
        self.assertEqual(tuple(self.entity.transform.local_pose().lin), (0.0, 0.0, 0.0))
        self.undo_stack.redo()
        self.assertEqual(tuple(self.entity.transform.local_pose().lin), (1.0, 2.0, 3.0))

    def test_repeated_merged_edits_share_one_undo_entry(self) -> None:
        self.service.set_selected_local_transform(position=(1.0, 0.0, 0.0), merge=True)
        self.service.set_selected_local_transform(position=(2.0, 0.0, 0.0), merge=True)

        self.assertEqual(len(self.undo_stack), 1)
        self.assertEqual(tuple(self.entity.transform.local_pose().lin), (2.0, 0.0, 0.0))
        self.undo_stack.undo()
        self.assertEqual(tuple(self.entity.transform.local_pose().lin), (0.0, 0.0, 0.0))

    def test_same_uuid_in_play_copy_has_independent_undo_and_redo(self) -> None:
        history = UndoHistoryController(self.undo_stack)
        history.set_scene(self.scene)
        service = EditorSceneEditService(
            get_selected_entity=lambda: self.selected_entity,
            push_undo_command=lambda command, merge: history.stack.push(command, merge=merge),
            request_viewport_update=self._request_viewport_update,
        )
        service.set_selected_local_transform(position=(0, 0, 1.5))
        service.set_selected_local_transform(position=(0, 0, 2))
        history.stack.undo()
        original = history.stack
        playing = TcScene.create("playing")
        try:
            playing.load_from_data(self.scene.serialize())
            self.selected_entity = playing.get_entity(self.entity.uuid)
            snapshots = []
            history.changed.connect(snapshots.append)
            history.set_scene(playing)
            self.assertFalse(history.stack.can_undo)
            self.assertFalse(history.stack.can_redo)
            self.assertEqual(snapshots[-1].done, ())
            service.set_selected_local_transform(position=(0, 0, 1.25), merge=True)
            self.assertAlmostEqual(self.selected_entity.transform.local_position().z, 1.25)
            self.assertAlmostEqual(self.entity.transform.local_position().z, 1.5)
            history.stack.undo()
            self.assertAlmostEqual(self.selected_entity.transform.local_position().z, 1.5)
            history.stack.redo()
            history.set_scene(TcScene(self.scene.scene_handle()))
            self.assertIs(history.stack, original)
            self.assertEqual(len(snapshots[-1].done), 1)
            self.assertEqual(len(snapshots[-1].undone), 1)
            history.stack.redo()
            self.assertAlmostEqual(self.entity.transform.local_position().z, 2)
            history.stack.undo()
            history.stack.undo()
            history.stack.redo()
            self.assertAlmostEqual(self.entity.transform.local_position().z, 1.5)
        finally:
            playing.destroy()

    def test_reloaded_document_cannot_undo_edits_to_its_old_instance(self) -> None:
        history = UndoHistoryController(self.undo_stack)
        first = TcScene.create("document")
        try:
            first.load_from_data(self.scene.serialize())
            history.set_scene(first)
            entity = first.get_entity(self.entity.uuid)
            history.stack.push(RenameEntityCommand(entity, entity.name, "Old"))
            history.set_scene(None)
            self.assertFalse(history.stack.can_undo)
            history.set_scene(first)
            self.assertTrue(history.stack.can_undo)
            history.set_scene(None)
        finally:
            first.destroy()

        replacement = TcScene.create("document")
        try:
            replacement.load_from_data(self.scene.serialize())
            history.set_scene(replacement)
            self.assertFalse(history.stack.can_undo)
            self.assertFalse(history.stack.can_redo)
            self.assertIsNone(history.stack.undo())
        finally:
            replacement.destroy()

    def test_explicit_entity_from_inactive_scene_cannot_enter_current_history(self) -> None:
        other = TcScene.create("other")
        try:
            other.load_from_data(self.scene.serialize())
            service = EditorSceneEditService(
                scene_provider=lambda: other,
                get_selected_entity=lambda: None,
                push_undo_command=lambda command, merge: self.undo_stack.push(command, merge=merge),
                request_viewport_update=self._request_viewport_update,
            )
            with self.assertRaisesRegex(RuntimeError, "active scene"):
                service.set_entity_local_transform(self.entity, position=(2, 0, 0))
            self.assertEqual(self.entity.transform.local_position().x, 0)
            self.assertFalse(self.undo_stack.can_undo)
            service.set_entity_local_transform(
                other.get_entity(self.entity.uuid), position=(3, 0, 0)
            )
            self.assertTrue(self.undo_stack.can_undo)
        finally:
            other.destroy()

    def test_merge_requires_the_same_scene_even_in_a_shared_stack(self) -> None:
        playing = TcScene.create("playing")
        try:
            playing.load_from_data(self.scene.serialize())
            copy = playing.get_entity(self.entity.uuid)
            self.service.set_entity_local_transform(self.entity, position=(0, 0, 1.5))
            self.service.set_entity_local_transform(copy, position=(0, 0, 1.25), merge=True)
            self.assertEqual(len(self.undo_stack), 2)
            self.undo_stack.undo()
            self.assertEqual(copy.transform.local_position().z, 0)
            self.assertAlmostEqual(self.entity.transform.local_position().z, 1.5)
            self.undo_stack.push(RenameEntityCommand(self.entity, "entity", "Original"))
            self.undo_stack.push(RenameEntityCommand(copy, "entity", "Copy"), merge=True)
            self.undo_stack.undo()
            self.assertEqual(copy.name, "entity")
            self.assertEqual(self.entity.name, "Original")
        finally:
            playing.destroy()

    def test_service_reports_whether_a_failed_edit_reached_the_stack(self) -> None:
        def blocked():
            raise ValueError("unavailable")

        service = EditorSceneEditService(
            get_selected_entity=lambda: self.entity,
            push_undo_command=lambda _command, _merge: blocked(),
            request_viewport_update=blocked,
        )
        with self.assertRaisesRegex(RuntimeError, "Unable to record") as rejected:
            service.set_selected_local_transform(position=(2, 0, 0))
        self.assertIsInstance(rejected.exception.__cause__, ValueError)
        self.assertEqual(self.entity.transform.local_position().x, 0)

        service = EditorSceneEditService(
            get_selected_entity=lambda: self.entity,
            push_undo_command=self.undo_stack.push,
            request_viewport_update=blocked,
        )
        with self.assertRaisesRegex(RuntimeError, "applied but") as applied:
            service.set_selected_local_transform(position=(2, 0, 0))
        self.assertIsInstance(applied.exception.__cause__, ValueError)
        self.assertEqual(self.entity.transform.local_position().x, 2)
        self.undo_stack.undo()
        self.assertEqual(self.entity.transform.local_position().x, 0)

    def test_explicit_entity_preserves_omitted_local_values(self) -> None:
        initial_pose = self.entity.transform.local_pose()
        self.service.set_entity_local_transform(
            self.entity,
            rotation=Quat(0.0, 0.0, 1.0, 0.0),
        )

        pose = self.entity.transform.local_pose()
        self.assertEqual(tuple(pose.lin), tuple(initial_pose.lin))
        self.assertEqual(tuple(pose.scale), tuple(initial_pose.scale))
        self.assertEqual((pose.ang.x, pose.ang.y, pose.ang.z, pose.ang.w), (0.0, 0.0, 1.0, 0.0))

    def test_service_reports_missing_selection_and_invalid_values(self) -> None:
        self.selected_entity = None
        with self.assertRaisesRegex(RuntimeError, "selected entity is unavailable"):
            self.service.set_selected_local_transform(position=(1.0, 2.0, 3.0))

        self.selected_entity = self.entity
        with self.assertRaisesRegex(RuntimeError, "position must be Vec3"):
            self.service.set_selected_local_transform(position=(1.0, 2.0))
        with self.assertRaisesRegex(RuntimeError, "zero quaternion"):
            self.service.set_selected_local_transform(rotation=(0.0, 0.0, 0.0, 0.0))

    def test_executor_exposes_public_scene_edit_service(self) -> None:
        executor = EditorPythonExecutor(lambda: {"scene_edit": self.service})

        result = executor.execute_script(
            "state = scene_edit.set_selected_local_transform(position=(4, 5, 6))\n"
            "print(state['position'])"
        )

        self.assertTrue(result.ok)
        self.assertEqual(result.output, "(4.0, 5.0, 6.0)\n")
        self.assertEqual(len(self.undo_stack), 1)
        self.assertEqual(self.render_updates, 1)
