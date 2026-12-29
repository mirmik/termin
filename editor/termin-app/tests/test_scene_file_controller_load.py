import json
from unittest.mock import Mock

import pytest

from scene_file_test_support import authoring_key, scene_editor as scene_editor
from termin.editor_core import scene_file_controller as scene_file_controller_module
from termin.editor_core.editor_state_io import EditorStateIO
from termin.glb_adapters import scene_animation_repair
from termin.player import bake_lighting


def _assert_load_failed(editor, path, diagnostic):
    assert not editor.controller.load_scene_from_file(str(path))
    assert editor.active == "old.scene"
    assert editor.manager.get_scene(authoring_key(editor.active)).equal(editor.original)
    editor.manager.close_scene.assert_not_called()
    editor.manager.register_scene.assert_not_called()
    editor.events.detach_editor.assert_not_called()
    editor.events.detach_render.assert_not_called()
    assert any(str(path) in message and diagnostic in message for message in editor.errors), editor.errors


@pytest.mark.parametrize(("payload", "diagnostic"), [
    pytest.param("{", "during parse", id="malformed"),
    pytest.param('{"scene":{"uuid":null}}', "Scene UUID", id="null-uuid"),
    pytest.param('{"scene":{"uuid":123}}', "Scene UUID", id="numeric-uuid"),
    pytest.param(json.dumps({"scene": {"uuid": "bad\0uuid"}}), "Scene UUID", id="truncated-uuid"),
    pytest.param('{"scene":{"entities":[]}}', "during repair", id="animation-repair"),
])
def test_failure_before_staging_leaves_active_scene_untouched(
    scene_editor, tmp_path, monkeypatch, payload, diagnostic,
):
    path = tmp_path / "broken.scene"
    path.write_text(payload, encoding="utf-8")
    create = Mock()
    monkeypatch.setattr(scene_file_controller_module, "create_scene_with_extensions", create)
    if diagnostic == "during repair":
        monkeypatch.setattr(scene_animation_repair, "repair_glb_animation_player_clip_refs",
                            Mock(side_effect=RuntimeError("repair failed")))
    _assert_load_failed(scene_editor, path, diagnostic)
    create.assert_not_called()


@pytest.mark.parametrize("stage", ["deserialize", "editor-state"])
def test_failed_load_destroys_only_the_staging_scene(scene_editor, tmp_path, monkeypatch, stage):
    path = tmp_path / "loaded.scene"
    path.write_text('{"scene":{"entities":[]}}', encoding="utf-8")
    staged = Mock()
    staged.is_alive.return_value = True
    monkeypatch.setattr(scene_file_controller_module, "create_scene_with_extensions", lambda *args: staged)
    monkeypatch.setattr(bake_lighting, "apply_baked_lighting", Mock(return_value=False))
    if stage == "deserialize":
        staged.load_from_data.side_effect = RuntimeError("load failed")
    else:
        monkeypatch.setattr(EditorStateIO, "read", Mock(side_effect=RuntimeError("editor state failed")))

    _assert_load_failed(scene_editor, path, f"during {stage}")
    staged.destroy.assert_called_once_with()


def test_load_publishes_populated_scene_once_and_preserves_same_named_neighbor(
    scene_editor, tmp_path, monkeypatch,
):
    editor = scene_editor
    events = editor.events
    other_key = authoring_key("Scenes/B/Main.scene")
    neighbor = editor.manager.create_scene(other_key)
    key = authoring_key("Scenes/A/Main.scene")
    path = tmp_path / key.identity
    path.parent.mkdir(parents=True)
    path.write_text('{"scene":{"entities":[{"name":"Lamp","uuid":"lamp"}]}}', encoding="utf-8")
    monkeypatch.setattr(bake_lighting, "apply_baked_lighting", events.lighting)
    messages = []
    monkeypatch.setattr(scene_file_controller_module.log, "info", messages.append)

    assert editor.controller.load_scene_from_file(str(path)), editor.errors
    assert editor.active == key.identity
    assert not editor.manager.has_scene(authoring_key("old.scene"))
    assert editor.manager.get_scene(other_key).equal(neighbor)
    loaded = editor.manager.get_scene(key)
    assert loaded.is_alive() and loaded.name == "Main"
    assert loaded.get_entity("lamp").name == "Lamp"
    editor.manager.register_scene.assert_called_once()
    events.attach_editor.assert_called_once_with(key, restore_state=False)
    events.attach_render.assert_called_once_with(key.identity)
    events.settings.set_last_scene.assert_called_once_with(str(path))
    events.upgrade.assert_called_once()
    staged, = events.upgrade.call_args.args
    assert staged.equal(loaded)
    events.lighting.assert_called_once_with(staged, str(path))
    order = [name for name, _, _ in events.method_calls]
    assert order.index("upgrade") < order.index("lighting") < order.index("detach_editor")

    # Nested commit stages can evolve. Every stage that starts must finish with timing data.
    trace = [line for line in messages if line.startswith("[SceneLoad]")]
    assert trace[0].startswith(f"[SceneLoad] begin path='{path}' thread=")
    assert trace[-1].startswith("[SceneLoad] complete elapsed_ms=")
    starts = [line.split("stage=")[1].split()[0] for line in trace if "stage-begin" in line]
    ends = [line for line in trace if "stage-end" in line]
    assert starts.index("parse") < starts.index("deserialize") < starts.index("unknown-component-upgrade")
    assert starts.index("unknown-component-upgrade") < starts.index("commit")
    assert sorted(starts) == sorted(line.split("stage=")[1].split()[0] for line in ends)
    assert all("duration_ms=" in line and "elapsed_ms=" in line for line in ends)


