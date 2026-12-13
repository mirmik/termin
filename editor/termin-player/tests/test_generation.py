import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

from termin.player import GenerationConflict, GenerationSession


REGISTRY = Path(".termin/generated/registry.json")


def publish(root, owner="city", **files):
    with GenerationSession(root, owner) as gen:
        for name, data in files.items():
            gen.output(name).write_bytes(data)
        return gen.commit()


def test_publish_repeat_and_restore_missing(tmp_path):
    name = "scenes/мост.scene"
    scene = tmp_path / name
    registry = tmp_path / REGISTRY
    assert publish(tmp_path, **{name: b"first"}) == [scene]
    assert (registry.parent / ".gitignore").read_text().strip() == "*"
    assert not (tmp_path / ".gitignore").exists()
    assert json.loads(registry.read_text(encoding="utf-8")) == {
        name: {"generator": "city", "sha256": hashlib.sha256(b"first").hexdigest()}
    }
    for path in (scene, registry):
        os.utime(path, (1000000000, 1000000000))
    assert publish(tmp_path, **{name: b"first"}) == []
    assert scene.stat().st_mtime == registry.stat().st_mtime == 1000000000
    assert publish(tmp_path, **{name: b"second"}) == [scene]
    assert scene.read_bytes() == b"second"
    scene.unlink()
    assert publish(tmp_path, **{name: b"second"}) == [scene]
    assert scene.read_bytes() == b"second"


def test_conflicts_protect_whole_batch_and_report_all_paths(tmp_path):
    publish(tmp_path, a=b"old", b=b"old")
    publish(tmp_path, "landscape", c=b"terrain")
    registry = (tmp_path / REGISTRY).read_bytes()
    (tmp_path / "b").write_bytes(b"edited")
    (tmp_path / "d").write_bytes(b"manual")
    with pytest.raises(GenerationConflict) as error:
        publish(tmp_path, a=b"new", b=b"new", c=b"terrain", d=b"new", e=b"new")
    assert error.value.conflicts == {
        "b": "changed since generation", "c": "owned by landscape", "d": "unknown origin",
    }
    assert (tmp_path / "a").read_bytes() == b"old"
    assert (tmp_path / "b").read_bytes() == b"edited"
    assert (tmp_path / "d").read_bytes() == b"manual"
    assert not (tmp_path / "e").exists()
    assert (tmp_path / REGISTRY).read_bytes() == registry


def test_adopt_identical_checkout_without_rewrite(tmp_path):
    target = tmp_path / "scene"
    target.write_bytes(b"from git")
    assert publish(tmp_path, scene=b"from git") == []
    assert publish(tmp_path, scene=b"new") == [target]
    target.write_bytes(b"converged")
    assert publish(tmp_path, scene=b"converged") == []
    assert publish(tmp_path, scene=b"next") == [target]


def test_generated_sidecar_checked_together_with_payload(tmp_path):
    def bake(data):
        with GenerationSession(tmp_path, "floor") as gen:
            path = gen.output("floor.navmesh")
            path.write_bytes(data)
            path.with_suffix(".navmesh.meta").write_bytes(b"metadata")
            return gen.commit()

    assert bake(b"mesh") == [tmp_path / "floor.navmesh.meta", tmp_path / "floor.navmesh"]
    (tmp_path / "floor.navmesh.meta").write_bytes(b"edit")
    with pytest.raises(GenerationConflict, match="floor.navmesh.meta"):
        bake(b"replacement")
    assert (tmp_path / "floor.navmesh").read_bytes() == b"mesh"


def test_overlapping_sessions_merge_disjoint_outputs_and_reject_stale_writes(tmp_path):
    publish(tmp_path, a=b"base")
    with GenerationSession(tmp_path, "city") as gen:
        gen.output("a").write_bytes(b"stale")
        publish(tmp_path, a=b"new")
        with pytest.raises(GenerationConflict, match="another generation"):
            gen.commit()
    assert (tmp_path / "a").read_bytes() == b"new"
    with GenerationSession(tmp_path, "city") as gen:
        gen.output("b").write_bytes(b"two")
        publish(tmp_path, "park", c=b"three")
        gen.commit()
    assert set(json.loads((tmp_path / REGISTRY).read_bytes())) == {"a", "b", "c"}


def test_no_implicit_publish_or_silent_registry_reset(tmp_path):
    with GenerationSession(tmp_path, "city") as gen:
        path = gen.output("scene")
        path.write_bytes(b"uncommitted")
    assert not path.exists()
    with GenerationSession(tmp_path, "city") as gen:
        gen.output("scene").write_bytes(b"incomplete")
        gen.output("missing")
        with pytest.raises(FileNotFoundError, match="missing"):
            gen.commit()
    assert not (tmp_path / "scene").exists()
    assert not (tmp_path / REGISTRY).exists()
    (tmp_path / REGISTRY).write_text('{"scene": {}}')
    with pytest.raises(ValueError, match="registry"):
        publish(tmp_path, scene=b"new")
    assert not (tmp_path / "scene").exists()


def test_external_edit_after_staging_prevents_publication(tmp_path):
    publish(tmp_path, scene=b"base")
    target = tmp_path / "scene"
    with GenerationSession(tmp_path, "city") as gen:
        gen.output("scene").write_bytes(b"generated")
        target.write_bytes(b"editor")
        with pytest.raises(GenerationConflict, match="changed since generation"):
            gen.commit()
    assert target.read_bytes() == b"editor"


def test_output_paths_stay_in_project(tmp_path):
    with GenerationSession(tmp_path, "city") as gen:
        for name in ("", ".", "../other", "x/../escape", ".termin/cache", ".git/config",
                     "C:/file", tmp_path / "absolute"):
            with pytest.raises(ValueError):
                gen.output(name)


@pytest.mark.skipif(os.name == "nt", reason="symlink creation may require privileges")
def test_refuse_linked_output_directory(tmp_path):
    (tmp_path / "real").mkdir()
    (tmp_path / "link").symlink_to(tmp_path / "real", target_is_directory=True)
    with pytest.raises(ValueError, match="linked"):
        publish(tmp_path, **{"link/scene": b"data"})
    assert not (tmp_path / "real/scene").exists()


def test_installed_sdk_generates_scene_and_prefab_together(tmp_path):
    (tmp_path / "City.terminproj").write_text("{}")
    script = """
import sys
from termin.player import GenerationSession, open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.prefab.asset import PrefabAsset
from termin.prefab.persistence import PrefabPersistence

with open_authoring_project("City.terminproj") as project, GenerationSession(project, "city") as gen:
    uid = "b040aee8-3603-4898-9d8e-5cea3668379e"
    source = SceneBuilder(project, scene_uuid=uid)
    path = gen.output("Prefabs/House.prefab")
    PrefabPersistence().save(source.entity("house", name=sys.argv[1]), path, uuid=uid)
    b = SceneBuilder(project, gen.output("Scenes/Main.scene"), scene_uuid="city")
    PrefabAsset.from_file(path).instantiate(scene=b.scene, placement_key="west")
    b.save()
    print(len(gen.commit()))
"""
    for name, count in (("House", 2), ("House", 0), ("Store", 2)):
        result = subprocess.run([sys.executable, "-I", "-c", script, name], cwd=tmp_path,
                                capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
        assert result.stdout.strip().splitlines()[-1] == str(count)
        assert json.loads((tmp_path / "Scenes/Main.scene").read_bytes())["scene"]["entities"][0]["name"] == name
