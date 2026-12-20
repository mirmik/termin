import json
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.editor_core import lighting_bake_controller as model
from termin.editor_core.file_processors.lighting_processor import LightingFileProcessor
from termin.editor_core.menu_bar_model import build_editor_menu_inventory
from termin.editor_native import lighting_bake_dialog as ui
from termin.editor_native.ui_host import resolve_native_ui_font
from termin.gui_native import (
    DrawListRenderer, PresentationMetrics, Rect, Size, tc_ui_document_create, tc_ui_document_destroy,
)


@pytest.fixture
def session(tmp_path, monkeypatch):
    scene_path = tmp_path / "Test level.scene"
    scene_path.touch()
    project = tmp_path / "Test project.terminproj"
    target = model.BakeTarget(object(), scene_path)
    selected = Mock(return_value=target)
    now = Mock(return_value=10.0)
    process = Mock()
    process.poll.return_value = None
    spawn = Mock(return_value=process)
    apply = Mock(return_value=True)
    state = SimpleNamespace(
        has_sky_visibility=True, has_indirect_lighting=False, has_directional_lighting=False, has_lightmaps=False,
    )
    monkeypatch.setattr(model, "time", SimpleNamespace(monotonic=now))
    monkeypatch.setattr(model, "subprocess", SimpleNamespace(Popen=spawn, DEVNULL=-3))
    monkeypatch.setattr(model, "resolve_sdk_tool", lambda *_: tmp_path / "termin_python")
    monkeypatch.setattr(model, "apply_baked_lighting", apply)
    monkeypatch.setattr(model, "scene_render_state", lambda _: state)
    controller = model.LightingBakeController(project, selected, Mock())

    def finish(status="baked", *, code=0, **extra):
        response = dict(ok=code == 0, status=status, file=str(scene_path), diagnostics=[])
        response.update(extra)
        spawn.call_args.kwargs["stdout"].write(json.dumps(response).encode())
        process.poll.return_value = code
        now.return_value = controller.next_deadline
        controller.poll()
        assert not controller.running
        assert controller.result == response
        return response

    yield SimpleNamespace(
        controller=controller, target=target, selected=selected, now=now, spawn=spawn,
        process=process, apply=apply, finish=finish, state=state,
    )
    controller.close()


def test_lighting_report_shows_local_density_and_shared_texture_budget():
    saved = {
        "volumes": [{"name": "Depot", "grid": {"spacing": 0.25, "size": [12, 10, 4], "probes": 480},
                     "blend_distance": 0.5}],
        "probe_atlas": {"size": [200, 80], "probes": 2480},
        "lightmap": {"overrides": [{"density": 0}, {"density": 16}]},
        "storage": {"cpu_array_bytes": 4 * 2**20, "gpu_texture_bytes": 3 * 2**20},
    }
    report = ui._report("Saved", None, saved)
    assert "Depot   480 probes" in report and "0.25 m, 0.5 m fade" in report
    assert "2,480 probes total" in report and "200 × 80" in report
    assert "4.0 MiB CPU, 3.0 MiB GPU" in report
    assert "2 meshes (1 using probes only)" in report


