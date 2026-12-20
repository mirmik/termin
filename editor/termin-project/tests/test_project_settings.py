import json
import os

import pytest

from termin.project.application_identity import ProjectApplicationIdentity
from termin.project.ignored_paths import project_ignored_roots
from termin.project.settings import (
    ProjectClassificationMigrationError,
    ProjectPlayerWindowSettings,
    ProjectSettings,
    ProjectSettingsManager,
    RenderSyncMode,
    load_project_settings,
)
from termin.project.world_controller_selection import (
    ProjectWorldControllerSelection,
    WorldControllerSelectionError,
    create_selected_world_controller,
)
from termin.player.project_settings import ProjectRuntimeSettings
from termin.render import (
    PROJECT_RENDER_PHASE_CAPACITY,
    RenderSyncMode as CRenderSyncMode,
    configure_project_render_phases,
    find_render_phase,
    get_render_sync_mode,
    set_render_sync_mode,
)


def test_entry_scene_round_trips_as_a_project_relative_asset():
    settings = ProjectSettings.from_dict({"entry_scene": "Scenes/MainMenu.scene"})
    assert settings.to_dict()["entry_scene"] == "Scenes/MainMenu.scene"
    assert ProjectSettings.from_dict({}).entry_scene is None
    for path in ("../menu.scene", "/menu.scene", "C:/menu.scene", "menu.png"):
        with pytest.raises(ValueError, match="entry_scene"):
            ProjectSettings.from_dict({"entry_scene": path})


def test_project_render_phase_registry_is_indexed_and_explicit() -> None:
    names = [""] * PROJECT_RENDER_PHASE_CAPACITY
    names[3] = "gameplay_overlay"
    settings = ProjectSettings.from_dict({"render_phase_names": names})

    assert settings.render_phase_names[3] == "gameplay_overlay"
    assert settings.to_dict()["render_phase_names"] == names


def test_project_phase_name_limit_preserves_previous_project_and_file(tmp_path) -> None:
    mark = "pier." + "a" * 26
    names = [""] * PROJECT_RENDER_PHASE_CAPACITY
    names[-1] = mark
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    path = tmp_path / "project_settings" / "project.json"
    try:
        manager.set_render_phase_names(names)
        saved = path.read_bytes()
        manager.set_project_path(tmp_path)
        assert manager.settings.render_phase_names == names
        assert ProjectRuntimeSettings.from_dict(json.loads(saved)).render_phase_names == tuple(names)
        assert find_render_phase(mark) == 1 << 63
        other = tmp_path / "other"
        legacy = other / "project_settings" / "project.json"
        legacy.parent.mkdir(parents=True)
        for suffix in ("b", "c"):
            invalid = ["new", *names[1:-1], mark + suffix]
            with pytest.raises(ValueError, match="31"):
                manager.set_render_phase_names(invalid)
            legacy.write_text(json.dumps({"render_phase_names": invalid}), encoding="utf-8")
            with pytest.raises(ValueError, match="31"):
                manager.set_project_path(other)
            with pytest.raises(ValueError, match="31"):
                ProjectRuntimeSettings.from_dict(json.loads(legacy.read_bytes()))
            assert manager.project_path == tmp_path
            assert manager.settings.render_phase_names == names
            assert find_render_phase(mark) == 1 << 63
            assert path.read_bytes() == saved
        manager.settings.render_phase_names[-1] = mark + "b"
        assert not manager.save()
        assert path.read_bytes() == saved
    finally:
        configure_project_render_phases([""] * PROJECT_RENDER_PHASE_CAPACITY)


def test_project_render_phase_registry_rejects_duplicates_and_builtins() -> None:
    duplicate = [""] * PROJECT_RENDER_PHASE_CAPACITY
    duplicate[0] = duplicate[1] = "overlay"
    builtin = [""] * PROJECT_RENDER_PHASE_CAPACITY
    builtin[0] = "normal"

    for names in (duplicate, builtin):
        try:
            ProjectSettings.from_dict({"render_phase_names": names})
        except ValueError:
            pass
        else:
            raise AssertionError("invalid render phase registry must be rejected")


def test_project_settings_normalizes_ignored_resource_paths() -> None:
    settings = ProjectSettings.from_dict(
        {
            "ignored_resource_paths": [
                "Generated",
                "Generated",
                "Nested\\Cache",
                "",
                ".",
                "../outside",
                "/absolute",
                42,
            ],
        }
    )

    assert settings.ignored_resource_paths == [
        "Generated",
        "Nested/Cache",
    ]


