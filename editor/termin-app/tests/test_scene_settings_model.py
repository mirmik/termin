from unittest.mock import Mock

import pytest

from termin.editor_core.editor_state_io import EditorStateIO
from termin.editor_core.scene_settings_model import (
    SKYBOX_TYPES,
    EntityClassificationController,
    EntityClassificationSnapshot,
    ScenePropertiesController,
    ShadowSettingsController,
    ShadowSettingsSnapshot,
)
from termin.editor_core.undo_stack import UndoStack
from termin.geombase import SrgbColor
from termin.project.settings import ProjectSettingsManager
from termin.render import DebugGeometryTypeRegistration, scene_render_state
from termin.scene import TcScene


def test_entity_classification_requires_64_names_and_strips_whitespace(tmp_path):
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    controller = EntityClassificationController(manager)
    layers, flags = [""] * 64, [""] * 64
    layers[3], flags[7] = "  Gameplay ", " Selected "

    saved = controller.save(EntityClassificationSnapshot(tuple(layers), tuple(flags)))
    assert (saved.layers[3], saved.flags[7]) == ("Gameplay", "Selected")
    with pytest.raises(ValueError, match="64 names"):
        controller.save(EntityClassificationSnapshot(("short",), saved.flags))
    assert controller.load() == saved


def test_shadow_settings_validate_before_updating_scene_and_mirror(scene, request):
    mirror = TcScene.create("mirror")
    request.addfinalizer(mirror.destroy)
    changed = Mock()
    controller = ShadowSettingsController(scene, mirror_scenes=(scene, mirror), on_changed=changed)
    value = ShadowSettingsSnapshot(2, 1.25, 0.003)
    assert controller.apply(value) == value
    with pytest.raises(ValueError, match="shadow method"):
        controller.apply(ShadowSettingsSnapshot(3, 1.0, 0.0))

    for current in (controller.load(), ShadowSettingsController(mirror).load()):
        assert (current.method, current.softness, current.bias) == pytest.approx((2, 1.25, 0.003))
    changed.assert_called_once_with()


def test_scene_properties_undo_and_redo_restore_each_snapshot(scene):
    stack, changed = UndoStack(), Mock()
    controller = ScenePropertiesController(scene, push_undo_command=stack.push, on_changed=changed)
    initial = controller.load()
    next_type = next(item for item in SKYBOX_TYPES if item != initial.skybox_type)
    history = [
        initial,
        controller.set_ambient_intensity(0.625),
        controller.set_skybox_type(next_type),
        controller.set_background_color((0.1, 0.2, 0.3, 1.0)),
        controller.set_skybox_horizon_color((0.4, 0.3, 0.2, 1.0)),
        controller.set_skybox_top_exponent(2.0),
        controller.set_skybox_bottom_exponent(3.0),
        controller.set_fixed_update_frequency(200.0),
        controller.set_time_scale(0.4),
    ]
    updated = history[-1]
    assert updated.background_color == pytest.approx((0.1, 0.2, 0.3, 1.0))
    assert updated.skybox_horizon_color == pytest.approx((0.4, 0.3, 0.2))
    assert updated.skybox_type == next_type
    assert (updated.ambient_intensity, updated.skybox_top_exponent, updated.skybox_bottom_exponent) == (0.625, 2, 3)
    assert (updated.fixed_update_frequency, updated.time_scale) == pytest.approx((200.0, 0.4))
    assert (scene.fixed_timestep, scene.time_scale) == pytest.approx((0.005, 0.4))
    assert len(stack) == changed.call_count == len(history) - 1
    for snapshot in reversed(history[:-1]):
        stack.undo()
        assert controller.load() == snapshot
    for snapshot in history[1:]:
        stack.redo()
        assert controller.load() == snapshot


def test_invalid_scene_properties_leave_no_undo_or_notification(scene):
    stack, changed = UndoStack(), Mock()
    controller = ScenePropertiesController(scene, push_undo_command=stack.push, on_changed=changed)
    initial = controller.load()
    for setter, value in (
        (controller.set_ambient_intensity, 12.0),
        (controller.set_fixed_update_frequency, 0.0),
        (controller.set_time_scale, -0.1),
        (controller.set_skybox_top_exponent, 0.0),
        (controller.set_skybox_bottom_exponent, 9.0),
    ):
        with pytest.raises(ValueError):
            setter(value)
    assert controller.load() == initial
    assert not stack.can_undo
    changed.assert_not_called()


@pytest.mark.parametrize(("legacy", "horizon", "exponents"), [
    (False, (0.5, 0.4, 0.3, 1.0), (2.25, 3.5)),
    (True, (0.5, 0.35, 0.2, 1.0), (1.0, 1.0)),
], ids=["saved-gradient", "legacy-defaults"])
def test_skybox_gradient_roundtrips_and_migrates_legacy_scenes(scene, request, legacy, horizon, exponents):
    state = scene_render_state(scene)
    state.skybox_top_srgb_color = SrgbColor(0.8, 0.6, 0.4, 1.0)
    state.skybox_horizon_srgb_color = SrgbColor(0.5, 0.4, 0.3, 1.0)
    state.skybox_bottom_srgb_color = SrgbColor(0.2, 0.1, 0.0, 1.0)
    state.skybox_top_exponent, state.skybox_bottom_exponent = 2.25, 3.5
    data = scene.serialize()
    if legacy:
        skybox = data["extensions"]["render_state"]["skybox"]
        for key in ("horizon_color", "top_exponent", "bottom_exponent"):
            del skybox[key]

    restored = TcScene.create("restored")
    request.addfinalizer(restored.destroy)
    restored.load_from_data(data)
    result = scene_render_state(restored)
    assert tuple(result.skybox_horizon_srgb_color) == pytest.approx(horizon)
    assert (result.skybox_top_exponent, result.skybox_bottom_exponent) == pytest.approx(exponents)


def test_registered_debug_geometry_visibility_roundtrips_as_editor_state(scene, tmp_path):
    stable_id = "tests.scene-settings.debug-geometry"
    registration = DebugGeometryTypeRegistration(stable_id, "Probe", "Tests", False)
    assert registration
    changed = Mock()
    settings = ScenePropertiesController(scene, on_changed=changed)
    state = EditorStateIO(None)
    state.get_scene = lambda: scene

    def setting():
        return next(item for item in settings.load().debug_geometry if item.stable_id == stable_id)

    assert setting().label == "Tests / Probe"
    assert not setting().enabled
    settings.set_debug_geometry_enabled(stable_id, True)
    changed.assert_called_once_with()
    path = tmp_path / "debug.scene.json"
    with state.stage_save(path):
        pass
    settings.set_debug_geometry_enabled(stable_id, False)
    assert not setting().enabled
    data = state.read(path)
    assert data["debug_geometry"][stable_id] is True
    state.apply(data)
    assert setting().enabled