@pytest.mark.parametrize("uuid", ["071b3d92-9db7-52fb-bc75-f96b9ab3489f", "", None])
def test_scene_uuid_round_trips_through_native_staging(scene_editor, tmp_path, uuid):
    original = scene_editor.original
    controller = scene_editor.controller
    original.uuid = uuid or ""
    original.set_metadata_value("label", "persistent metadata")
    original.create_entity("persistent entity")
    path = tmp_path / "loaded.scene"
    assert controller.save_scene_to_file(str(path))
    before = json.loads(path.read_bytes())
    if uuid is None:
        del before["scene"]["uuid"]
        path.write_text(json.dumps(before), encoding="utf-8")
    assert controller.load_scene_from_file(str(path))
    assert scene_editor.active == path.name
    assert scene_editor.manager.get_scene(authoring_key(path.name)).uuid == (uuid or "")
    assert controller.save_scene_to_file(str(path))
    after = json.loads(path.read_bytes())
    assert after["scene"]["uuid"] == (uuid or "")
    assert after["scene"]["metadata"] == before["scene"]["metadata"]
    assert after["scene"]["entities"] == before["scene"]["entities"]


def test_scene_save_migrates_editor_state_and_restores_it_by_path(scene_editor, tmp_path):
    class Attachment:
        camera = None

        def set_camera_data(self, camera):
            self.camera = camera

        def get_camera_data(self):
            return self.camera

    attachment = Attachment()
    scene_editor.state_io = EditorStateIO(attachment)
    controller = scene_editor.controller
    camera = {"position": [1, 2, 3], "radius": 4.0}
    path = tmp_path / "Levels" / "Main.scene"
    path.parent.mkdir()
    legacy = {
        "scene": {
            "entities": [],
            "editor_camera": {"radius": 14.0},
            "metadata": {
                "termin": {"editor": {"entities_data": None, "viewport_camera_name": "camera"}},
                "label": "Authored scene",
            },
        },
        "editor": {"camera": camera},
    }
    original = json.dumps(legacy)
    path.write_text(original, encoding="utf-8")
    controller.load_scene_from_file(str(path))
    assert attachment.camera == camera
    assert path.read_text(encoding="utf-8") == original
    assert controller.save_scene_to_file(str(path))
    saved = path.read_bytes()
    document = json.loads(saved)
    assert "editor" not in document
    assert "editor_camera" not in document["scene"]
    assert document["scene"]["metadata"] == {"label": "Authored scene"}
    state_dir = tmp_path / "project_settings" / ".scene_editor_state"
    state_path = state_dir / "Levels" / "Main.scene.json"
    assert json.loads(state_path.read_bytes())["camera"] == camera

    attachment.camera = {"radius": 7.0}
    assert controller.save_scene_to_file(str(path))
    assert path.read_bytes() == saved

    # A generator can replace scene content at the same path. The local
    # state remains authoritative even if the generator emits old fields.
    path.write_text(original, encoding="utf-8")
    controller.load_scene_from_file(str(path))
    assert attachment.camera == {"radius": 7.0}

    # Save As stores the current state at the target, independent of the
    # source even when the scenes share a basename.
    other = tmp_path / "Main.scene"
    attachment.camera = {"radius": 9.0}
    assert controller.save_scene_to_file(str(other))
    assert json.loads((state_dir / "Main.scene.json").read_bytes())["camera"] == {"radius": 9.0}
    assert json.loads(state_path.read_bytes())["camera"] == {"radius": 7.0}
    controller.load_scene_from_file(str(other))
    assert attachment.camera == {"radius": 9.0}