def test_project_settings_serializes_ignored_resource_paths() -> None:
    settings = ProjectSettings(ignored_resource_paths=["Generated", "Cache"])

    assert settings.to_dict()["ignored_resource_paths"] == ["Generated", "Cache"]


def test_project_ignored_roots_include_private_service_and_generated_paths(tmp_path) -> None:
    project_root = tmp_path / "Game"
    settings = ProjectSettings(
        build_output_dir="out",
        ignored_resource_paths=["Generated"],
    )

    assert project_ignored_roots(project_root, settings) == (
        (project_root / ".termin").resolve(),
        (project_root / ".venv").resolve(),
        (project_root / "out").resolve(),
        (project_root / "Generated").resolve(),
    )


@pytest.mark.parametrize("value", ["./", "././", "C:/cache", "C:\\cache", "C:cache", "../outside"])
def test_project_output_and_ignore_paths_cannot_designate_a_root_or_drive(value):
    data = {"build_output_dir": value, "ignored_resource_paths": [value]}
    for reader in (ProjectSettings, ProjectRuntimeSettings):
        settings = reader.from_dict(data)
        assert settings.build_output_dir == "dist"
        assert not settings.ignored_resource_paths


def test_project_output_directory_is_normalized_by_both_consumers():
    data = {"build_output_dir": "  out\\./latest//assets/ "}
    for reader in (ProjectSettings, ProjectRuntimeSettings):
        assert reader.from_dict(data).build_output_dir == "out/latest/assets"


def test_ignored_resource_path_contract_is_shared_by_editor_build_and_player(tmp_path) -> None:
    values = [
        "Assets",
        "Nested\\Cache",
        "Assets",
        ".",
        "..",
        "../outside",
        "Nested/../outside",
        "/absolute",
        "",
        42,
    ]
    expected = ["Assets", "Nested/Cache"]
    data = {"ignored_resource_paths": values}

    editor_settings = ProjectSettings.from_dict(data)
    player_settings = ProjectRuntimeSettings.from_dict(data)

    project = tmp_path / "Game"
    settings_path = project / "project_settings" / "project.json"
    settings_path.parent.mkdir(parents=True)
    settings_path.write_text(json.dumps(data), encoding="utf-8")
    build_settings = load_project_settings(project)

    assert editor_settings.ignored_resource_paths == expected
    assert list(player_settings.ignored_resource_paths) == expected
    assert build_settings.ignored_resource_paths == expected


def test_render_sync_mode_runtime_binding_belongs_to_render_package() -> None:
    set_render_sync_mode(CRenderSyncMode.FLUSH)
    try:
        assert get_render_sync_mode() == CRenderSyncMode.FLUSH
        assert RenderSyncMode.FLUSH.to_c() == CRenderSyncMode.FLUSH
    finally:
        set_render_sync_mode(CRenderSyncMode.NONE)


@pytest.mark.parametrize("value,expected", [(True, True), (False, False), ("false", False), (1, False), (None, False)])
def test_background_scene_loading_requires_explicit_opt_in(value, expected):
    data = {"background_scene_loading": value} if value is not None else {}
    editor = ProjectSettings.from_dict(data)
    assert editor.background_scene_loading is expected
    assert ProjectRuntimeSettings.from_dict(data).background_scene_loading is expected
    assert ProjectRuntimeSettings.from_dict(editor.to_dict()).background_scene_loading is expected


@pytest.mark.parametrize("value,expected", [
    (0, 0), (120, 120), (-1, 0), (True, 0), ("60", 0), (1.5, 0), (2**31, 0), (None, 0),
])
def test_player_fps_has_one_project_and_runtime_contract(value, expected):
    data = {"player_window": {"target_fps": value}} if value is not None else {}
    settings = ProjectSettings.from_dict(data)
    assert settings.player_window.target_fps == expected
    assert settings.to_dict()["player_window"]["target_fps"] == expected
    assert ProjectRuntimeSettings.from_dict(data).player_window == settings.player_window


