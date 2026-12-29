from dataclasses import replace
from functools import partial
from unittest.mock import ANY, Mock

import pytest

import termin.project_build as project_build
from termin.editor_core import project_build_controller as controller_module
from termin.editor_core.build_profiles_model import BuildProfileAction as Action
from termin.editor_core.project_build_controller import ProjectBuildController
from termin.project_build import ToolchainContext


@pytest.fixture
def profiles(build_templates):
    return {template.template_id: template.profile for template in build_templates}


@pytest.fixture
def tools(tmp_path, monkeypatch):
    # Inspect the test project's settings without inheriting SDK or ADB from the host.
    inspect = partial(
        project_build.inspect_profile_capabilities,
        environ={}, installation_defaults=ToolchainContext(), load_user_settings=False,
    )
    monkeypatch.setattr(controller_module, "inspect_profile_capabilities", inspect)
    return ToolchainContext(sdk_root=tmp_path / "sdk", gradle=tmp_path / "gradle", adb=tmp_path / "adb")


@pytest.fixture
def build(monkeypatch):
    build = Mock()
    monkeypatch.setattr(project_build, "build_profile_result", build)
    return build


def test_dry_run_reports_build_diagnostics_without_saving_or_building(profiles, tools, build):
    profile = profiles["desktop"]
    output, save = [], Mock()
    controller = ProjectBuildController(save_scene=save, on_output=output.append, toolchain_settings=lambda: tools)
    diagnostics = controller.capability_diagnostics(Action.BUILD, profile)
    missing = next(item for item in diagnostics if item.code == "capability.sdk.missing")
    assert str(tools.sdk_root) in missing.message
    assert not controller.capability_diagnostics(Action.DRY_RUN, profile)

    controller.execute(Action.DRY_RUN, profile)
    save.assert_not_called()
    build.assert_not_called()
    assert "Target: desktop" in output
    assert f"Entry scene: {(profile.project_root / 'Scenes/Main.scene').as_posix()}" in output
    assert f"Capability: {missing.format()}" in output
    assert output[-1] == "Dry run complete; build execution skipped."


@pytest.mark.parametrize("action", [Action.BUILD, Action.RUN])
def test_desktop_waits_for_save_and_launches_only_on_run(action, profiles, tools, build, monkeypatch):
    profile = profiles["desktop"]
    launcher = profile.project_root / "dist" / "game"
    launcher.parent.mkdir()
    launcher.touch()
    build.return_value.dist_dir = launcher.parent
    build.return_value.runtime_result.launcher_path = launcher
    build.return_value.diagnostics = ()
    launch, save, output = Mock(), Mock(), []
    monkeypatch.setattr(controller_module.subprocess, "Popen", launch)
    controller = ProjectBuildController(save_scene=save, on_output=output.append, toolchain_settings=lambda: tools)

    controller.execute(action, profile)
    save.assert_called_once()
    build.assert_not_called()
    launch.assert_not_called()
    save.call_args.args[0](True)
    build.assert_called_once_with(profile, user_settings=tools, log_callback=ANY, use_editor_resources=True)
    build.call_args.kwargs["log_callback"]("streamed output")
    assert "streamed output" in output and f"Build complete: {launcher.parent}" in output
    if action == Action.RUN:
        launch.assert_called_once_with([str(launcher)], cwd=str(launcher.parent))
    else:
        launch.assert_not_called()


@pytest.mark.parametrize(("action", "error", "reason"), [
    (Action.BUILD, None, "Build aborted: the current scene was not saved"),
    (Action.RUN, None, "Run aborted: the current scene was not saved"),
    (Action.BUILD, RuntimeError("serialization failed"), "Build aborted: scene save failed: serialization failed"),
])
def test_unsaved_scene_prevents_build(action, error, reason, profiles, build):
    output = []
    save = Mock(side_effect=error or (lambda complete: complete(False)))
    controller = ProjectBuildController(save_scene=save, on_output=output.append)
    controller.execute(action, profiles["desktop"])
    build.assert_not_called()
    assert output[-1] == reason


@pytest.mark.parametrize(("target", "configuration", "filename", "wake"), [
    ("android", "debug", "Project-debug.apk", False),
    ("quest_openxr", "release", "Project-quest-openxr-release.apk", True),
])
def test_mobile_install_requires_profile_apk_but_launch_only_needs_adb(
    target, configuration, filename, wake, profiles, tools, build, monkeypatch,
):
    profile = replace(profiles[target], configuration=configuration)
    install, launch, save = Mock(), Mock(), Mock()
    monkeypatch.setattr(project_build, "install_android_apk", install)
    monkeypatch.setattr(project_build, "launch_android_app", launch)
    controller = ProjectBuildController(save_scene=save, toolchain_settings=lambda: tools)

    def missing(action):
        return {item.code for item in controller.capability_diagnostics(action, profile)}

    assert missing(Action.INSTALL) == {"capability.adb", "capability.apk"}
    assert missing(Action.LAUNCH) == {"capability.adb"}
    tools.adb.touch()
    assert not missing(Action.LAUNCH)
    settings = profile.project_root / "project_settings" / "project.json"
    settings.parent.mkdir(exist_ok=True)
    settings.write_text('{"application": {"id": "org.example.game"}}', encoding="utf-8")
    controller.execute(Action.LAUNCH, profile)
    context = project_build.compile_profile_build_request(profile, tools).context
    log = context.logs_dir / f"{target}-deploy.log"
    launch.assert_called_once_with("org.example.game", adb=tools.adb, log_path=log, log_callback=ANY, wake_device=wake)

    apk = context.dist_dir / "apk" / filename
    apk.parent.mkdir(parents=True)
    other_variant = "debug" if configuration == "release" else "release"
    apk.with_name(filename.replace(configuration, other_variant)).touch()
    assert missing(Action.INSTALL) == {"capability.apk"}
    apk.touch()
    assert not missing(Action.INSTALL)
    controller.execute(Action.INSTALL, profile)
    install.assert_called_once_with(apk, adb=tools.adb, log_path=log, log_callback=ANY)
    save.assert_not_called()
    build.assert_not_called()