def test_derived_scene_open_edit_refresh_save_and_recover(scene_editor, monkeypatch, tmp_path):
    from termin.editor_core.scene_edit_service import EditorSceneEditService
    from termin.editor_core.undo_stack import UndoStack

    def regenerate(scale, uuid="base"):
        base.write_text(json.dumps({"scene": {"uuid": uuid, "entities": [
            {"uuid": "lamp", "name": "Lamp", "scale": [scale] * 3, "pose": {"position": [scale, 0, 0]}},
        ]}}), encoding="utf-8")
        return base.read_bytes()

    base = tmp_path / "City.generated.scene"
    city = tmp_path / "City.scene"
    first = regenerate(1)
    controller, manager = scene_editor.controller, scene_editor.manager
    assert controller.load_scene_from_file(str(base))
    assert controller.editing is None
    assert controller.create_derived_scene_to_file(str(city))
    assert controller.editing.document.uuid != "base"
    assert controller.editing.query("lamp", None, "transform.position") == (False, [1, 0, 0], base.name)
    assert base.read_bytes() == first
    initial = city.read_bytes()
    stack = UndoStack()
    service = EditorSceneEditService(
        get_selected_entity=lambda: controller.editing.scene.get_entity("lamp"),
        push_undo_command=lambda cmd, merge: stack.push(controller.editing.wrap(cmd), merge=merge),
        request_viewport_update=lambda: None,
    )
    service.set_selected_local_transform(position=[2, 0, 0])
    service.set_selected_local_transform(position=[3, 0, 0], merge=True)
    assert len(stack) == 1
    stack.undo()
    assert not controller.editing.dirty
    stack.redo()
    assert controller.editing.dirty
    old = controller.editing
    regenerate(5, "wrong-id")
    assert not controller.refresh_base()
    assert controller.editing is old and old.scene.is_alive()
    stack.undo()
    stack.redo()
    second = regenerate(4)
    with monkeypatch.context() as patch:
        def fail_attachment(key, *, restore_state):
            if not restore_state:
                raise RuntimeError("staging attachment rejected")
            return True

        patch.setattr(controller, "_attach_editor_to_scene", fail_attachment)
        assert not controller.refresh_base()
        assert controller.editing is old and old.scene.is_alive()
        assert len(manager.scene_entries()) == 1
        stack.undo()
        stack.redo()
    assert controller.refresh_base()
    assert not old.scene.is_alive()
    updated = controller.editing
    assert updated.dirty
    assert updated.query("lamp", None, "transform.position") == (True, [4, 0, 0], base.name)
    lamp = updated.scene.get_entity("lamp")
    assert list(lamp.transform.local_pose().lin) == [3, 0, 0]
    assert list(lamp.transform.local_pose().scale) == [4, 4, 4]
    assert city.read_bytes() == initial
    assert not controller.save_scene_to_file(str(base))
    assert scene_editor.active == city.name and controller.editing is updated
    assert manager.get_scene_path(authoring_key(city.name)) == str(city)
    assert controller.save_scene_to_file(str(city))
    assert not updated.dirty
    assert json.loads(city.read_text())["derived_scene"]["overrides"] == {
        "entities": {"lamp": {"fields": {"transform.position": [3, 0, 0]}}},
    }
    assert base.read_bytes() == second
    assert controller.load_scene_from_file(str(city))
    reopened = controller.editing
    assert list(reopened.scene.get_entity("lamp").transform.local_pose().lin) == [3, 0, 0]
    stack = UndoStack()
    stack.push(reopened.field_action("lamp", None, "transform.position", reset=True))
    assert list(reopened.scene.get_entity("lamp").transform.local_pose().lin) == [4, 0, 0]
    assert reopened.layer.local == {}
    stack.undo()
    assert not reopened.dirty
    stack.redo()
    fork = tmp_path / "Fork.scene"
    uuid = reopened.document.uuid
    assert controller.save_scene_to_file(str(fork))
    assert reopened.scene.uuid == reopened.document.uuid != uuid
    assert json.loads(fork.read_text())["derived_scene"]["overrides"] == {}
    unchanged = fork.read_bytes()
    reopened.scene.get_entity("lamp").name = "Not recorded"
    assert not controller.save_scene_to_file(str(fork))
    assert unchanged == fork.read_bytes()
    assert controller.load_scene_from_file(str(base))
    assert controller.editing is None