@pytest.mark.parametrize("value, expected", [(True, True), (False, False), (1, False), ("true", False), (None, False)])
def test_software_cursor_round_trip(value, expected):
    data = {"player_window": {"software_cursor": value}} if value is not None else {}
    settings = ProjectSettings.from_dict(data)
    assert settings.player_window.software_cursor is expected
    assert settings.to_dict()["player_window"]["software_cursor"] is expected
    assert ProjectRuntimeSettings.from_dict(data).player_window == settings.player_window


def test_project_settings_normalizes_player_window() -> None:
    settings = ProjectSettings.from_dict(
        {
            "player_window": {
                "width": 1600,
                "height": 900,
                "fullscreen": False,
                "vsync": False,
            }
        }
    )

    assert settings.player_window == ProjectPlayerWindowSettings(
        width=1600,
        height=900,
        fullscreen=False,
        vsync=False,
    )


def test_project_settings_invalid_player_window_fields_use_defaults() -> None:
    settings = ProjectSettings.from_dict(
        {
            "player_window": {
                "width": 0,
                "height": True,
                "fullscreen": "no",
                "vsync": "sometimes",
            }
        }
    )

    assert settings.player_window == ProjectPlayerWindowSettings()


@pytest.mark.parametrize(("name", "suffix"), [
    ("_Port", "p_port"),
    ("Port _West", "port.p_west"),
    ("01 Harbor", "p01.harbor"),
])
def test_generated_application_id_is_valid_for_each_project_name_segment(name, suffix):
    settings = ProjectSettings.for_project(name)
    stored = ProjectSettings.from_dict(settings.to_dict())
    assert stored.application.application_id == f"org.termin.builds.{suffix}"
    assert stored.application.label == name


def test_project_application_identity_defaults_and_round_trips() -> None:
    first = ProjectSettings.from_dict({}, project_name="First Game")
    second = ProjectSettings.from_dict({}, project_name="Second Game")

    assert first.application == ProjectApplicationIdentity(
        application_id="org.termin.builds.first.game",
        label="First Game",
        version_code=1,
        version_name="0.1.0",
    )
    assert first.application.application_id != second.application.application_id

    custom = ProjectSettings.from_dict(
        {
            "application": {
                "id": "com.example.product",
                "label": "Example Product",
                "version_code": 42,
                "version_name": "2.3.1-beta",
            }
        },
        project_name="Ignored Default",
    )
    assert ProjectSettings.from_dict(
        custom.to_dict(),
        project_name="Ignored Default",
    ).application == custom.application


def test_project_world_controller_absence_and_selection_round_trip() -> None:
    absent = ProjectSettings.from_dict({})
    explicit_null = ProjectSettings.from_dict({"world_controller": None})

    assert absent.world_controller is None
    assert explicit_null.world_controller is None
    assert absent.to_dict()["world_controller"] is None

    selected = ProjectSettings.from_dict(
        {
            "world_controller": {
                "module": " avalon.game ",
                "type": " avalon.GameDirector ",
            }
        }
    )
    assert selected.world_controller == ProjectWorldControllerSelection(
        module="avalon.game",
        type_name="avalon.GameDirector",
    )
    assert ProjectSettings.from_dict(selected.to_dict()).world_controller == (
        selected.world_controller
    )


@pytest.mark.parametrize(
    ("value", "message"),
    [
        (False, "world_controller must be null or an object"),
        ({}, "missing required field"),
        ({"module": "game"}, "missing required field"),
        ({"type": "Director"}, "missing required field"),
        (
            {"module": "game", "type": "Director", "config": {}},
            "unexpected field",
        ),
        ({"module": 7, "type": "Director"}, "world_controller.module"),
        ({"module": "game", "type": None}, "world_controller.type"),
        ({"module": " ", "type": "Director"}, "world_controller.module"),
        ({"module": "game", "type": ""}, "world_controller.type"),
    ],
)
def test_project_world_controller_rejects_malformed_explicit_selection(
    value: object,
    message: str,
) -> None:
    with pytest.raises(ValueError, match=message):
        ProjectSettings.from_dict({"world_controller": value})


