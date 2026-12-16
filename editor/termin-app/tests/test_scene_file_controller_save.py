from termin.editor_core import scene_file_controller as scene_file_controller_module
from termin.editor_core.editor_state_io import EditorStateIO
from termin.editor_core.scene_file_controller import SceneFileController
from termin.project.settings import ProjectSettingsManager
from termin.engine import SceneKey, SceneRole


class _SceneManager:
    def __init__(
        self,
        calls: list[object],
        scene_path: str | None = None,
        occupied: set[SceneKey] | None = None,
    ) -> None:
        self.calls = calls
        self.scene_path = scene_path
        self.key = SceneKey("scene4.scene", SceneRole.AUTHORING)
        self.occupied = set() if occupied is None else set(occupied)

    def has_scene(self, key: SceneKey) -> bool:
        return key == self.key or key in self.occupied

    def get_scene_path(self, _key: SceneKey) -> str | None:
        return self.scene_path

    def save_scene(self, key: SceneKey, path: str) -> None:
        self.calls.append(("save", key, path))
        self.scene_path = path

    def rekey_scene(self, source: SceneKey, destination: SceneKey) -> bool:
        self.calls.append(("rekey", source, destination))
        if source != self.key:
            return False
        if destination in self.occupied:
            return False
        self.key = destination
        return True

    def set_scene_path(self, key: SceneKey, path: str) -> bool:
        if key != self.key:
            return False
        self.scene_path = path
        return True


class _ProjectSettings:
    def __init__(self, calls: list[object]) -> None:
        self.calls = calls

    def set_last_scene(self, path: str) -> None:
        self.calls.append(("last-scene", path))


def _controller(
    monkeypatch,
    calls,
    prepare_scene_for_save,
    *,
    scene_manager=None,
    dialog_service=None,
    project_root,
    state_io=None,
) -> SceneFileController:
    monkeypatch.setattr(
        scene_file_controller_module.log,
        "error",
        lambda message: calls.append(("log-error", message)),
    )
    return SceneFileController(
        push_undo_command=lambda command: command.do(),
        scene_manager=scene_manager or _SceneManager(calls),
        get_dialog_service=lambda: dialog_service,
        get_editor_scene_name=lambda: "scene4.scene",
        set_editor_scene_name=lambda name: calls.append(("active-identity", name)),
        get_scene=lambda: None,
        get_project_path=lambda: str(project_root),
        get_editor_state_io=lambda: state_io,
        prepare_scene_for_save=prepare_scene_for_save,
        has_editor_attachment=lambda: False,
        detach_editor_from_scene=lambda **_options: True,
        detach_scene_from_render=lambda _name, **_options: True,
        attach_editor_to_scene=lambda _name, **_options: True,
        attach_scene_to_render=lambda _name: True,
        get_scene_tree_controller=lambda: None,
        get_inspector_controller=lambda: None,
        observe_scene_events=lambda _scene: None,
        on_rendering_changed=lambda: None,
        request_viewport_update=lambda: None,
        update_window_title=lambda: None,
    )


def test_save_synchronizes_live_render_state_before_scene_serialization(
    monkeypatch, tmp_path
) -> None:
    calls: list[object] = []
    monkeypatch.setattr(
        ProjectSettingsManager,
        "instance",
        lambda: _ProjectSettings(calls),
    )
    controller = _controller(
        monkeypatch,
        calls,
        lambda name: calls.append(("prepare", name)),
        project_root=tmp_path,
    )
    path = str(tmp_path / "scene4.scene")

    controller.save_scene_to_file(path)

    assert calls[:2] == [
        ("prepare", "scene4.scene"),
        ("save", SceneKey("scene4.scene", SceneRole.AUTHORING), path),
    ]


def test_save_aborts_when_render_state_synchronization_fails(
    monkeypatch, tmp_path
) -> None:
    calls: list[object] = []
    path = str(tmp_path / "scene4.scene")
    monkeypatch.setattr(
        ProjectSettingsManager,
        "instance",
        lambda: _ProjectSettings(calls),
    )
    controller = _controller(
        monkeypatch,
        calls,
        lambda _name: False,
        scene_manager=_SceneManager(calls, path),
        project_root=tmp_path,
    )
    completions: list[bool] = []

    controller.save_scene(completions.append)

    assert completions == [False]
    assert not any(call[0] == "save" for call in calls)
    assert calls == [
        (
            "log-error",
            "Failed to save scene: "
            "Failed to synchronize scene state before saving 'scene4.scene'",
        )
    ]


