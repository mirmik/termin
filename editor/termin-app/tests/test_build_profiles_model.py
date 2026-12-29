from dataclasses import replace

import pytest

from termin.editor_core.build_profiles_model import (
    BuildProfileAction as Action,
    BuildProfilesController,
    BuildProfilesValidationError,
)


@pytest.mark.parametrize(("name", "code"), [("", "profile.name"), ("android", "profile.duplicate")])
def test_invalid_draft_survives_rejected_save_without_changing_disk(build_templates, build_store, name, code):
    desktop, android, _ = build_templates
    original = build_store.save_profiles((android.profile, desktop.profile))
    controller = BuildProfilesController(build_store, build_templates)
    controller.select(controller.snapshot.entries[1].entry_id)
    invalid = replace(desktop.profile, name=name)
    draft = controller.update_selected(invalid)
    assert draft.dirty and not draft.can_save
    assert draft.selected.diagnostics[0].code == code
    if name == "android":
        assert draft.entries[0].diagnostics[0].code == code
    with pytest.raises(BuildProfilesValidationError) as error:
        controller.save()
    assert error.value.diagnostics[0].code == code
    assert controller.snapshot.selected.profile == invalid
    assert build_store.load_profiles() == original


def test_unavailable_actions_and_unknown_ids_leave_selection_unchanged(build_templates, build_store):
    controller = BuildProfilesController(build_store, build_templates)
    with pytest.raises(BuildProfilesValidationError, match="no build profile is selected"):
        controller.execute(Action.BUILD)

    selected = controller.add_from_template("desktop", "game")
    with pytest.raises(BuildProfilesValidationError, match="action service is unavailable"):
        controller.execute(Action.BUILD)
    with pytest.raises(KeyError):
        controller.add_from_template("missing", "new")
    with pytest.raises(KeyError):
        controller.select("missing")
    assert controller.snapshot == selected
