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
    layout = Mock(return_value=("roof",))
    state = SimpleNamespace(has_sky_visibility=True, has_indirect_lighting=False, has_directional_lighting=False)
    settings = Mock(return_value=None)
    monkeypatch.setattr(model, "time", SimpleNamespace(monotonic=now))
    monkeypatch.setattr(model, "subprocess", SimpleNamespace(Popen=spawn, DEVNULL=-3))
    monkeypatch.setattr(model, "resolve_sdk_tool", lambda *_: tmp_path / "termin_python")
    monkeypatch.setattr(model, "apply_baked_lighting", apply)
    monkeypatch.setattr(model, "static_layout", layout)
    monkeypatch.setattr(model, "scene_render_state", lambda _: state)
    monkeypatch.setattr(model, "baked_settings", settings)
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
        process=process, apply=apply, layout=layout, finish=finish, state=state, settings=settings,
    )
    controller.close()


@pytest.mark.parametrize(("extra_settings", "expected_bounces"), [({}, 0), ({"bounces": 2}, 2)])
def test_native_lighting_bake_uses_saved_scene_and_cli_settings(session, monkeypatch, extra_settings, expected_bounces):
    scene_menu = next(spec for spec in build_editor_menu_inventory() if spec.name == "Scene")
    assert "Bake Lighting..." in [item.label for item in scene_menu.items if item]
    session.state.has_indirect_lighting = session.state.has_directional_lighting = bool(expected_bounces)
    summary = Mock(return_value={
        "settings": {"quality": "final", "spacing": 0.5, **extra_settings},
        "grid": {"spacing": 0.5, "size": [12, 15, 8], "probes": 1440},
        "lights": {"mixed": 1 if expected_bounces else 0, "baked": 1 if expected_bounces else 0},
        "representation": "sh1" if expected_bounces else "sky",
    })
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
            "--bounces", str(expected_bounces), "--check",
        ]
        assert dialog.show()
        assert not dialog.spacing.widget.enabled
        assert not dialog.bounces.widget.enabled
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
        dialog.bounces.value = 4
        assert dialog.dialog.activate("bake")
        assert "--check" not in session.spawn.call_args.args[0]
        assert session.spawn.call_args.args[0][-2:] == ["--bounces", "4"]
        session.finish()
        session.apply.assert_called_once_with(session.target.scene, session.target.path, diagnostics={})
        assert dialog.show()
        assert dialog.dialog.activate("rebuild")
        assert "--check" not in session.spawn.call_args.args[0]
        assert session.spawn.call_args.args[0][-3:] == ["--bounces", "4", "--force"]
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


def test_bake_does_not_claim_success_for_unsaved_edits(session):
    def stale(scene, path, *, diagnostics):
        diagnostics.update(changed_entities=[{"name": "Roof", "change": "modified"}],
                           affected_bounds={"min": [1, 0, 0], "max": [3, 5, 6]})
        return False

    session.apply.side_effect = stale
    assert session.controller.start()
    session.finish("current")
    assert "Save your changes" in session.controller.message
    text = ui._report(session.controller.message, session.controller.result, session.controller.live_changes)
    assert "Roof (modified)" in text and "[3, 5, 6]" in text


def test_revalidate_on_static_edit_undo_and_save_as(session, tmp_path):
    controller = session.controller
    model.lighting_path(session.target.path).touch()
    controller.scene_changed()
    assert controller.next_deadline is None
    session.layout.assert_called_with(session.target.scene, include_materials=False)
    controller.resource_changed("material")
    assert controller.next_deadline is None

    def edit():
        controller.scene_changed()
        session.now.return_value = controller.next_deadline
        controller.poll()
        assert controller.next_deadline is None

    edit()
    session.apply.assert_not_called()  # No change to the selected geometry.
    session.layout.return_value = ("moved roof",)
    session.apply.return_value = False
    edit()
    assert "Static geometry changed" in controller.message
    session.layout.return_value = ("roof",)
    session.apply.return_value = True
    edit()
    assert "Restored" in controller.message
    session.layout.side_effect = ValueError("Missing MeshComponent")
    session.apply.return_value = False
    edit()
    assert "Static geometry changed" in controller.message
    session.layout.side_effect = None
    session.apply.return_value = True
    edit()
    assert "Restored" in controller.message
    new_path = tmp_path / "Copy.scene"
    session.selected.return_value = model.BakeTarget(session.target.scene, new_path)
    controller.scene_changed()
    session.apply.assert_called_with(session.target.scene, new_path, diagnostics={})