@pytest.mark.parametrize(("extra_settings", "expected_bounces"), [
    ({}, 0), ({"bounces": 2}, 2), ({"bounces": 3, "lightmap_density": 8.5}, 3),
])
def test_native_lighting_bake_uses_saved_scene_and_cli_settings(session, monkeypatch, extra_settings, expected_bounces):
    scene_menu = next(spec for spec in build_editor_menu_inventory() if spec.name == "Scene")
    assert "Bake Lighting..." in [item.label for item in scene_menu.items if item]
    session.state.has_indirect_lighting = session.state.has_directional_lighting = bool(expected_bounces)
    density = extra_settings.get("lightmap_density", 0.0)
    session.state.has_lightmaps = bool(density)
    summary = Mock(return_value={
        "settings": {"quality": "final", "spacing": 0.5, **extra_settings},
        "grid": {"spacing": 0.5, "size": [12, 15, 8], "probes": 1440},
        "lights": {"mixed": 1 if expected_bounces else 0, "baked": 1 if expected_bounces else 0},
        "representation": "sh1" if expected_bounces else "sky",
    })
    if density:
        summary.return_value["lightmap"] = {
            "size": [256, 512], "density": density, "instances": 17, "sections": 20, "charts": 80, "texels": 9000,
            "sampling": {
                "recovered_texels": 4, "guarded_texels": 12, "center_only_texels": 3,
                "recoveries": [{"name": "Floor", "section": 1, "triangle": 9, "texels": 4,
                                "position": [1.22398, 3.5, 0.0]}],
            },
        }
    monkeypatch.setattr(ui, "baked_summary", summary)
    controller = session.controller
    document = tc_ui_document_create()
    document.presentation_metrics = PresentationMetrics.identity(Size(900, 600))
    renderer = DrawListRenderer()
    assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
    renderer.bind_text_measurer(document)
    dialog = ui.NativeLightingBakeDialog(
        document, controller, viewport=lambda: Rect(0, 0, 900, 600), request_render=Mock(),
    )
    try:
        assert dialog.show()
        assert dialog.quality.selected_index == 1
        assert dialog.spacing.value == 0.5
        assert dialog.bounces.value == expected_bounces
        assert dialog.lightmap_density.value == density
        if density:
            assert dialog.lightmaps.text.startswith("Active   Lightmap 256 × 512 at 8.5 texels/m")
            assert "17 instances, 9,000 texels" in dialog.lightmaps.text
            assert "4 recovered, 12 guarded, 3 center only" in dialog.report.text
            assert "Floor" in dialog.report.text and "[1.224, 3.5, 0.0]" in dialog.report.text
        else:
            assert dialog.lightmaps.text == "No saved lightmaps."
        assert "1,440 probes (12 × 15 × 8) at 0.5 m" in dialog.probes.text
        assert dialog.probes.text.startswith("Active   Directional SH1" if expected_bounces else "Active   Sky visibility")
        assert ("1 mixed, 1 baked" if expected_bounces else "0 mixed, 0 baked") in dialog.lights.text
        assert dialog.dialog.activate("check")
        assert controller.running
        assert not controller.start()
        assert session.spawn.call_count == 1
        args = session.spawn.call_args.args[0]
        assert args[1:] == [
            "-I", "-B", "-m", "termin.player.bake_lighting", str(session.target.path),
            "--project", str(controller.project_file), "--quality", "final", "--spacing", "0.5",
            "--bounces", str(expected_bounces), "--lightmap-density", str(density), "--check",
        ]
        assert dialog.show()
        assert not dialog.spacing.widget.enabled
        assert not dialog.bounces.widget.enabled
        assert not dialog.lightmap_density.widget.enabled
        session.finish("stale", code=1, changed_entities=[{"name": "Roof", "change": "modified"}],
                       changed_lights=[{"name": "Lamp", "change": "removed"}],
                       affected_bounds={"min": [1, 0, 2], "max": [4, 5, 6]})
        assert dialog.spacing.widget.enabled
        assert "Roof (modified)" in dialog.report.text
        assert "Lamp (removed)" in dialog.report.text
        assert "[4, 5, 6]" in dialog.report.text
        summary.assert_called_once_with(session.target.path)
        session.apply.assert_not_called()
        assert dialog.bounces.widget.enabled
        assert dialog.lightmap_density.widget.enabled
        dialog.lightmap_density.value = 6.5
        assert dialog.bounces.value == (expected_bounces or 2)
        dialog.bounces.value = 0
        assert dialog.lightmap_density.value == 0
        dialog.lightmap_density.value = 8.25
        assert dialog.bounces.value == 2
        dialog.bounces.value = 4
        assert dialog.dialog.activate("bake")
        assert "--check" not in session.spawn.call_args.args[0]
        assert session.spawn.call_args.args[0][-4:] == ["--bounces", "4", "--lightmap-density", "8.25"]
        session.finish()
        session.apply.assert_called_once_with(session.target.scene, session.target.path)
        session.state.has_lightmaps = False
        assert dialog.show()
        if density:
            assert dialog.lightmaps.text.startswith("Inactive   Lightmap")
        dialog.lightmap_density.value = 0
        assert dialog.dialog.activate("rebuild")
        assert "--check" not in session.spawn.call_args.args[0]
        assert session.spawn.call_args.args[0][-5:] == ["--bounces", "4", "--lightmap-density", "0.0", "--force"]
        session.finish()
    finally:
        dialog.close()
        tc_ui_document_destroy(document)


