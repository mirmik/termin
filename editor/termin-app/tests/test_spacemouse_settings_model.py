from dataclasses import replace
from unittest.mock import Mock

import pytest

from termin.editor_core.spacemouse_controller import SpaceMouseController
from termin.editor_core.spacemouse_settings_model import SpaceMouseSettingsController


def test_spacemouse_settings_apply_only_after_validation():
    changed = Mock()
    controller = SpaceMouseSettingsController(SpaceMouseController(), on_changed=changed)
    value = replace(
        controller.load(), fly_mode=False, deadzone=20, invert_x=True, invert_z=True, invert_ry=True,
        pan_sensitivity=0.00003, zoom_sensitivity=0.00006, orbit_sensitivity=0.003, fly_sensitivity=0.0002,
    )
    assert controller.apply(value) == value
    with pytest.raises(ValueError, match="pan sensitivity"):
        controller.apply(replace(value, pan_sensitivity=1.0, fly_mode=True))
    assert controller.load() == value
    changed.assert_called_once_with()
