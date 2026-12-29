from operator import itemgetter

import pytest

from termin.editor_core.inspector_fields_model import InspectorFieldsController
from termin.inspect import InspectField


def test_inspector_fields_layout_and_visibility_for_shared_fields():
    first = dict(enabled=False, gain=0.25, mode="a")
    second = dict(enabled=True, gain=0.75, mode="a")
    fields = {
        "mode": InspectField("mode", "Mode", "enum", getter=itemgetter("mode"), read_only=True),
        "enabled": InspectField("enabled", "Enabled", "bool", getter=itemgetter("enabled")),
        "gain": InspectField("gain", "Gain", "float", getter=itemgetter("gain")),
    }
    first_fields = dict(fields, extra=InspectField("extra"))
    metadata = {
        "layout": [
            {"kind": "section", "label": "General"},
            {"path": "enabled"},
            {"path": "gain", "visible_if": "enabled"},
            {"kind": "separator"},
        ],
        "fields": {"mode": {"tooltip": "Select mode"}},
    }
    controller = InspectorFieldsController(
        field_collector=lambda target: first_fields if target is first else fields,
        metadata_collector=lambda _: metadata,
    )
    snapshot = controller.set_targets([first, second])
    assert snapshot.target_count == 2
    assert [row.key or row.kind for row in snapshot.rows] == ["section", "enabled", "gain", "separator", "mode"]
    assert snapshot.field_row("enabled").mixed
    assert snapshot.field_row("gain").mixed
    assert snapshot.field_row("gain").visible
    assert snapshot.field_row("mode").value == "a"
    assert snapshot.field_row("mode").metadata == {"tooltip": "Select mode"}

    second["enabled"] = False
    assert not controller.refresh().field_row("gain").visible
    with pytest.raises(KeyError, match="extra"):
        controller.apply_value("extra", 1)
    with pytest.raises(ValueError, match="read-only"):
        controller.apply_value("mode", "b")


def test_inspector_fields_delegates_group_edit_with_old_values_and_merge_flag():
    targets = (dict(gain=0.25), dict(gain=0.75))
    gain = InspectField("gain", "Gain", "float", getter=itemgetter("gain"))

    def change(field, selected, old_values, value, merge):
        assert field is gain and selected == targets
        assert old_values == (0.25, 0.75)
        assert merge
        for target in selected:
            target[field.path] = value

    controller = InspectorFieldsController(
        field_collector=lambda _: {"gain": gain},
        metadata_collector=lambda _: {},
        change_handler=change,
    )
    controller.set_targets(targets)
    snapshot = controller.apply_value("gain", 1.5, merge=True)
    assert snapshot.field_row("gain").value == 1.5
    assert not snapshot.field_row("gain").mixed