def test_surface_bake_tracks_material_and_sky_changes_until_undo(session):
    controller = session.controller
    model.lighting_path(session.target.path).touch()
    session.state.has_indirect_lighting = True
    controller.scene_changed()
    assert controller.active_representation == "rgb"
    session.layout.assert_called_with(session.target.scene, include_materials=True)

    def invalidate(scene, path, *, diagnostics):
        session.state.has_sky_visibility = False
        session.state.has_indirect_lighting = False
        diagnostics.update(sky_changed=True)
        return False

    session.apply.side_effect = invalidate
    session.layout.return_value = ("changed sky",)
    controller.scene_changed()
    session.now.return_value = controller.next_deadline
    controller.poll()
    assert "Sky lighting changed" in controller.message
    assert "Sky lighting changed" in ui._report("", None, controller.live_changes)

    # The field has been removed. Revalidate the same inputs until the
    # scene matches again, with no extra reads of the sidecar for its mode.
    session.apply.side_effect = None
    session.layout.return_value = ("roof",)
    for kind in ("material", "shader", "texture"):
        controller.resource_changed(kind)
        assert controller.next_deadline is not None
    session.now.return_value = controller.next_deadline
    controller.poll()
    session.layout.assert_called_with(session.target.scene, include_materials=True)
    assert "Restored" in controller.message
    session.settings.assert_not_called()


def test_directional_bake_tracks_changed_lights_and_clears_diagnostics_on_undo(session):
    controller = session.controller
    model.lighting_path(session.target.path).touch()
    session.state.has_indirect_lighting = session.state.has_directional_lighting = True
    controller.scene_changed()
    assert controller.active_representation == "sh1"
    controller.result = {"changed_lights": [{"name": "Old", "change": "removed"}]}

    def apply(scene, path, *, diagnostics):
        valid = session.layout.return_value == ("roof",)
        if not valid:
            diagnostics.update(changed_lights=[
                {"name": "Lamp", "change": "removed"}, {"name": "Sun", "change": "modified"},
                {"name": "Lamp 2", "change": "added"},
            ])
        session.state.has_sky_visibility = valid
        session.state.has_indirect_lighting = session.state.has_directional_lighting = valid
        return valid

    def edit(layout):
        session.layout.return_value = layout
        controller.scene_changed()
        session.now.return_value = controller.next_deadline
        controller.poll()
        session.layout.assert_called_with(session.target.scene, include_materials=True)
        return ui._report(controller.message, controller.result, controller.live_changes)

    session.apply.side_effect = apply
    text = edit(("roof", "changed lights"))
    assert controller.active_representation is None
    assert "Mixed or baked lights changed" in text
    assert "Lamp (removed)" in text and "Sun (modified)" in text and "Lamp 2 (added)" in text
    assert "Old" not in text
    text = edit(("roof",))
    assert controller.active_representation == "sh1"
    assert "Restored" in text and "Lamp" not in text and "Old" not in text
    session.settings.assert_not_called()


def test_fresh_surface_bake_reports_material_changes_without_reopening(session):
    controller = session.controller
    assert controller.start(bounces=1)
    model.lighting_path(session.target.path).touch()
    session.finish(settings={"bounces": 1})
    session.layout.assert_called_with(session.target.scene, include_materials=True)

    def stale(scene, path, *, diagnostics):
        diagnostics.update(changed_entities=[{"name": "Roof", "change": "modified", "reason": "surface"}])
        return False

    session.layout.return_value = ("blue roof",)
    session.apply.side_effect = stale
    controller.resource_changed("material")
    session.now.return_value = controller.next_deadline
    controller.poll()
    assert "Static surfaces changed" in controller.message
    assert "Roof (surface changed)" in ui._report(controller.message, controller.result, controller.live_changes)


def test_stale_surface_bake_reads_saved_mode_once_on_open(session):
    controller = session.controller
    model.lighting_path(session.target.path).touch()
    session.state.has_sky_visibility = False
    session.settings.return_value = {"bounces": 2}
    controller.scene_changed()
    controller.resource_changed("texture")
    session.now.return_value = controller.next_deadline
    controller.poll()
    session.layout.assert_called_with(session.target.scene, include_materials=True)
    session.settings.assert_called_once_with(session.target.path)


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
    session.apply.assert_called_once_with(session.target.scene, session.target.path, diagnostics={})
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
