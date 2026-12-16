import json

import pytest

from termin.editor_core import scene_file_controller as scene_file_controller_module
from termin.editor_core.editor_state_io import EditorStateIO
from termin.editor_core.scene_file_controller import SceneFileController
from termin.glb_adapters import scene_animation_repair
from termin.player import bake_lighting
from termin.project.settings import ProjectSettingsManager
from termin.project_modules import runtime as project_modules_runtime
from termin.engine import SceneKey, SceneManager, SceneRole


def _authoring_key(identity: str) -> SceneKey:
    return SceneKey(identity, SceneRole.AUTHORING)


class _Scene:
    def __init__(self, calls: list[object], *, load_error: Exception | None = None) -> None:
        self.calls = calls
        self.load_error = load_error
        self.alive = True

    def is_alive(self) -> bool:
        return self.alive

    def load_from_data(self, data, *, context, update_settings: bool) -> None:
        self.calls.append(("deserialize", data, context, update_settings))
        if self.load_error is not None:
            raise self.load_error

    def notify_editor_start(self) -> None:
        self.calls.append("editor-start")

    def scene_handle(self):
        return self

    def destroy(self) -> None:
        self.calls.append(("destroy-stage", self))
        self.alive = False


class _SceneManager:
    def __init__(self, calls: list[object], old_scene: _Scene) -> None:
        self.calls = calls
        self.scenes = {_authoring_key("old"): old_scene}

    def has_scene(self, key: SceneKey) -> bool:
        return key in self.scenes

    def get_scene(self, key: SceneKey):
        return self.scenes.get(key)

    def close_scene(self, key: SceneKey) -> None:
        self.calls.append(("close", key))
        del self.scenes[key]

    def register_scene(self, key: SceneKey, scene: _Scene) -> bool:
        self.calls.append(("register", key, scene))
        self.scenes[key] = scene
        return True

    def set_scene_path(self, key: SceneKey, path: str) -> bool:
        self.calls.append(("path", key, path))
        return True

    def set_mode(self, key: SceneKey, mode) -> bool:
        self.calls.append(("mode", key, mode))
        return True


class _ProjectSettings:
    def __init__(self, calls: list[object]) -> None:
        self.calls = calls

    def set_last_scene(self, path: str) -> None:
        self.calls.append(("last-scene", path))


def _build_controller(
    monkeypatch,
    calls: list[object],
    *,
    staged_scene: _Scene | None = None,
    project_root,
    manager: SceneManager | None = None,
    state_io: EditorStateIO | None = None,
    dialogs=None,
    push_undo_command=None,
    get_prefab_by_uuid=None,
) -> tuple[SceneFileController, _SceneManager | SceneManager, list[str | None]]:
    if manager is None:
        manager = _SceneManager(calls, _Scene(calls))
    active_name: list[str | None] = ["old"]

    if staged_scene is not None:
        monkeypatch.setattr(
            scene_file_controller_module,
            "create_scene_with_extensions",
            lambda name, uuid, extensions: (
                calls.append(("stage", name, uuid, extensions)) or staged_scene
            ),
        )
        monkeypatch.setattr(
            scene_file_controller_module,
            "default_scene_extensions",
            lambda: (11, 12),
        )
        monkeypatch.setattr(
            bake_lighting,
            "apply_baked_lighting",
            lambda scene, path: calls.append(("baked-lighting", scene, path)) or False,
        )
    monkeypatch.setattr(
        ProjectSettingsManager,
        "instance",
        lambda: _ProjectSettings(calls),
    )
    monkeypatch.setattr(
        project_modules_runtime,
        "upgrade_scene_unknown_components",
        lambda scene: calls.append(("upgrade", scene)),
    )
    monkeypatch.setattr(
        scene_file_controller_module.log,
        "error",
        lambda message: calls.append(("log-error", message)),
    )

    controller = SceneFileController(
        scene_manager=manager,
        get_prefab_by_uuid=get_prefab_by_uuid,
        get_dialog_service=lambda: dialogs,
        push_undo_command=push_undo_command,
        get_editor_scene_name=lambda: active_name[0],
        set_editor_scene_name=lambda name: (
            calls.append(("active-name", name)),
            active_name.__setitem__(0, name),
        ),
        get_scene=lambda: (
            None if active_name[0] is None else manager.get_scene(_authoring_key(active_name[0]))
        ),
        get_project_path=lambda: str(project_root),
        get_editor_state_io=lambda: state_io,
        prepare_scene_for_save=lambda _name: True,
        has_editor_attachment=lambda: True,
        detach_editor_from_scene=lambda **options: calls.append(
            ("detach-editor", options)
        ),
        detach_scene_from_render=lambda name, **options: calls.append(
            ("detach-render", name, options)
        ),
        attach_editor_to_scene=lambda name, **options: calls.append(
            ("attach-editor", name, options)
        ),
        attach_scene_to_render=lambda name: calls.append(("attach-render", name)),
        get_scene_tree_controller=lambda: None,
        get_inspector_controller=lambda: None,
        observe_scene_events=lambda scene: calls.append(("observe", scene)),
        on_rendering_changed=lambda: calls.append("rendering-changed"),
        request_viewport_update=lambda: calls.append("viewport-update"),
        update_window_title=lambda: calls.append("title-update"),
    )
    return controller, manager, active_name