def test_bake_refuses_unsaved_scene_and_checks_target_on_completion(session):
    controller = session.controller
    session.selected.return_value = None
    assert not controller.start()
    assert "save" in controller.message
    session.spawn.assert_not_called()
    session.selected.return_value = session.target
    assert controller.start()
    assert "--quality" not in session.spawn.call_args.args[0]
    assert "--spacing" not in session.spawn.call_args.args[0]
    assert "--bounces" not in session.spawn.call_args.args[0]
    assert "--lightmap-density" not in session.spawn.call_args.args[0]
    session.now.return_value = controller.next_deadline
    controller.poll()
    assert controller.running
    assert controller.next_deadline > session.now.return_value
    # Even reopening the same file creates a different native scene.
    session.selected.return_value = model.BakeTarget(object(), session.target.path)
    session.finish()
    session.apply.assert_not_called()
    assert "active scene changed" in controller.message
    assert controller.next_deadline is None


def test_check_cannot_force_a_rebuild(session):
    assert not session.controller.start(check=True, force=True)
    assert "either Check or Rebuild" in session.controller.message
    session.spawn.assert_not_called()


@pytest.mark.parametrize("bounces", [-1, 5, 1.5, True])
def test_bake_refuses_invalid_bounce_count_before_starting_process(session, bounces):
    assert not session.controller.start(bounces=bounces)
    assert "0 to 4" in session.controller.message
    session.spawn.assert_not_called()


@pytest.mark.parametrize("density", [-1, float("inf"), float("nan"), True, "8"])
def test_invalid_lightmap_density_is_rejected_before_launch(session, density):
    assert not session.controller.start(lightmap_density=density)
    assert "Lightmap density" in session.controller.message
    session.spawn.assert_not_called()


def test_lightmaps_require_bounces_and_allow_the_cli_to_select_them(session):
    assert not session.controller.start(bounces=0, lightmap_density=6)
    assert "Lightmaps require 1–4 bounces" in session.controller.message
    session.spawn.assert_not_called()
    assert session.controller.start(lightmap_density=6)
    args = session.spawn.call_args.args[0]
    assert "--bounces" not in args
    assert args[-2:] == ["--lightmap-density", "6"]
    session.finish()


def test_report_distinguishes_proposed_lightmap_from_saved_atlas():
    planned = {"size": [256, 128], "density": 8, "instances": 2, "sections": 4, "charts": 24, "texels": 4100}
    estimate = {"lightmap": {**planned, "texels": None}}
    text = ui._report("No saved lighting", estimate)
    assert "Estimated lightmap 256 × 128 at 8 texels/m" in text
    assert "None" not in text
    result = {"lightmap": planned}
    text = ui._report("Check", result, {"lightmap": {**planned, "density": 6}})
    assert "Lightmap 256 × 128 at 8 texels/m" in text
    assert "2 instances, 4,100 texels" in text
    assert ui._report("Current", result, result) == "Current"


