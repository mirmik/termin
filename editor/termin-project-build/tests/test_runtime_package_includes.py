import json
from pathlib import Path

import pytest

from termin.project_build.runtime_package.includes import export_includes


def _export(root: Path, descriptor, components=()):
    (root / "game.resources.json").write_text(json.dumps(descriptor), encoding="utf-8")
    scenes = {"Main.scene": {"entities": [{"children": [{"components": list(components)}]}]}}
    textures = {"existing": "scene"}
    errors = []
    paths = export_includes(root, root / "out", ["game.resources.json"], scenes, textures, errors)
    return textures, paths, errors


def test_collect_resource_roots_from_nested_components(tmp_path):
    (tmp_path / "Actors").mkdir()
    (tmp_path / "Actors/hero.json").write_bytes(b'{"speed": 3.25}\n')
    (tmp_path / "script.json").write_bytes(b'{}')
    descriptor = {
        "textures": {"icon": "dynamic", "duplicate": "existing"},
        "json_fields": ["Actor.profile"],
        "json_files": ["script.json"],
    }
    hero = {"type": "Actor", "data": {"profile": "Actors/hero.json"}}
    textures, paths, errors = _export(tmp_path, descriptor, [
        hero, hero, {"type": "Actor", "data": {"profile": ""}},
        {"type": "Other", "data": {"profile": "unrelated.json"}},
    ])
    assert not errors
    assert textures == {"existing": "scene", "dynamic": "icon"}
    assert paths == ["data/Actors/hero.json", "data/script.json"]
    for path in paths:
        assert (tmp_path / "out" / path).read_bytes() == (tmp_path / path[5:]).read_bytes()


@pytest.mark.parametrize("name", ["missing.json", "invalid.json", "../bad.json", "/bad.json", "a\\b.json", 7])
def test_bad_component_path_is_diagnostic(tmp_path, name):
    (tmp_path / "invalid.json").write_text("{")
    _, paths, errors = _export(tmp_path, {"json_fields": ["Actor.profile"]}, [
        {"type": "Actor", "data": {"profile": name}},
    ])
    assert not paths
    error, = errors
    assert error.level == "error"
    assert "Main.scene" in error.path and "Actor.profile" in error.path + error.message


@pytest.mark.parametrize("descriptor", [
    {"textures": {"hero": "../../bad"}}, {"json_fields": ["typo"]}, {"json_files": "single.json"}, {"typo": 1},
])
def test_invalid_resource_descriptor(tmp_path, descriptor):
    _, _, errors = _export(tmp_path, descriptor)
    error, = errors
    assert error.level == "error" and error.path == "game.resources.json"