class _ReviewDialogs:
    def __init__(self):
        self.review = None
        self.errors = []

    def show_review(self, **options):
        assert self.review is None
        self.review = options

    def show_list_choice(self, **options):
        assert self.review is None
        self.review = options

    def select(self, index):
        review, self.review = self.review, None
        review["on_result"](index)

    def choose(self, choice):
        review, self.review = self.review, None
        assert choice in review["choices"]
        review["on_result"](choice)

    def show_error(self, title, message):
        self.errors.append((title, message))

    def show_save_file(self, **options):
        self.choose_file = options["on_result"]


@pytest.fixture
def review_scene(scene_editor, tmp_path):
    base = tmp_path / "Base.scene"
    base.write_text(json.dumps({"scene": {"uuid": "base", "entities": [
        {"uuid": "lamp", "name": "Lamp"},
    ]}}), encoding="utf-8")
    scene_editor.dialogs = _ReviewDialogs()
    controller = scene_editor.controller
    assert controller.load_scene_from_file(str(base))
    assert controller.create_derived_scene_to_file(str(tmp_path / "City.scene"))
    return controller, scene_editor.dialogs, scene_editor.stack


def test_save_as_cancellation_and_stale_review_keep_file_and_session(review_scene, tmp_path):
    controller, dialogs, stack = review_scene
    original = controller.editing
    path = original.document.path
    before = path.read_bytes()
    uid = original.scene.create_entity("Direct").uuid
    fork = tmp_path / "Fork.scene"
    done = []
    controller.save_scene_as(done.append)
    dialogs.choose_file(str(fork))
    assert dialogs.review["choices"] == ["Discard All", "Cancel"]
    assert uid in dialogs.review["details"]
    assert done == []
    dialogs.choose("Cancel")
    assert done == [False]
    assert controller.editing is original and original.scene.get_entity(uid) is not None
    assert path.read_bytes() == before and not fork.exists()
    assert controller._scene_manager.get_scene_path(authoring_key(path.name)) == str(path)
    controller.save_scene(done.append)
    original.scene.get_entity("lamp").name = "Edited during review"
    dialogs.choose("Discard All")
    assert done == [False, False] and "changed during review" in dialogs.errors[-1][1]
    assert controller.editing is original and original.scene.get_entity(uid) is not None
    assert path.read_bytes() == before and not original.dirty and len(stack) == 0


def test_review_before_save_and_reload_keeps_undo_for_field_edits(review_scene):
    controller, dialogs, stack = review_scene
    session = controller.editing
    lamp = session.scene.get_entity("lamp")
    lamp.name = "Direct"
    done = []
    controller.save_scene(done.append)
    assert done == [] and dialogs.review["cancel"] == "Cancel"
    assert "lamp.name" in dialogs.review["details"]
    dialogs.choose("Record Changes")
    assert done == [True] and not session.dirty and len(stack) == 1
    stack.undo()
    assert lamp.name == "Lamp" and session.dirty
    stack.redo()
    assert lamp.name == "Direct" and not session.dirty
    lamp.name = "Discard"
    controller.save_scene(done.append)
    dialogs.choose("Discard All")
    assert controller.editing is session and len(stack) == 1
    assert lamp.name == "Direct" and not session.dirty
    lamp.name = "After refresh"
    controller.request_refresh_base(done.append)
    dialogs.choose("Record Changes")
    assert done == [True, True, True] and not dialogs.errors
    assert controller.editing.scene.get_entity("lamp").name == "After refresh"
    assert controller.editing.dirty
    assert controller.load_scene_from_file(str(session.document.path))
    assert controller.editing.scene.get_entity("lamp").name == "Direct"


