from types import SimpleNamespace

import pytest

from termin.editor_core.registry_viewer_model import (
    RegistryCatalogController,
    RegistryCollectionController,
    RegistryColumn,
    RegistryPage,
    RegistryRow,
)


def _source(rows=()):
    return SimpleNamespace(load_rows=lambda: rows)


def test_refresh_tracks_selection_by_id_and_copies_current_details():
    other = RegistryRow("other", ("Other", "C++"), "")
    rows = [other, RegistryRow("target", ("Target", "Python"), "old")]
    clipboard = []
    controller = RegistryCollectionController(_source(rows), copy_text=clipboard.append)
    assert controller.refresh().status == "Registry entries: 2"
    controller.select_index(1)

    rows[:] = [RegistryRow("target", ("Renamed", "Python"), "new"), other]
    snapshot = controller.execute_context_action("refresh", -1)
    assert snapshot.selected_id == "target"
    assert snapshot.selected_details == "new"
    controller.execute_context_action("copy-details", 0)
    assert clipboard == ["new"]

    removed = rows.pop(0)
    assert controller.refresh().selected_id is None
    rows.append(removed)
    assert controller.refresh().selected_id is None
    assert {a.stable_id for a in controller.context_actions(-1) if a.enabled} == {"refresh"}
    with pytest.raises(IndexError):
        controller.execute_context_action("copy-name", -1)


def test_refresh_drops_selection_when_row_no_longer_matches_filter():
    rows = [RegistryRow("other", ("C++",), ""), RegistryRow("target", ("Python",), "")]
    controller = RegistryCollectionController(_source(rows))
    controller.refresh()
    assert controller.set_filter("  PYTHON  ").status == "Registry entries: 1 of 2"
    assert controller.select_index(0).selected_id == "target"

    rows[1] = RegistryRow("target", ("C++",), "")
    assert controller.refresh().rows == ()
    assert controller.set_filter("").selected_id is None


@pytest.mark.parametrize(
    "links, error",
    [
        ([("same", None), ("same", None)], "unique"),
        ([("leaf", "child"), ("child", "missing")], "parent"),
        ([("first", "second"), ("second", "first")], "acyclic"),
    ],
)
def test_invalid_refresh_preserves_previous_snapshot(links, error):
    rows = [RegistryRow("valid", ("Valid",), "details")]
    controller = RegistryCollectionController(_source(rows))
    controller.refresh()
    before = controller.select_index(0)

    rows[:] = [RegistryRow(name, (name,), "", parent_id=parent) for name, parent in links]
    with pytest.raises(ValueError, match=error):
        controller.refresh()
    assert controller.snapshot() == before


def test_catalog_requires_pages_with_distinct_ids():
    page = RegistryPage("types", "Types", (RegistryColumn("name", "Name"),), _source())
    with pytest.raises(ValueError, match="at least one"):
        RegistryCatalogController(())
    with pytest.raises(ValueError, match="unique"):
        RegistryCatalogController((page, page))