@pytest.mark.parametrize(("status", "code"), [("current", 0), ("stale", 1), ("missing", 1)])
def test_check_reports_saved_inputs_without_reapplying_lighting(session, status, code):
    controller = session.controller
    session.state.has_indirect_lighting = session.state.has_directional_lighting = True
    session.state.has_lightmaps = True
    controller.scene_changed()
    assert controller.start(check=True)
    details = {}
    if status == "stale":
        details = dict(
            changed_entities=[{"name": "Roof", "change": "modified", "reason": "surface"}],
            changed_lights=[{"name": "Sun", "change": "removed"}],
            sky_changed=True,
            diagnostics=[{"message": "Inputs changed."}],
        )
    session.finish(status, code=code, **details)
    assert status in controller.message
    if status == "stale":
        text = ui._report(controller.message, controller.result)
        assert "Roof (surface changed)" in text and "Sun (removed)" in text
        assert "Sky lighting changed." in text and text.count("Inputs changed.") == 1
    assert controller.active_representation == "sh1" and controller.active_lightmaps
    assert controller.next_deadline is None
    session.apply.assert_not_called()


def test_same_document_does_not_schedule_checks_and_save_as_selects_new_sidecar(session, tmp_path):
    controller = session.controller
    model.lighting_path(session.target.path).touch()
    controller.scene_changed()
    session.state.has_indirect_lighting = True
    controller.scene_changed()
    assert controller.next_deadline is None
    controller.poll()
    assert controller.active_representation == "rgb"
    session.apply.assert_not_called()
    session.spawn.assert_not_called()
    new_path = tmp_path / "Copy.scene"
    session.selected.return_value = model.BakeTarget(session.target.scene, new_path)
    controller.scene_changed()
    controller.scene_changed()
    session.apply.assert_called_once_with(session.target.scene, new_path)
    assert controller.next_deadline is None


def test_check_does_not_swallow_external_artifact_update(session):
    controller = session.controller
    controller.scene_changed()
    assert controller.start(check=True)
    artifact = model.lighting_path(session.target.path)
    artifact.touch()
    controller.artifact_changed(str(artifact))
    session.finish("current")
    session.apply.assert_called_once_with(session.target.scene, session.target.path)


@pytest.mark.parametrize("status", ["baked", "current"])
def test_bake_attaches_once_despite_watcher_notification(session, status):
    controller = session.controller
    controller.scene_changed()
    assert controller.start()
    artifact = model.lighting_path(session.target.path)
    artifact.touch()
    controller.artifact_changed(str(artifact))
    session.apply.assert_not_called()
    session.finish(status)
    controller.artifact_changed(str(artifact))
    session.apply.assert_called_once_with(session.target.scene, session.target.path)
    assert controller.next_deadline is None


def test_failed_attachment_reports_a_file_error(session):
    session.apply.return_value = False
    assert session.controller.start()
    session.finish()
    assert "Cannot load baked lighting" in session.controller.message


def test_agent_bake_in_another_process_reloads_only_the_matching_scene(session, tmp_path):
    controller = session.controller
    controller.scene_changed()
    processor = LightingFileProcessor(None, controller.artifact_changed)
    artifact = model.lighting_path(session.target.path)
    artifact.touch()
    processor.on_initial_file_added(str(artifact))
    processor.on_file_added(str(tmp_path / "Other.scene.lighting"))
    session.apply.assert_not_called()
    processor.on_file_added(str(artifact))
    processor.on_file_changed(str(artifact))  # Duplicate notification for the same file.
    session.apply.assert_called_once_with(session.target.scene, session.target.path)
    session.apply.return_value = False
    artifact.unlink()
    processor.on_file_removed(str(artifact))
    assert session.apply.call_count == 2
    assert "removed" in controller.message


def test_editor_shutdown_reaps_pending_bake(session):
    assert session.controller.start()
    session.controller.close()
    session.process.terminate.assert_called_once()
    session.process.wait.assert_called_once()
    assert session.spawn.call_args.kwargs["stdout"].closed
    assert session.controller.next_deadline is None


def test_failed_bake_without_json_is_reported(session):
    controller = session.controller
    assert controller.start()
    session.process.poll.return_value = 2
    session.now.return_value = controller.next_deadline
    controller.poll()
    assert "exit 2" in controller.message
    assert not controller.running
    session.apply.assert_not_called()