def test_project_world_controller_factory_requires_exact_selected_owner() -> None:
    from termin.engine import (
        EngineCore,
        WorldController,
        publish_world_controllers,
        unregister_python_world_controller_owner,
    )

    owner = "project-world-controller-selection-test"

    class ProjectSelectionDirector(WorldController):
        def start(self, _context) -> None:
            pass

        def stop(self, _context) -> None:
            pass

    publish_world_controllers([ProjectSelectionDirector], owner=owner)
    engine = EngineCore()
    try:
        with pytest.raises(RuntimeError, match="expected 'wrong-module'"):
            create_selected_world_controller(
                ProjectWorldControllerSelection(
                    module="wrong-module",
                    type_name="ProjectSelectionDirector",
                )
            )

        controller = create_selected_world_controller(
            ProjectWorldControllerSelection(
                module=owner,
                type_name="ProjectSelectionDirector",
            )
        )
        assert controller is not None
        assert engine.begin_session(controller)
        assert engine.end_session()
    finally:
        engine.shutdown()
        unregister_python_world_controller_owner(owner)


def test_project_settings_manager_sets_and_clears_world_controller(tmp_path) -> None:
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    selection = ProjectWorldControllerSelection(
        module="avalon.game",
        type_name="avalon.GameDirector",
    )

    manager.set_world_controller(selection)

    settings_path = tmp_path / "project_settings" / "project.json"
    assert json.loads(settings_path.read_text(encoding="utf-8"))["world_controller"] == {
        "module": "avalon.game",
        "type": "avalon.GameDirector",
    }
    reloaded = ProjectSettingsManager()
    reloaded.set_project_path(tmp_path)
    assert reloaded.settings.world_controller == selection

    reloaded.set_world_controller(None)
    assert json.loads(settings_path.read_text(encoding="utf-8"))["world_controller"] is None


def test_project_settings_manager_does_not_turn_malformed_selection_into_null(
    tmp_path,
) -> None:
    settings_path = tmp_path / "project_settings" / "project.json"
    settings_path.parent.mkdir(parents=True)
    settings_path.write_text(
        json.dumps(
            {
                "world_controller": {
                    "module": "avalon.game",
                }
            }
        ),
        encoding="utf-8",
    )

    manager = ProjectSettingsManager()
    with pytest.raises(WorldControllerSelectionError, match="missing required field"):
        manager.set_project_path(tmp_path)


def test_last_scene_is_stored_relative_to_project_root(tmp_path) -> None:
    project_root = tmp_path / "Game"
    scene = project_root / "Scenes" / "Main.scene"
    scene.parent.mkdir(parents=True)
    scene.write_text("{}", encoding="utf-8")
    manager = ProjectSettingsManager()
    manager.set_project_path(project_root)

    manager.set_last_scene(str(scene))

    state_path = project_root / "project_settings" / ".editor_state.json"
    assert json.loads(state_path.read_text(encoding="utf-8"))["last_scene"] == (
        "Scenes/Main.scene"
    )
    assert manager.get_last_scene() == str(scene.resolve())


def test_legacy_absolute_last_scene_migrates_to_current_checkout(tmp_path) -> None:
    old_root = tmp_path / "old-checkout" / "Game"
    old_scene = old_root / "Scenes" / "Main.scene"
    old_scene.parent.mkdir(parents=True)
    old_scene.write_text("{}", encoding="utf-8")

    project_root = tmp_path / "new-checkout" / "Game"
    current_scene = project_root / "Scenes" / "Main.scene"
    current_scene.parent.mkdir(parents=True)
    current_scene.write_text("{}", encoding="utf-8")
    state_path = project_root / "project_settings" / ".editor_state.json"
    state_path.parent.mkdir(parents=True)
    state_path.write_text(
        json.dumps({"last_scene": str(old_scene)}),
        encoding="utf-8",
    )
    manager = ProjectSettingsManager()
    manager.set_project_path(project_root)

    assert manager.get_last_scene() == str(current_scene.resolve())
    assert json.loads(state_path.read_text(encoding="utf-8"))["last_scene"] == (
        "Scenes/Main.scene"
    )


def test_last_scene_outside_project_is_not_persisted(tmp_path) -> None:
    project_root = tmp_path / "Game"
    project_root.mkdir()
    outside_scene = tmp_path / "Outside.scene"
    outside_scene.write_text("{}", encoding="utf-8")
    manager = ProjectSettingsManager()
    manager.set_project_path(project_root)

    manager.set_last_scene(str(outside_scene))

    assert not (project_root / "project_settings" / ".editor_state.json").exists()