def _write_scene(tmp_path) -> str:
    path = tmp_path / "loaded.scene"
    path.write_text(json.dumps({"scene": {"entities": []}}), encoding="utf-8")
    return str(path)


def _assert_old_scene_untouched(
    calls: list[object],
    manager: _SceneManager,
    active_name: list[str | None],
) -> None:
    assert active_name == ["old"]
    assert manager.has_scene(_authoring_key("old"))
    assert not any(
        isinstance(call, tuple)
        and call[0] in {"close", "register", "detach-editor", "detach-render"}
        for call in calls
    )


@pytest.mark.parametrize("invalid_uuid", [None, 123, "truncated\0uuid"])
def test_invalid_scene_uuid_preserves_active_scene(monkeypatch, tmp_path, invalid_uuid) -> None:
    calls: list[object] = []
    controller, manager, active_name = _build_controller(
        monkeypatch, calls, staged_scene=_Scene(calls), project_root=tmp_path
    )
    path = tmp_path / "broken.scene"
    path.write_text(json.dumps({"scene": {"uuid": invalid_uuid, "entities": []}}), encoding="utf-8")

    controller.load_scene_from_file(str(path))

    _assert_old_scene_untouched(calls, manager, active_name)
    assert not any(isinstance(call, tuple) and call[0] == "stage" for call in calls)
    assert any(
        isinstance(call, tuple) and call[0] == "log-error" and "Scene UUID" in call[1]
        for call in calls
    )


@pytest.mark.parametrize("uuid", ["071b3d92-9db7-52fb-bc75-f96b9ab3489f", "", None])
def test_scene_uuid_round_trips_through_native_staging(monkeypatch, tmp_path, uuid) -> None:
    manager = SceneManager()
    original = manager.create_scene(_authoring_key("old"))
    original.uuid = uuid or ""
    original.set_metadata_value("label", "persistent metadata")
    original.create_entity("persistent entity")
    controller, _, active_name = _build_controller(
        monkeypatch, [], project_root=tmp_path, manager=manager
    )
    path = tmp_path / "loaded.scene"
    try:
        assert controller.save_scene_to_file(str(path))
        before = json.loads(path.read_text(encoding="utf-8"))
        if uuid is None:
            del before["scene"]["uuid"]
            path.write_text(json.dumps(before), encoding="utf-8")
        controller.load_scene_from_file(str(path))
        loaded = manager.get_scene(_authoring_key("loaded.scene"))
        assert active_name == ["loaded.scene"]
        assert loaded.uuid == (uuid or "")
        assert controller.save_scene_to_file(str(path))
        after = json.loads(path.read_text(encoding="utf-8"))
        assert after["scene"]["uuid"] == (uuid or "")
        assert after["scene"]["metadata"] == before["scene"]["metadata"]
        assert after["scene"]["entities"] == before["scene"]["entities"]
    finally:
        manager.close_scene(_authoring_key(active_name[0]))


def test_scene_save_migrates_editor_state_and_restores_it_by_path(monkeypatch, tmp_path):
    class Attachment:
        camera = None

        def set_camera_data(self, camera):
            self.camera = camera

        def get_camera_data(self):
            return self.camera

    manager = SceneManager()
    attachment = Attachment()
    state_io = EditorStateIO(attachment)
    controller, _, active_name = _build_controller(
        monkeypatch, [], project_root=tmp_path, manager=manager, state_io=state_io
    )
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
    try:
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
    finally:
        manager.close_scene(_authoring_key(active_name[0]))


