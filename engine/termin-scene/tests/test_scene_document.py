import json
from pathlib import Path
from uuid import UUID

import pytest

from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_file import DuplicateEntityUuidError


def _write(path: Path, data: object) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
    return path


def _derived(uuid="city", path="Scenes/Base.scene", expected="generated"):
    return {
        "version": "1.0",
        "derived_scene": {"uuid": uuid, "base": {"path": path, "uuid": expected}, "overrides": {}},
    }


def test_round_trip_only_writes_top_layer(tmp_path):
    base = _write(tmp_path / "Scenes/Base.scene", {
        "scene": {"uuid": "generated", "entities": [{"uuid": "lamp", "name": "Фонарь"}]},
    })
    city_data = _derived()
    city_data["derived_scene"]["overrides"] = {"entities": {"lamp": {"fields": {"visible": False}}}}
    city = _write(tmp_path / "Scenes/City.scene", city_data)
    initial = base.read_bytes(), city.read_bytes()
    sources = read_scene_chain(tmp_path, "Scenes/City.scene")
    assert [doc.path for doc in sources] == [base, city]
    assert sources[0].scene == sources[0].data["scene"]
    assert sources[0].overrides is None
    assert sources[1].scene is None
    assert sources[1].overrides == city_data["derived_scene"]["overrides"]
    with pytest.raises(FileExistsError, match="Base.scene"):
        new_derived_document(tmp_path, base, sources[-1])

    night = new_derived_document(tmp_path, "Variants/Night.scene", sources[-1])
    assert UUID(night.uuid).version == 4
    assert night.path == tmp_path / "Variants/Night.scene"
    assert not night.path.exists()
    assert night.overrides == {}
    assert night.data == _derived(night.uuid, "Scenes/City.scene", "city")
    edits = {"entities": {"lamp": {"fields": {"name": "Ночь"}, "suppressed": False}}}
    changed = night.with_overrides(edits)
    assert night.overrides == {}
    edits["entities"].clear()
    assert changed.overrides["entities"]["lamp"]["fields"]["name"] == "Ночь"
    write_scene_document(changed)
    written = night.path.read_bytes()
    assert "Ночь" in written.decode("utf-8")
    assert json.loads(written) == changed.data
    assert "scene" not in changed.data
    chain = read_scene_chain(tmp_path, night.path)
    assert chain == (*sources, changed)
    write_scene_document(chain[-1])
    assert night.path.read_bytes() == written
    assert (base.read_bytes(), city.read_bytes()) == initial


def test_unrecognized_fields_and_orphan_records_are_lossless(tmp_path):
    _write(tmp_path / "Scenes/Base.scene", {"scene": {"uuid": "generated"}})
    data = _derived()
    data["plugin"] = ["intact"]
    layer = data["derived_scene"]
    layer["future"] = {"enabled": False}
    layer["base"]["extra"] = 17
    layer["overrides"] = {"entities": {"missing": {"suppressed": False}}, "opaque": [None]}
    path = _write(tmp_path / "City.scene", data)
    document = read_scene_chain(tmp_path, path)[-1]
    edited = document.with_overrides({**document.overrides, "settings": {"time_scale": 0.5}})
    write_scene_document(edited)
    expected = json.loads(path.read_bytes())
    assert expected["derived_scene"]["overrides"].pop("settings") == {"time_scale": 0.5}
    assert expected == data
    edited.data["plugin"].clear()
    assert document.data == data


@pytest.mark.parametrize("data", [
    {"scene": {"entities": []}}, {"scenes": [{"entities": []}]}, {"entities": []},
])
def test_legacy_standalone_scenes_can_still_be_read_without_a_uuid(tmp_path, data):
    path = _write(tmp_path / "Legacy.scene", data)
    (document,) = read_scene_chain(tmp_path, path)
    assert document.scene == {"entities": []}
    assert document.uuid == ""
    with pytest.raises(ValueError, match="base scene UUID"):
        new_derived_document(tmp_path, "City.scene", document)
    with pytest.raises(ValueError, match="full scene"):
        document.with_overrides({})
    with pytest.raises(ValueError, match="full scene"):
        write_scene_document(document)
    assert json.loads(path.read_bytes()) == data


def test_full_scene_uses_existing_graph_validation(tmp_path):
    path = _write(tmp_path / "Invalid.scene", {"scene": {"entities": [{"uuid": "dup"}, {"uuid": "dup"}]}})
    with pytest.raises(DuplicateEntityUuidError, match="dup"):
        read_scene_chain(tmp_path, path)