@pytest.mark.parametrize(
    ("field", "value", "message"),
    [
        ("id", "one-segment", "application.id"),
        ("id", "com.example.bad-id", "application.id"),
        ("label", " ", "application.label"),
        ("version_code", 0, "application.version_code"),
        ("version_code", True, "application.version_code"),
        ("version_name", "", "application.version_name"),
    ],
)
def test_project_application_identity_rejects_invalid_values(
    field: str,
    value: object,
    message: str,
) -> None:
    data = {
        "id": "com.example.product",
        "label": "Product",
        "version_code": 1,
        "version_name": "1.0",
    }
    data[field] = value

    with pytest.raises(ValueError, match=message):
        ProjectSettings.from_dict({"application": data}, project_name="Product")


def test_entity_classification_requires_exact_unique_trimmed_names() -> None:
    names = [""] * 64
    names[2] = "  Gameplay  "
    settings = ProjectSettings.from_dict({"layer_names": names})
    assert settings.layer_names[2] == "Gameplay"

    duplicate = [""] * 64
    duplicate[1] = duplicate[5] = "Gameplay"
    with pytest.raises(ProjectClassificationMigrationError, match="duplicate"):
        ProjectSettings.from_dict({"layer_names": duplicate})
    with pytest.raises(ProjectClassificationMigrationError, match="exactly 64"):
        ProjectSettings.from_dict({"flag_names": [""] * 63})


def test_project_settings_migrates_wrapped_scene_classification(tmp_path) -> None:
    scene_path = tmp_path / "Scenes" / "Main.scene"
    scene_path.parent.mkdir()
    scene_path.write_text(
        json.dumps(
            {
                "version": "1.0",
                "scene": {
                    "entities": [],
                    "layer_names": {"3": " Gameplay "},
                    "flag_names": {"7": "Selected"},
                },
                "editor": {"expanded": []},
            }
        ),
        encoding="utf-8",
    )

    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)

    assert manager.settings.layer_names[3] == "Gameplay"
    assert manager.settings.flag_names[7] == "Selected"
    migrated = json.loads(scene_path.read_text(encoding="utf-8"))
    assert "layer_names" not in migrated["scene"]
    assert "flag_names" not in migrated["scene"]
    persisted = json.loads(
        (tmp_path / "project_settings" / "project.json").read_text(encoding="utf-8")
    )
    assert persisted["layer_names"][3] == "Gameplay"


def test_project_settings_rejects_malformed_classification_without_rewrite(tmp_path) -> None:
    settings_path = tmp_path / "project_settings" / "project.json"
    settings_path.parent.mkdir()
    original = {"layer_names": [""] * 63}
    settings_path.write_text(json.dumps(original), encoding="utf-8")

    with pytest.raises(ProjectClassificationMigrationError, match="exactly 64"):
        ProjectSettingsManager().set_project_path(tmp_path)

    assert json.loads(settings_path.read_text(encoding="utf-8")) == original


def test_project_settings_rejects_conflicting_scenes_without_partial_writes(tmp_path) -> None:
    first = tmp_path / "First.scene"
    second = tmp_path / "Second.scene"
    first.write_text(
        json.dumps({"scene": {"layer_names": {"2": "World"}, "flag_names": {}}}),
        encoding="utf-8",
    )
    second.write_text(
        json.dumps({"scene": {"layer_names": {"2": "UI"}, "flag_names": {}}}),
        encoding="utf-8",
    )
    before_first = first.read_text(encoding="utf-8")
    before_second = second.read_text(encoding="utf-8")

    with pytest.raises(ProjectClassificationMigrationError, match="conflicting layer"):
        ProjectSettingsManager().set_project_path(tmp_path)

    assert first.read_text(encoding="utf-8") == before_first
    assert second.read_text(encoding="utf-8") == before_second
    assert not (tmp_path / "project_settings" / "project.json").exists()


@pytest.mark.parametrize("field", ["layer_names", "flag_names"])
def test_classification_migration_validates_names_across_scenes_before_writing(tmp_path, field):
    first = tmp_path / "First.scene"
    second = tmp_path / "Second.scene"
    first.write_text(json.dumps({field: {"2": "Sea"}}), encoding="utf-8")
    second.write_text(json.dumps({"scene": {field: {"3": " Sea "}}}), encoding="utf-8")
    before = [path.read_bytes() for path in (first, second)]

    with pytest.raises(ProjectClassificationMigrationError, match="duplicate"):
        ProjectSettingsManager().set_project_path(tmp_path)

    assert [path.read_bytes() for path in (first, second)] == before
    assert not (tmp_path / "project_settings" / "project.json").exists()