def test_malformed_scene_does_not_replace_active_scene(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    staged_scene = _Scene(calls)
    controller, manager, active_name = _build_controller(
        monkeypatch,
        calls,
        staged_scene=staged_scene,
        project_root=tmp_path,
    )
    path = tmp_path / "broken.scene"
    path.write_text("{", encoding="utf-8")

    controller.load_scene_from_file(str(path))

    _assert_old_scene_untouched(calls, manager, active_name)
    assert not any(isinstance(call, tuple) and call[0] == "stage" for call in calls)
    assert any(
        isinstance(call, tuple)
        and call[0] == "log-error"
        and str(path) in call[1]
        and "during parse" in call[1]
        for call in calls
    )


def test_repair_failure_does_not_create_or_replace_scene(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    staged_scene = _Scene(calls)
    controller, manager, active_name = _build_controller(
        monkeypatch,
        calls,
        staged_scene=staged_scene,
        project_root=tmp_path,
    )
    monkeypatch.setattr(
        scene_animation_repair,
        "repair_glb_animation_player_clip_refs",
        lambda _data: (_ for _ in ()).throw(RuntimeError("repair failed")),
    )
    path = _write_scene(tmp_path)

    controller.load_scene_from_file(path)

    _assert_old_scene_untouched(calls, manager, active_name)
    assert not any(isinstance(call, tuple) and call[0] == "stage" for call in calls)
    assert any(
        isinstance(call, tuple)
        and call[0] == "log-error"
        and path in call[1]
        and "during repair" in call[1]
        for call in calls
    )


@pytest.mark.parametrize("failure_stage", ["deserialize", "editor-state"])
def test_failure_after_staging_creation_destroys_only_staging_scene(
    monkeypatch,
    tmp_path,
    failure_stage: str,
) -> None:
    calls: list[object] = []
    staged_scene = _Scene(
        calls,
        load_error=(
            RuntimeError("load failed") if failure_stage == "deserialize" else None
        ),
    )
    controller, manager, active_name = _build_controller(
        monkeypatch,
        calls,
        staged_scene=staged_scene,
        project_root=tmp_path,
    )
    if failure_stage == "editor-state":
        monkeypatch.setattr(
            scene_file_controller_module.EditorStateIO,
            "read",
            lambda _path: (_ for _ in ()).throw(RuntimeError("editor state failed")),
        )
    path = _write_scene(tmp_path)

    controller.load_scene_from_file(path)

    _assert_old_scene_untouched(calls, manager, active_name)
    assert not staged_scene.alive
    assert calls.count(("destroy-stage", staged_scene)) == 1
    assert any(
        isinstance(call, tuple)
        and call[0] == "log-error"
        and path in call[1]
        and f"during {failure_stage}" in call[1]
        for call in calls
    )


def test_successful_load_commits_staged_scene_once(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    staged_scene = _Scene(calls)
    controller, manager, active_name = _build_controller(
        monkeypatch,
        calls,
        staged_scene=staged_scene,
        project_root=tmp_path,
    )
    replace_calls = 0
    original_replace = controller._replace_scene

    def replace_scene(**kwargs) -> None:
        nonlocal replace_calls
        replace_calls += 1
        original_replace(**kwargs)

    monkeypatch.setattr(controller, "_replace_scene", replace_scene)
    path = _write_scene(tmp_path)

    controller.load_scene_from_file(path)

    assert replace_calls == 1
    assert active_name == ["loaded.scene"]
    assert not manager.has_scene(_authoring_key("old"))
    assert manager.get_scene(_authoring_key("loaded.scene")) is staged_scene
    assert staged_scene.alive
    assert not any(
        isinstance(call, tuple) and call[0] == "destroy-stage" for call in calls
    )
    detach_editor_index = next(
        index
        for index, call in enumerate(calls)
        if isinstance(call, tuple) and call[0] == "detach-editor"
    )
    deserialize_index = next(
        index
        for index, call in enumerate(calls)
        if isinstance(call, tuple) and call[0] == "deserialize"
    )
    lighting_index = calls.index(("baked-lighting", staged_scene, path))
    assert deserialize_index < calls.index(("upgrade", staged_scene)) < lighting_index < detach_editor_index
    assert calls.count(("register", _authoring_key("loaded.scene"), staged_scene)) == 1
    assert ("stage", "loaded", "", (11, 12)) in calls
    assert (
        "attach-editor",
        _authoring_key("loaded.scene"),
        {"restore_state": False},
    ) in calls
    assert ("attach-render", "loaded.scene") in calls
    assert ("last-scene", path) in calls


def test_equal_stems_in_different_directories_have_distinct_identities(
    monkeypatch, tmp_path
) -> None:
    calls: list[object] = []
    staged_scene = _Scene(calls)
    controller, manager, active_name = _build_controller(
        monkeypatch,
        calls,
        staged_scene=staged_scene,
        project_root=tmp_path,
    )
    other_key = _authoring_key("Scenes/B/Main.scene")
    other_scene = _Scene(calls)
    manager.scenes[other_key] = other_scene
    path = tmp_path / "Scenes" / "A" / "Main.scene"
    path.parent.mkdir(parents=True)
    path.write_text(json.dumps({"scene": {"entities": []}}), encoding="utf-8")

    controller.load_scene_from_file(str(path))

    loaded_key = _authoring_key("Scenes/A/Main.scene")
    assert active_name == [loaded_key.identity]
    assert manager.get_scene(loaded_key) is staged_scene
    assert manager.get_scene(other_key) is other_scene
    assert ("stage", "Main", "", (11, 12)) in calls


def test_successful_load_logs_realtime_stage_boundaries(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    messages: list[str] = []
    staged_scene = _Scene(calls)
    controller, _manager, _active_name = _build_controller(
        monkeypatch,
        calls,
        staged_scene=staged_scene,
        project_root=tmp_path,
    )
    monkeypatch.setattr(scene_file_controller_module.log, "info", messages.append)
    path = _write_scene(tmp_path)

    controller.load_scene_from_file(path)

    expected_stages = [
        "parse",
        "extract",
        "repair",
        "staging-create",
        "deserialize",
        "editor-start",
        "unknown-component-upgrade",
        "baked-lighting",
        "editor-state",
        "commit",
        "commit-detach-editor",
        "commit-detach-render",
        "commit-close-old-scene",
        "commit-register-scene",
        "commit-scene-tree",
        "commit-observe-scene",
        "commit-attach-editor",
        "commit-attach-render",
        "commit-rendering-changed",
        "commit-viewport-update",
        "commit-window-title",
        "commit-project-settings",
    ]
    begin_positions = [
        next(
            index
            for index, message in enumerate(messages)
            if f"stage-begin stage={stage} " in message
        )
        for stage in expected_stages
    ]

    assert messages[0].startswith(f"[SceneLoad] begin path='{path}' thread=")
    assert begin_positions == sorted(begin_positions)
    assert all(
        any(
            f"stage-end stage={stage} " in message
            and "duration_ms=" in message
            and "elapsed_ms=" in message
            for message in messages
        )
        for stage in expected_stages
    )
    assert messages[-1].startswith("[SceneLoad] complete elapsed_ms=")


def test_derived_scene_open_edit_refresh_save_and_recover(monkeypatch, tmp_path):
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
    manager = SceneManager()
    manager.create_scene(_authoring_key("old"))
    calls = []
    controller, _, active = _build_controller(monkeypatch, calls, project_root=tmp_path, manager=manager)
    try:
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
        assert active[0] == city.name and controller.editing is updated
        assert manager.get_scene_path(_authoring_key(city.name)) == str(city)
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
    finally:
        manager.close_scene(_authoring_key(active[0]))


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

    def show_multi_choice(self, **options):
        self.show_list_choice(**options)

    def show_open_file(self, **options):
        self.show_list_choice(**options)

    def show_choice(self, title, message, choices, on_result, **options):
        self.show_review(title=title, message=message, choices=choices, on_result=on_result, **options)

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
def review_scene(monkeypatch, tmp_path):
    from termin.editor_core.undo_stack import UndoStack

    base = tmp_path / "Base.scene"
    base.write_text(json.dumps({"scene": {"uuid": "base", "entities": [
        {"uuid": "lamp", "name": "Lamp"},
    ]}}), encoding="utf-8")
    manager = SceneManager()
    manager.create_scene(_authoring_key("old"))
    dialogs = _ReviewDialogs()
    stack = UndoStack()
    controller, _, active = _build_controller(
        monkeypatch, [], project_root=tmp_path, manager=manager, dialogs=dialogs, push_undo_command=stack.push,
    )
    try:
        assert controller.load_scene_from_file(str(base))
        assert controller.create_derived_scene_to_file(str(tmp_path / "City.scene"))
        yield controller, dialogs, stack
    finally:
        manager.close_scene(_authoring_key(active[0]))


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
    assert controller._scene_manager.get_scene_path(_authoring_key(path.name)) == str(path)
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


@pytest.fixture
def generator_review(review_scene, tmp_path):
    from termin.scene.scene_overrides import FieldAddress

    controller, dialogs, stack = review_scene
    session = controller.editing
    stack.push(session.edit_fields({
        FieldAddress("", None, "time_scale"): 0.5,
        FieldAddress("lamp", None, "name"): "Lantern",
        FieldAddress("lamp", None, "transform.scale"): [2, 2, 2],
    }, "Change lamp and speed"))
    candidate = tmp_path / "Candidate.scene"
    data = json.loads(session.ancestors[0].read_text(encoding="utf-8"))
    data["scene"]["entities"][0].update(name="Lantern", scale=[2, 2, 2])
    candidate.write_text(json.dumps(data), encoding="utf-8")
    return controller, dialogs, stack, candidate


def test_generator_review_cancel_and_apply_only_explicit_selection(generator_review):
    controller, dialogs, stack, candidate = generator_review
    session = controller.editing
    layer = session.layer.local
    files = {path: path.read_bytes() for path in (session.document.path, *session.ancestors, candidate)}

    controller.show_transfer_to_generator()
    speed, name, scale = dialogs.review["items"]
    assert "time_scale" in speed and "Lantern" in name and "transform.scale" in scale
    dialogs.select(None)
    assert dialogs.review is None
    controller.show_transfer_to_generator()
    dialogs.select((1, 2))
    assert dialogs.review["title"] == "Choose Generated Base"
    dialogs.select(None)
    assert dialogs.review is None
    controller.show_transfer_to_generator()
    dialogs.select((1, 2))
    dialogs.select(str(candidate))
    assert dialogs.review["choices"] == ["Apply", "Cancel"]
    assert "City.scene" in dialogs.review["details"]
    dialogs.choose("Cancel")
    assert len(stack) == 1 and session.layer.local == layer

    controller.show_transfer_to_generator()
    dialogs.select((1, 2))
    dialogs.select(str(candidate))
    dialogs.choose("Apply")
    assert len(stack) == 2 and session.layer.local == {"settings": {"time_scale": 0.5}}
    stack.undo()
    assert session.layer.local == layer
    stack.redo()
    assert session.layer.local == {"settings": {"time_scale": 0.5}}
    assert all(path.read_bytes() == contents for path, contents in files.items())
    assert not dialogs.errors


def test_generator_review_differences_do_not_offer_apply(generator_review):
    controller, dialogs, stack, candidate = generator_review
    candidate.write_text(candidate.read_text(encoding="utf-8").replace("Lantern", "Other"), encoding="utf-8")
    controller.show_transfer_to_generator()
    dialogs.select((1, 2))
    dialogs.select(str(candidate))
    assert dialogs.review["choices"] == ["Close"] and "name" in dialogs.review["details"]
    dialogs.choose("Close")
    assert len(stack) == 1 and not dialogs.errors


@pytest.mark.parametrize("stage", ["selection", "file", "apply", "new-session"])
def test_generator_review_rejects_stale_dialog_callbacks(generator_review, stage):
    controller, dialogs, stack, candidate = generator_review
    controller.show_transfer_to_generator()
    if stage != "selection":
        dialogs.select((1, 2))
    if stage in ("apply", "new-session"):
        dialogs.select(str(candidate))
    if stage == "new-session":
        assert controller.refresh_base()
    else:
        stack.undo()
    session = controller.editing
    layer = session.layer
    if stage == "selection":
        dialogs.select((1, 2))
    elif stage == "file":
        dialogs.select(str(candidate))
    else:
        dialogs.choose("Apply")
    assert "scene changed" in dialogs.errors[-1][1]
    assert dialogs.review is None and session.layer is layer


def test_generator_review_requires_local_changes_in_a_derived_scene(review_scene):
    controller, dialogs, stack = review_scene
    controller.show_transfer_to_generator()
    assert "no local changes" in dialogs.review["message"]
    dialogs.choose("Close")
    assert controller.load_scene_from_file(str(controller.editing.ancestors[0]))
    controller.show_transfer_to_generator()
    assert "derived scene" in dialogs.review["message"]
    dialogs.choose("Close")
    assert not stack.done_commands and not dialogs.errors
