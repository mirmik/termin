"""Source discovery must agree before and during package export."""

import json
from pathlib import Path
from types import SimpleNamespace

import pytest

from termin.project_build.common import (
    cleanup_project_build_runtime_state,
    find_project_or_standard_shader,
    initialize_project_build_runtime_state,
    preload_project_resources,
)
from termin.project_build.runtime_package.meshes import iter_project_mesh_paths
from termin.project_build.runtime_package.package_files import index_descriptor_sources
from termin.project_build.runtime_package.pipelines import iter_project_pipeline_paths
from termin.project_build.runtime_package.scene_refs import iter_project_material_paths
from termin.project_build.runtime_package.textures import iter_project_asset_paths
from termin.project_build.runtime_package.ui_documents import _index_ui_sources


@pytest.fixture
def port(tmp_path: Path) -> Path:
    project = tmp_path / "Port"
    settings = project / "project_settings"
    settings.mkdir(parents=True)
    (settings / "project.json").write_text(json.dumps({
        "build_output_dir": "Products/Desktop",
        "ignored_resource_paths": ["Archive", "Staging/Spare.material"],
    }), encoding="utf-8")
    # Every copy has the same IDs. Only the sibling named Archive2 is visible.
    for folder in ("Archive", "Archive2", "Products/Desktop", ".venv", ".termin", "dist", "build"):
        root = project / folder / "Models"
        root.mkdir(parents=True)
        for suffix in ("material", "obj", "pipeline", "png", "sprite", "uiscript", "shader"):
            source = root / f"Signal.{suffix}"
            source.write_text("{}", encoding="utf-8")
            Path(f"{source}.meta").write_text('{"uuid":"light"}', encoding="utf-8")
    (project / "Staging").mkdir()
    (project / "Staging/Spare.material").write_text("{}", encoding="utf-8")
    return project


@pytest.mark.parametrize(("discover", "suffix"), [
    (iter_project_material_paths, "material"),
    (iter_project_mesh_paths, "obj"),
    (iter_project_pipeline_paths, "pipeline"),
    (iter_project_asset_paths, "png"),
])
def test_export_sources_exclude_ignored_subtrees_and_files(port, discover, suffix):
    found = [path for path in discover(port) if path.suffix == f".{suffix}"]
    assert found == [port / "Archive2" / "Models" / f"Signal.{suffix}"]


def test_ignore_overrides_never_shadow_an_available_shader(port):
    assert find_project_or_standard_shader(port, "Signal") == port / "Archive2/Models/Signal.shader"


def test_excluded_descriptors_do_not_create_duplicate_id_errors(port):
    diagnostics = []
    sprites = index_descriptor_sources(port, {"light"}, diagnostics, "*.sprite", "sprite")
    documents = _index_ui_sources(port, {"light"}, diagnostics)
    assert diagnostics == []
    assert sprites == {"light": port / "Archive2/Models/Signal.sprite"}
    assert documents == {"light": port / "Archive2/Models/Signal.uiscript"}


def test_preload_and_export_use_the_same_files(port, monkeypatch):
    from termin.default_assets import default_preloaders
    from termin.default_assets.resource_manager import DefaultResourceManager

    loaded = []
    processor = SimpleNamespace(extensions=[".obj"], priority=1, on_file_added=loaded.append)
    monkeypatch.setattr(DefaultResourceManager, "instance", lambda: object())
    monkeypatch.setattr(default_preloaders, "create_default_preloaders", lambda manager: [processor])
    preload_project_resources(port, "[TestBuild]")
    assert loaded == [str(port / "Archive2/Models/Signal.obj")]


def test_export_rejects_an_unowned_native_material_before_import(tmp_path: Path):
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.materials import TcMaterial
    from termin.project_build.runtime_package.materials import prepare_project_material_resources

    uuid = "orphan-project-material"
    (tmp_path / "Hull.material").write_text(
        json.dumps({"uuid": uuid, "shader": "BlinnPhong"}), encoding="utf-8",
    )
    DefaultResourceManager.shutdown_instance()
    initialize_project_build_runtime_state("[TestBuild]")
    try:
        orphan = TcMaterial.create("Existing", uuid)
        version = orphan.version
        diagnostics = []
        prepare_project_material_resources(tmp_path, {uuid: "Hull"}, diagnostics)
        assert len(diagnostics) == 1
        assert diagnostics[0].level == "error" and diagnostics[0].path == "Hull.material"
        assert f"native material '{uuid}' already exists without a catalog owner" in diagnostics[0].message
        assert orphan.version == version and TcMaterial.from_uuid(uuid)._same_record(orphan)
        assert DefaultResourceManager.instance().get_material_asset_by_uuid(uuid) is None
    finally:
        cleanup_project_build_runtime_state("[TestBuild]")


@pytest.mark.parametrize("synced", [False, True])
def test_preload_registers_each_standard_shader_once(tmp_path: Path, monkeypatch, synced: bool):
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.stdlib import stdlib_root, sync_stdlib

    if synced:
        sync_stdlib(tmp_path)
        shaders = sorted((tmp_path / "stdlib/shaders").glob("*.shader"))
    else:
        shaders = [stdlib_root() / "shaders/BlinnPhong.shader"]
    for name in ("Hull", "Deck"):
        (tmp_path / f"{name}.material").write_text(
            json.dumps({"uuid": f"test-build-{name}", "shader": "BlinnPhong"}), encoding="utf-8",
        )

    # A standalone export in the same process can leave SDK shaders resident.
    # Count registrations from a clean build, including the first SDK lookup.
    DefaultResourceManager.shutdown_instance()
    initialize_project_build_runtime_state("[TestBuild]")
    try:
        manager = DefaultResourceManager.instance()
        registrations = []
        register = manager.register_shader_asset

        def record(name, asset, source_path=None, uuid=None):
            registrations.append((asset.uuid, Path(source_path)))
            register(name, asset, source_path=source_path, uuid=uuid)

        monkeypatch.setattr(manager, "register_shader_asset", record)
        preload_project_resources(tmp_path, "[TestBuild]")
        assert sorted(registrations) == sorted(
            (json.loads(Path(f"{path}.meta").read_text(encoding="utf-8"))["uuid"], path)
            for path in shaders
        )
        for name in ("Hull", "Deck"):
            assert manager.get_material_asset_by_uuid(f"test-build-{name}").material.phase_count > 0
    finally:
        cleanup_project_build_runtime_state("[TestBuild]")
