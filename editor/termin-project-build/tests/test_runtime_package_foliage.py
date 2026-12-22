import json
from pathlib import Path
from uuid import uuid4

import pytest

from termin.foliage import FoliageDataImportPlugin, FoliageInstance, TcFoliageData, validate_foliage_file
from termin.project_build import export_runtime_package
from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
from termin.project_build.runtime_package_validator import validate_runtime_package


def _scene(*refs):
    return {"uuid": "level", "entities": [
        {"uuid": f"layer-{i}", "components": [{"type": "FoliageLayerComponent", "data": {"foliage": ref}}]}
        for i, ref in enumerate(refs)
    ]}


def _export(root, compiler, scene):
    project = root / "game"
    (project / "Level.scene").write_text(json.dumps(scene), encoding="utf-8")
    return export_runtime_package(project, "Level.scene", root / "dist", shader_compiler=compiler)


@pytest.mark.parametrize("count", [0, 2])
def test_export_only_referenced_foliage_once_and_validate_both_layers(tmp_path, fake_shader_compiler, count):
    plugin = FoliageDataImportPlugin()
    used = plugin.create_asset(str(tmp_path / "game"), "Grass")
    unused = plugin.create_asset(str(tmp_path / "game"), "Unused")
    Path(unused.path).write_bytes(b"not referenced by a layer")
    writer = TcFoliageData.declare(str(uuid4()), "writer", used.path)
    assert writer.set_instances([FoliageInstance() for _ in range(count)])
    assert writer.save()
    scene = _scene(used.uuid, {"uuid": used.uuid, "name": "Grass"})
    scene["metadata"] = {"foliage": {"uuid": unused.uuid}}
    result = _export(tmp_path, fake_shader_compiler, scene)
    assert not [d for d in result.diagnostics if d.level == "error"]
    assert not [d for d in validate_runtime_package(result.package_dir) if d.level == "error"]
    manifest = json.loads(result.manifest_path.read_text())
    [entry] = [r for r in manifest["resources"] if r["type"] == "foliage_data"]
    assert entry["uuid"] == used.uuid
    target = result.package_dir / entry["path"]
    assert list(result.package_dir.rglob("*.tfoliage")) == [target]
    assert target.read_bytes() == Path(used.path).read_bytes()
    assert validate_foliage_file(target) == count
    assert not TcFoliageData.from_uuid(used.uuid).is_valid
    manifest["resources"].remove(entry)
    result.manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    errors = validate_runtime_package(result.package_dir)
    assert len([d for d in errors if d.path.endswith(".data.foliage") and used.uuid in d.message]) == 2


@pytest.mark.parametrize("problem", ["missing", "corrupt", "duplicate"])
def test_unusable_foliage_is_a_build_error_with_uuid(tmp_path, fake_shader_compiler, problem):
    asset = FoliageDataImportPlugin().create_asset(str(tmp_path / "game"), "Grass")
    source = Path(asset.path)
    if problem == "missing":
        source.unlink()
    elif problem == "corrupt":
        source.write_bytes(b"TFOLIAGE")
    else:
        duplicate = source.with_name("Other.tfoliage")
        duplicate.write_bytes(source.read_bytes())
        Path(f"{duplicate}.meta").write_text(json.dumps({"uuid": asset.uuid}))
    result = _export(tmp_path, fake_shader_compiler, _scene({"uuid": asset.uuid}))
    assert any(d.level == "error" and asset.uuid in d.message for d in result.diagnostics)
    if problem != "duplicate":
        assert not list(result.package_dir.rglob("*.tfoliage"))
        assert not any(r["type"] == "foliage_data" for r in json.loads(result.manifest_path.read_text())["resources"])


def test_foliage_handles_are_nullable_and_must_be_safe_uuids():
    diagnostics = []
    empty = _scene(None, "", {"uuid": "", "name": ""})
    assert not collect_runtime_refs(empty, diagnostics).foliage_data
    assert not diagnostics
    invalid = _scene({"uuid": "../escape"}, {"name": "no UUID"}, 42)
    assert not collect_runtime_refs(invalid, diagnostics).foliage_data
    assert len(diagnostics) == 3
    assert all(d.level == "error" and d.path.endswith(".data.foliage") for d in diagnostics)