def test_save_existing_scene_reports_success_after_persistence(
    monkeypatch, tmp_path
) -> None:
    calls: list[object] = []
    path = str(tmp_path / "scene4.scene")
    monkeypatch.setattr(
        ProjectSettingsManager,
        "instance",
        lambda: _ProjectSettings(calls),
    )
    controller = _controller(
        monkeypatch,
        calls,
        lambda _name: True,
        scene_manager=_SceneManager(calls, path),
        project_root=tmp_path,
    )
    completions: list[bool] = []

    controller.save_scene(completions.append)

    assert completions == [True]
    assert ("save", SceneKey("scene4.scene", SceneRole.AUTHORING), path) in calls


class _SaveDialog:
    def __init__(self) -> None:
        self.on_result = None

    def show_save_file(
        self,
        *,
        title,
        directory,
        filter_string,
        on_result,
        default_name="",
    ) -> None:
        self.on_result = on_result


def test_save_as_completes_only_after_dialog_result(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    dialogs = _SaveDialog()
    monkeypatch.setattr(
        ProjectSettingsManager,
        "instance",
        lambda: _ProjectSettings(calls),
    )
    controller = _controller(
        monkeypatch,
        calls,
        lambda _name: True,
        dialog_service=dialogs,
        project_root=tmp_path,
    )
    completions: list[bool] = []

    controller.save_scene(completions.append)

    assert completions == []
    assert dialogs.on_result is not None
    path = str(tmp_path / "saved.scene")
    dialogs.on_result(path)
    assert completions == [True]
    assert (
        "rekey",
        SceneKey("scene4.scene", SceneRole.AUTHORING),
        SceneKey("saved.scene", SceneRole.AUTHORING),
    ) in calls
    assert ("active-identity", "saved.scene") in calls
    assert ("save", SceneKey("saved.scene", SceneRole.AUTHORING), path) in calls


def test_save_as_cancellation_reports_failure(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    dialogs = _SaveDialog()
    controller = _controller(
        monkeypatch,
        calls,
        lambda _name: True,
        dialog_service=dialogs,
        project_root=tmp_path,
    )
    completions: list[bool] = []

    controller.save_scene(completions.append)

    assert dialogs.on_result is not None
    dialogs.on_result(None)
    assert completions == [False]
    assert not any(call[0] == "save" for call in calls)


def test_failed_save_as_preserves_target_editor_state(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    manager = _SceneManager(calls)
    monkeypatch.setattr(manager, "save_scene", lambda _key, _path: False)
    controller = _controller(
        monkeypatch, calls, lambda _name: True,
        scene_manager=manager, project_root=tmp_path, state_io=EditorStateIO(None),
    )
    target = tmp_path / "Levels" / "Main.scene"
    state_path = tmp_path / "project_settings" / ".scene_editor_state" / "Levels" / "Main.scene.json"
    state_path.parent.mkdir(parents=True)
    state_path.write_text('{"camera": {"radius": 4.0}}', encoding="utf-8")

    assert controller.save_scene_to_file(str(target)) is False
    assert EditorStateIO.read(state_path) == {"camera": {"radius": 4.0}}
    assert list(state_path.parent.iterdir()) == [state_path]
    assert manager.key == SceneKey("scene4.scene", SceneRole.AUTHORING)


def test_save_as_rejects_an_open_destination_identity(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    destination = SceneKey("Scenes/saved.scene", SceneRole.AUTHORING)
    manager = _SceneManager(calls, occupied={destination})
    controller = _controller(
        monkeypatch,
        calls,
        lambda _name: True,
        scene_manager=manager,
        project_root=tmp_path,
    )
    path = tmp_path / "Scenes" / "saved.scene"

    assert controller.save_scene_to_file(str(path)) is False
    assert not any(call[0] in {"rekey", "save"} for call in calls)
    assert any(
        call[0] == "log-error" and "destination identity is already open" in call[1]
        for call in calls
    )


def test_save_rejects_a_path_outside_the_project(monkeypatch, tmp_path) -> None:
    calls: list[object] = []
    project_root = tmp_path / "Project"
    controller = _controller(
        monkeypatch,
        calls,
        lambda _name: True,
        project_root=project_root,
    )

    assert controller.save_scene_to_file(str(tmp_path / "outside.scene")) is False
    assert not any(call[0] in {"rekey", "save"} for call in calls)
    assert any(
        call[0] == "log-error" and "outside project root" in call[1]
        for call in calls
    )