@pytest.mark.parametrize(("payload", "message"), [
    ({"scene": {}, **_derived()}, "full scene"),
    ({"entities": [], **_derived()}, "full scene"),
    ({"scenes": [], **_derived()}, "full scene"),
    ({**_derived(), "version": "2.0"}, "version"),
    ({"derived_scene": _derived()["derived_scene"]}, "version"),
    ({"version": "1.0", "derived_scene": []}, "must be an object"),
    (_derived(uuid=" "), "derived_scene.uuid"),
    (_derived(uuid="bad\0uuid"), "derived_scene.uuid"),
    (_derived(expected=""), "base.uuid"),
    (_derived(expected=42), "base.uuid"),
])
def test_invalid_document_fails_with_path(tmp_path, payload, message):
    path = _write(tmp_path / "Broken.scene", payload)
    with pytest.raises(ValueError, match=message) as error:
        read_scene_chain(tmp_path, path)
    assert path.name in str(error.value)


@pytest.mark.parametrize("key", ["base", "overrides"])
def test_required_objects(tmp_path, key):
    payload = _derived()
    payload["derived_scene"][key] = None
    with pytest.raises(ValueError, match=f"derived_scene.{key}"):
        read_scene_chain(tmp_path, _write(tmp_path / "Broken.scene", payload))


@pytest.mark.parametrize("path", [
    "../Base.scene", "Scenes/../Base.scene", "./Base.scene", "/Base.scene", "Scenes//Base.scene",
    "C:/Base.scene", r"Scenes\Base.scene", "Base.prefab", "Base.scene/", "", None, 42,
])
def test_rejects_noncanonical_base_paths(tmp_path, path):
    with pytest.raises(ValueError, match="canonical project-relative"):
        read_scene_chain(tmp_path, _write(tmp_path / "City.scene", _derived(path=path)))


def test_cannot_read_or_create_scene_outside_project(tmp_path):
    root = tmp_path / "project"
    outside = _write(tmp_path / "Outside.scene", {"scene": {"uuid": "generated"}})
    base = _write(root / "Base.scene", {"scene": {"uuid": "base"}})
    with pytest.raises(ValueError, match="outside project"):
        read_scene_chain(root, outside)
    (document,) = read_scene_chain(root, base)
    with pytest.raises(ValueError, match="outside project"):
        new_derived_document(root, "../Outside.scene", document)
    with pytest.raises(ValueError, match="itself"):
        new_derived_document(root, base, document)
    try:
        (root / "Alias.scene").symlink_to(outside)
    except OSError as error:
        pytest.skip(f"symlink unavailable: {error}")
    link = _write(root / "Top.scene", _derived(path="Alias.scene"))
    with pytest.raises(ValueError, match="outside project"):
        read_scene_chain(root, link)


@pytest.mark.parametrize(("base_uuid", "message"), [
    (None, "Base.scene"),
    ("", "base scene UUID"),
    ("other", "expected 'generated', found 'other'"),
    ("night", "duplicate scene UUID"),
])
def test_error_in_transitive_base_reports_entire_chain(tmp_path, base_uuid, message):
    night = _write(tmp_path / "Night.scene", _derived("night", "City.scene", "city"))
    expected = "night" if base_uuid == "night" else "generated"
    _write(tmp_path / "City.scene", _derived(expected=expected))
    if base_uuid is not None:
        _write(tmp_path / "Scenes/Base.scene", {"scene": {"uuid": base_uuid}})
    with pytest.raises(ValueError, match=message) as error:
        read_scene_chain(tmp_path, night)
    assert "Night.scene -> City.scene -> Scenes/Base.scene" in str(error.value)


def test_cycle_includes_repeated_document(tmp_path):
    _write(tmp_path / "A.scene", _derived("a", "B.scene", "b"))
    _write(tmp_path / "B.scene", _derived("b", "A.scene", "a"))
    with pytest.raises(ValueError, match="A.scene -> B.scene -> A.scene.*cycle"):
        read_scene_chain(tmp_path, "A.scene")


def test_failed_writes_do_not_replace_or_leave_staging_files(tmp_path, monkeypatch):
    _write(tmp_path / "Scenes/Base.scene", {"scene": {"uuid": "generated"}})
    city = _write(tmp_path / "City.scene", _derived())
    document = read_scene_chain(tmp_path, city)[-1]
    original = city.read_bytes()
    initial_files = set(tmp_path.iterdir())
    with pytest.raises(ValueError, match="JSON"):
        write_scene_document(document.with_overrides({"bad": float("nan")}))
    assert city.read_bytes() == original
    assert set(tmp_path.iterdir()) == initial_files

    def fail_replace(source, destination):
        assert Path(source).parent == city.parent
        assert destination == city
        assert json.loads(Path(source).read_bytes()) == document.data
        raise OSError("replace failed")

    monkeypatch.setattr("termin.scene.scene_document.os.replace", fail_replace)
    with pytest.raises(OSError, match="replace failed"):
        write_scene_document(document)
    assert city.read_bytes() == original
    assert set(tmp_path.iterdir()) == initial_files
