from unittest.mock import Mock

import pytest

from termin.editor_core.navigation_settings_model import NavigationAgentSnapshot, NavigationSettingsController
from termin.navmesh.settings import NavigationSettingsManager


def test_navigation_settings_controller_stages_reverts_and_saves(tmp_path):
    manager = NavigationSettingsManager()
    manager.set_project_path(tmp_path)
    changed = Mock()
    controller = NavigationSettingsController(manager, on_changed=changed)
    original = controller.snapshot
    small = NavigationAgentSnapshot("Small", 0.25, 1.0, 30.0, 0.2)

    def edit():
        index, _ = controller.add_agent()
        controller.update_agent(index, small)
        names = list(controller.snapshot.area_names)
        names[3] = "  Water  "
        return controller.set_area_names(tuple(names))

    draft = edit()
    assert draft.agents == (*original.agents, small)
    assert draft.area_names[3] == "Water"
    assert controller.revert() == original
    assert edit() == draft

    # A file in place of the settings directory prevents the real manager from saving.
    directory = tmp_path / "project_settings"
    directory.touch()
    with pytest.raises(RuntimeError, match="failed to save navigation settings"):
        controller.save()
    assert NavigationSettingsController(manager).snapshot == original
    assert controller.snapshot == draft
    changed.assert_not_called()

    directory.unlink()
    assert controller.save() == draft
    changed.assert_called_once_with()
    reopened = NavigationSettingsManager()
    reopened.set_project_path(tmp_path)
    assert NavigationSettingsController(reopened).snapshot == draft


def test_navigation_settings_controller_validates_draft():
    controller = NavigationSettingsController(NavigationSettingsManager())
    with pytest.raises(ValueError, match="at least one"):
        controller.remove_agent(0)
    with pytest.raises(ValueError, match="name"):
        controller.update_agent(0, NavigationAgentSnapshot("", 0.5, 2.0, 45.0, 0.4))
    with pytest.raises(ValueError, match="64"):
        controller.set_area_names(("short",))
