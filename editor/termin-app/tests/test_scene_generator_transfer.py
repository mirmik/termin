"""Rehearse the generator hand-off without ever writing an ancestor from the editor."""

from contextlib import contextmanager
from copy import deepcopy
import json
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, read_scene_document, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides

LAMP = FieldAddress("lamp", None, "transform.position")
PIN = FieldAddress("", None, "time_scale")


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


@contextmanager
def _open(root, path):
    session = SceneEditingSession(read_scene_chain(root, path))
    scene = TcScene.create("Authoring", session.document.uuid)
    try:
        scene.load_from_data(session.project())
        session.attach(scene)
        yield session
    finally:
        scene.destroy()


def _write(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


def _layer(root, base, name, edits):
    doc = new_derived_document(root, name, base).with_overrides(edits.local)
    write_scene_document(doc)
    return doc


@pytest.fixture
def city(tmp_path):
    base = tmp_path / "Base.scene"
    data = {"uuid": "generated", "time_scale": 1.0, "entities": [
        {"uuid": "lamp", "name": "Lamp", "pose": {"position": [3, 0, 0]}},
        {"uuid": "house", "name": "House"},
        {"uuid": "tree", "name": "Tree", "children": [{"uuid": "leaf", "name": "Leaf"}]},
    ]}
    _write(base, data)
    balcony = {"uuid": "balcony", "name": "Balcony"}
    layer = SceneOverrides("City").set(LAMP, [1, 0, 0]).set(PIN, 1.)
    layer = layer.set(FieldAddress("tree", None, "suppressed"), True)
    layer = layer.add_entity(balcony, "house")
    top = _layer(tmp_path, read_scene_document(base), "City.scene", layer)

    # A transitive consumer, with a typed link to the transferred entity.
    dusk = _layer(tmp_path, top, "Dusk.scene", SceneOverrides("Dusk"))
    night = SceneOverrides("Night").set(FieldAddress("balcony", None, "name"), "Night Balcony")
    night = night.add_component("lamp", {
        "type": "SkeletonController", "source_id": "bones", "data": {"skeleton_root": {"uuid": "balcony"}},
    })
    _layer(tmp_path, dusk, "Night.scene", night)

    data["entities"][0]["pose"]["position"] = [1, 0, 0]
    data["entities"][1]["children"] = [balcony]
    proposal = tmp_path / "Proposal.scene"
    _write(proposal, data)
    with _open(tmp_path, top.path) as session:
        yield session, proposal


def _selected(session):
    return tuple(e for e in session.transfer_entries() if e.edit.addition or e.edit.address == LAMP)


def test_one_command_moves_ownership_and_keeps_equal_pin_and_unsaved_changes(city, tmp_path):
    session, proposal = city
    stack = UndoStack()
    stack.push(session.edit_fields({FieldAddress("house", None, "name"): "Mint"}, "Rename house"))
    before = session.layer.local
    original = {p: p.read_bytes() for p in tmp_path.glob("*.scene")}
    lamp = session.scene.get_entity("lamp")
    balcony = session.scene.get_entity("balcony")
    values = {row.edit.address: row for row in session.transfer_entries()}
    assert values[PIN].base_value == values[PIN].value == 1
    assert "settings/time_scale" in values[PIN].label
    assert values[LAMP].base_value == [3, 0, 0] and values[LAMP].value == [1, 0, 0]
    with _open(tmp_path, "Night.scene") as night:
        assert night.scene.get_entity("balcony").name == "Night Balcony"

    review = session.compare_transfer(tmp_path, proposal, _selected(session))
    assert review.matches, review.details
    assert [p.name for p in review.checked_paths] == ["City.scene", "Dusk.scene", "Night.scene"]
    assert session.layer.local == before and not session.base.entities.get("balcony")
    stack.push(session.wrap(review.action()))
    assert len(stack) == 2 and session.dirty
    assert "balcony" in session.base.entities and "added_entities" not in session.layer.local
    assert session.query("lamp", None, LAMP.field) == (False, [1, 0, 0], "Base.scene")
    assert session.layer.contains(PIN)
    assert session.scene.get_entity("house").name == "Mint"
    assert lamp.valid() and balcony.valid()
    assert session.scene.get_entity("tree") is None
    with pytest.raises(ValueError, match="Publish.*Base.scene"):
        session.save(session.document.path)
    stack.undo()
    assert session.layer.local == before
    assert session.query("lamp", None, LAMP.field) == (True, [3, 0, 0], "Base.scene")
    assert "balcony" not in session.base.entities
    stack.undo()
    assert not session.dirty
    stack.redo()
    stack.redo()
    assert {p: p.read_bytes() for p in original} == original
    session.check_projection()
    assert lamp.valid() and balcony.valid()

    # Publish only as the author. A candidate is not a permanent dependency.
    proposal.replace(tmp_path / "Base.scene")
    session.save(session.document.path)
    assert not session.dirty
    saved = session.document.path.read_bytes()
    with _open(tmp_path, "City.scene") as reopened, _open(tmp_path, "Night.scene") as night:
        assert reopened.project() == session.project()
        assert night.scene.get_entity("balcony").name == "Night Balcony"
        assert night.project()["entities"][0]["components"][0]["data"]["skeleton_root"] == {"uuid": "balcony"}
    stack.undo()
    assert session.layer.local == before
    with pytest.raises(ValueError, match="Publish"):
        session.save(session.document.path)
    assert session.document.path.read_bytes() == saved
    stack.redo()
    assert not session.dirty


@pytest.mark.parametrize(("mutation", "reason"), [
    ("base", "base UUID"), ("identity", "balcony"), ("order", ".after"), ("hidden", "leaf"),
    ("parent", ".parent"), ("pin", "time_scale"), ("reference", "skeleton_root"),
])
def test_review_blocks_differences_in_content_and_links(city, tmp_path, mutation, reason):
    session, proposal = city
    data = json.loads(proposal.read_text())
    lamp, house, tree = data["entities"]
    selected = _selected(session)
    if mutation == "base":
        data["uuid"] = "another-base"
    elif mutation == "identity":
        house["children"][0]["uuid"] = "replacement"
    elif mutation == "order":
        data["entities"].reverse()
    elif mutation == "hidden":
        tree["children"][0]["name"] = "Different"
    elif mutation == "parent":
        lamp["children"] = house.pop("children")
    elif mutation == "pin":
        data["time_scale"] = 0.25
        selected += tuple(e for e in session.transfer_entries() if e.edit.address == PIN)
    else:
        lamp["components"] = [{"type": "SkeletonController", "source_id": "target",
                               "data": {"skeleton_root": {"uuid": "missing"}}}]
    _write(proposal, data)
    original = session.layer
    report = session.compare_transfer(tmp_path, proposal, selected)
    assert not report.matches and reason in report.details, report.details
    with pytest.raises(ValueError):
        report.action()
    assert session.layer is original and not session.dirty
    session.check_projection()


def test_dependent_with_lost_reference_or_new_collision_blocks_transfer(city, tmp_path):
    session, proposal = city
    # The city itself still matches, the derived consumer has a broken link.
    night = read_scene_document(tmp_path / "Night.scene")
    patch = deepcopy(night.overrides)
    patch["entities"]["lamp"]["added_components"][0]["data"]["skeleton_root"]["uuid"] = "absent"
    write_scene_document(night.with_overrides(patch))
    report = session.compare_transfer(tmp_path, proposal, _selected(session))
    assert not report.matches and "Night.scene" in report.details and "skeleton_root" in report.details
    write_scene_document(night)
    other = SceneOverrides("Other").add_entity({"uuid": "balcony"}, "lamp")
    _layer(tmp_path, read_scene_document(tmp_path / "Base.scene"), "Other.scene", other)
    report = session.compare_transfer(tmp_path, proposal, _selected(session))
    assert "Other.scene" in report.details and "duplicate entity UUID" in report.details


@pytest.mark.parametrize("changed", ["candidate", "derived", "new", "layer", "live"])
def test_apply_rechecks_sources_and_authoring_session(city, tmp_path, changed):
    session, proposal = city
    report = session.compare_transfer(tmp_path, proposal, _selected(session))
    assert report.matches, report.details
    action = report.action()
    if changed == "candidate":
        _write(proposal, {"uuid": "replacement", "entities": []})
    elif changed == "derived":
        _write(tmp_path / "Dusk.scene", {"uuid": "replacement", "entities": []})
    elif changed == "new":
        _layer(tmp_path, session.document, "New.scene", SceneOverrides("New"))
    elif changed == "layer":
        session.edit_fields({LAMP: [4, 0, 0]}, "Move lamp").do()
    else:
        session.scene.get_entity("lamp").name = "Edited directly"
    layer = session.layer
    stack = UndoStack()
    with pytest.raises(ValueError):
        stack.push(action)
    assert session.layer is layer and not stack.can_undo


def test_transfer_added_component_preserves_independent_suppression_and_checks_source_id(tmp_path):
    path = tmp_path / "Base.scene"
    data = {"uuid": "base", "entities": [{"uuid": "lamp", "name": "Lamp"}]}
    _write(path, data)
    light = {"type": "LightComponent", "source_id": "light", "data": {"intensity": 2.}}
    layer = SceneOverrides("Layer").add_component("lamp", light)
    suppression = FieldAddress("lamp", "LightComponent", "suppressed")
    layer = layer.set(suppression, True, source_id="light")
    doc = _layer(tmp_path, read_scene_document(path), "Layer.scene", layer)
    with _open(tmp_path, doc.path) as session:
        candidate = tmp_path / "Candidate.scene"
        selected = tuple(e for e in session.transfer_entries() if e.edit.addition)
        data["entities"][0]["components"] = [{**light, "source_id": "other"}]
        _write(candidate, data)
        review = session.compare_transfer(tmp_path, candidate, selected)
        assert not review.matches and "source_id" in review.details
        data["entities"][0]["components"] = [light]
        _write(candidate, data)
        review = session.compare_transfer(tmp_path, candidate, selected)
        assert review.matches, review.details
        review.action().do()
        assert session.layer.contains(suppression)
        assert "added_components" not in session.layer.local["entities"]["lamp"]
        assert session.scene.get_entity("lamp").get_tc_component("LightComponent") is None


def test_real_city_generator_retains_the_balcony_and_all_descendant_graphs(tmp_path):
    project = tmp_path / "city"
    source = Path(__file__).resolve().parents[3] / "examples/scene-overrides"
    shutil.copytree(source, project, ignore=shutil.ignore_patterns("dist", ".termin", "stdlib", ".venv"))
    scenes = project / "Scenes"
    files = {path: path.read_bytes() for path in scenes.glob("*.scene")}
    candidate = scenes / "Proposal.scene"
    result = subprocess.run(
        [sys.executable, "-I", str(project / "generate_city.py"), "--transferred", "--output", "Scenes/Proposal.scene"],
        cwd=tmp_path, text=True, capture_output=True, timeout=60,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    with _open(project, "Scenes/City.scene") as session:
        selected = session.transfer_entries()
        assert len(selected) == 12
        review = session.compare_transfer(project, candidate, selected)
        assert review.matches, review.details
        assert set(review.checked_paths) == set(files) - {scenes / "City.generated.scene"}
        graphs = {p: SceneEditingSession(read_scene_chain(project, p)).view.document for p in review.checked_paths}
        command = review.action()
        command.do()
        assert session.layer.local == {}
        assert session.scene.get_entity("5a6273c5-299b-5ede-8bc0-c263197b6d22").name == "balcony-mint"
        assert all(path.read_bytes() == content for path, content in files.items())
        command.undo()
        assert not session.dirty
        command.do()
        candidate.replace(scenes / "City.generated.scene")
        session.save(session.document.path)
    for path, before in graphs.items():
        current = SceneEditingSession(read_scene_chain(project, path)).view.document
        assert current.data == before.data and current.suppressed == before.suppressed


def test_can_remove_only_the_explicit_equal_pin_without_changing_a_file(city, tmp_path):
    session, _ = city
    # Invalid entities in an unrelated scene and excluded build artefacts do not belong to this chain.
    _write(tmp_path / "Other.scene", {"uuid": "other", "entities": [{"uuid": "dup"}, {"uuid": "dup"}]})
    (tmp_path / "dist").mkdir()
    (tmp_path / "dist/Error.scene").write_text("unfinished", encoding="utf-8")
    pin, = (entry for entry in session.transfer_entries() if entry.edit.address == PIN)
    original = session.layer.local
    review = session.compare_transfer(tmp_path, tmp_path / "Base.scene", (pin,))
    assert review.matches, review.details
    stack = UndoStack()
    stack.push(review.action())
    del original["settings"]
    assert session.layer.local == original and session.dirty
    stack.undo()
    assert session.layer.contains(PIN) and not session.dirty


def test_partial_move_with_duplicate_uuids_rejected_without_ever_changing_the_layer(city, tmp_path):
    session, proposal = city
    position, = (row for row in session.transfer_entries() if row.edit.address == LAMP)
    result = session.compare_transfer(tmp_path, proposal, (position,))
    assert not result.matches and "duplicate entity UUID" in result.details
    assert "balcony" in result.details and not session.dirty


def test_recheck_at_save_notices_a_new_consumer_after_apply(city, tmp_path):
    session, proposal = city
    review = session.compare_transfer(tmp_path, proposal, _selected(session))
    original = session.document.path.read_bytes()
    review.action().do()
    proposal.replace(tmp_path / "Base.scene")
    _layer(tmp_path, session.document, "Late.scene", SceneOverrides("Late"))
    with pytest.raises(ValueError, match="Late.scene"):
        session.save(session.document.path)
    assert session.document.path.read_bytes() == original and session.dirty