def test_classification_migration_rejects_bad_legacy_lists_with_existing_settings(tmp_path):
    settings = tmp_path / "project_settings" / "project.json"
    settings.parent.mkdir()
    settings.write_text('{"build_output_dir":"public"}', encoding="utf-8")
    old_scene = tmp_path / "Old.scene"
    old_scene.write_text('{"flag_names":["Only One"]}', encoding="utf-8")

    with pytest.raises(ProjectClassificationMigrationError, match="exactly 64"):
        ProjectSettingsManager().set_project_path(tmp_path)

    assert old_scene.read_text(encoding="utf-8") == '{"flag_names":["Only One"]}'
    assert settings.read_text(encoding="utf-8") == '{"build_output_dir":"public"}'


def test_classification_migration_skips_private_and_generated_trees(tmp_path):
    settings = tmp_path / "project_settings" / "project.json"
    settings.parent.mkdir()
    settings.write_text('{"build_output_dir":"public","ignored_resource_paths":["skip"]}', encoding="utf-8")
    for folder in (".termin", ".venv", "public", "skip"):
        directory = tmp_path / folder
        directory.mkdir()
        (directory / "Old.scene").write_text('{"layer_names":{"5":"Hidden"}}', encoding="utf-8")
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    assert not any(manager.settings.layer_names)
    for path in tmp_path.glob("*/Old.scene"):
        assert "layer_names" in json.loads(path.read_text(encoding="utf-8"))


@pytest.mark.parametrize("blocked", ["project.json", "First.scene", "Second.scene"])
def test_interrupted_classification_migration_keeps_all_names_and_can_resume(tmp_path, monkeypatch, blocked):
    settings = tmp_path / "project_settings" / "project.json"
    settings.parent.mkdir()
    settings.write_text('{"build_output_dir":"public","custom":{"keep":true}}', encoding="utf-8")
    first = tmp_path / "First.scene"
    second = tmp_path / "Second.scene"
    first.write_text('{"layer_names":{"2":"Sea"}}', encoding="utf-8")
    second.write_text('{"scene":{"flag_names":{"4":"Deck"}}}', encoding="utf-8")
    replace = os.replace

    def interrupt(source, destination):
        if destination.name == blocked:
            raise OSError("test interruption")
        replace(source, destination)

    with monkeypatch.context() as patch:
        patch.setattr(os, "replace", interrupt)
        with pytest.raises(ProjectClassificationMigrationError, match="test interruption"):
            ProjectSettingsManager().set_project_path(tmp_path)

    assert not list(tmp_path.rglob("*.classification-migration.tmp"))
    persisted = json.loads(settings.read_text(encoding="utf-8"))
    assert persisted["custom"] == {"keep": True}
    if blocked == "project.json":
        assert json.loads(first.read_text(encoding="utf-8"))["layer_names"]["2"] == "Sea"
        assert json.loads(second.read_text(encoding="utf-8"))["scene"]["flag_names"]["4"] == "Deck"
    else:
        assert persisted["layer_names"][2] == "Sea"
        assert persisted["flag_names"][4] == "Deck"

    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    assert manager.settings.layer_names[2] == "Sea"
    assert manager.settings.flag_names[4] == "Deck"
    assert manager.settings.build_output_dir == "public"
    assert "layer_names" not in json.loads(first.read_text(encoding="utf-8"))
    assert "flag_names" not in json.loads(second.read_text(encoding="utf-8"))["scene"]


def test_classification_migration_aborts_before_publication_on_staging_failure(tmp_path, monkeypatch):
    first = tmp_path / "First.scene"
    first.write_text('{"layer_names":{"2":"Sea"}}', encoding="utf-8")
    before = first.read_bytes()
    writes = 0

    def fail_second_sync(fd):
        nonlocal writes
        writes += 1
        if writes == 2:
            raise OSError("test staging failure")

    monkeypatch.setattr(os, "fsync", fail_second_sync)
    with pytest.raises(ProjectClassificationMigrationError, match="test staging failure"):
        ProjectSettingsManager().set_project_path(tmp_path)
    assert first.read_bytes() == before
    assert not (tmp_path / "project_settings" / "project.json").exists()
    assert not list(tmp_path.rglob("*.classification-migration.tmp"))