@pytest.mark.parametrize("choice", ["Keep Fields Only", "Discard All"])
def test_mixed_review_rebuilds_from_open_base_and_keeps_unsaved_layer(review_scene, choice, monkeypatch):
    controller, dialogs, stack = review_scene
    session = controller.editing
    stack.push(session.field_action("lamp", None, "transform.scale", reset=False))
    pinned = session.layer
    session.scene.get_entity("lamp").name = "New"
    added = session.scene.create_entity("Direct addition").uuid
    path = session.document.path
    before = path.read_bytes()
    base = session.ancestors[0]
    base.write_text(base.read_text().replace("Lamp", "Changed on disk"), encoding="utf-8")
    base_on_disk = base.read_bytes()
    done = []
    with monkeypatch.context() as patch:
        patch.setattr(scene_file_controller_module, "create_scene_with_extensions", lambda *args: None)
        controller.save_scene(done.append)
        assert dialogs.review["choices"] == ["Keep Fields Only", "Discard All", "Cancel"]
        assert "clears Undo history" in dialogs.review["message"]
        dialogs.choose(choice)
        assert done == [False] and dialogs.errors
        assert controller.editing is session and session.layer is pinned
        assert session.scene.get_entity(added) is not None
        assert path.read_bytes() == before
    controller.save_scene(done.append)
    dialogs.choose(choice)
    assert done == [False, True] and not session.scene.is_alive()
    edited = controller.editing
    assert edited.scene.get_entity(added) is None
    assert edited.scene.get_entity("lamp").name == ("New" if choice == "Keep Fields Only" else "Lamp")
    assert edited.layer.local["entities"]["lamp"]["fields"]["transform.scale"] == [1, 1, 1]
    assert base.read_bytes() == base_on_disk
    assert controller.load_scene_from_file(str(path))
    assert controller.editing.scene.get_entity("lamp").name == (
        "New" if choice == "Keep Fields Only" else "Changed on disk"
    )


def test_failed_reload_after_review_preserves_direct_and_recorded_changes(review_scene):
    controller, dialogs, stack = review_scene
    session = controller.editing
    stack.push(session.field_action("lamp", None, "transform.scale", reset=False))
    layer = session.layer
    session.scene.get_entity("lamp").name = "Direct"
    added = session.scene.create_entity("Unrecorded").uuid
    session.ancestors[0].write_text('{"scene":{"uuid":"wrong","entities":[]}}', encoding="utf-8")
    done = []
    controller.request_refresh_base(done.append)
    dialogs.choose("Keep Fields Only")
    assert done == [False] and dialogs.errors
    assert controller.editing is session and session.layer is layer and len(stack) == 1
    assert session.scene.get_entity("lamp").name == "Direct"
    assert session.scene.get_entity(added) is not None


def test_unapplied_overrides_dialog_cancels_then_rebinds_and_rejects_stale_selection(review_scene):
    controller, dialogs, stack = review_scene
    before = controller.editing
    stack.push(before.field_action("lamp", None, "transform.scale", reset=False))
    assert controller.save_scene_to_file(str(before.document.path))
    base = before.ancestors[0]
    base.write_text(base.read_text().replace('"lamp"', '"east"'), encoding="utf-8")
    assert controller.refresh_base()
    session = controller.editing
    controller.show_unapplied_overrides()
    label, = dialogs.review["items"]
    assert "City.scene" in label and "lamp / transform.scale" in label and "missing entity" in label
    dialogs.select(0)
    dialogs.choose("Rebind...")
    assert "east" in dialogs.review["items"][0]
    dialogs.select(None)
    assert not session.dirty and len(session.diagnostics) == 1
    controller.show_unapplied_overrides()
    dialogs.select(0)
    dialogs.choose("Rebind...")
    dialogs.select(0)
    assert not session.diagnostics and session.dirty
    assert session.query("east", None, "transform.scale")[0]
    stack.undo()
    assert len(session.diagnostics) == 1 and not session.dirty
    controller.show_unapplied_overrides()
    dialogs.select(0)
    stack.redo()
    dialogs.choose("Remove")
    assert session.query("east", None, "transform.scale")[0]
    assert "scene changed" in dialogs.errors[-1][1]


def test_inherited_diagnostic_shows_read_only_details(review_scene, tmp_path):
    controller, dialogs, stack = review_scene
    city = controller.editing
    stack.push(city.field_action("lamp", None, "transform.scale", reset=False))
    assert controller.save_scene_to_file(str(city.document.path))
    assert controller.create_derived_scene_to_file(str(tmp_path / "Night.scene"))
    base = city.ancestors[0]
    base.write_text(base.read_text().replace('"lamp"', '"east"'), encoding="utf-8")
    assert controller.refresh_base()
    controller.show_unapplied_overrides()
    dialogs.select(0)
    assert dialogs.review["choices"] == ["Close"]
    assert "City.scene" in dialogs.review["details"] and "read only" in dialogs.review["details"]
    dialogs.choose("Close")
    assert not controller.editing.dirty and not dialogs.errors
