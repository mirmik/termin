import ast
from importlib.metadata import EntryPoint
from pathlib import Path

import pytest

from termin.default_assets.audio import asset_plugin as audio
from termin.default_assets.default_preloaders import create_default_preloaders
from termin.default_assets.mesh import asset_plugin as mesh
from termin.default_assets.navmesh import asset_plugin as navmesh
from termin.default_assets.voxels import asset_plugin as voxels
from termin_assets import AssetTypeRegistry, PluginPreLoader


DEFAULT_ASSET_PLUGIN_SETUP_FILES = (
    "engine/termin-default-assets/setup.py",
    "editor/termin-glb-adapters/setup.py",
    "engine/termin-prefab/setup.py",
)

EXPECTED_EXTENSIONS = {
    "animation_clip": {".tanim"},
    "audio_clip": {".flac", ".mp3", ".ogg", ".wav"},
    "glb": {".glb", ".gltf"},
    "material": {".material"},
    "mesh": {".obj", ".stl"},
    "navmesh": {".navmesh"},
    "pipeline": {".pipeline"},
    "prefab": {".prefab"},
    "shader": {".shader"},
    "sprite_asset": {".sprite"},
    "sprite_animation_clip": {".spriteclip"},
    "texture": {".jpeg", ".jpg", ".png", ".webp"},
    "tile_map_asset": {".tilemap"},
    "tile_set_asset": {".tileset"},
    "ui": {".uiscript"},
    "voxel_grid": {".voxels"},
}


def _checkout_entry_points():
    # The source overlay replaces modules but leaves the SDK's installed metadata intact.
    root = Path(__file__).resolve().parents[3]
    for path in DEFAULT_ASSET_PLUGIN_SETUP_FILES:
        tree = ast.parse((root / path).read_text(encoding="utf-8"), filename=path)
        groups = next(
            ast.literal_eval(k.value) for k in ast.walk(tree)
            if isinstance(k, ast.keyword) and k.arg == "entry_points"
        )
        for group in ("termin.asset_import_plugins", "termin.asset_runtime_plugins"):
            for spec in groups[group]:
                name, target = spec.split("=", 1)
                yield EntryPoint(name=name.strip(), value=target.strip(), group=group)


def test_default_plugins_match_checkout_factories(plugin_manager):
    registry = plugin_manager.asset_type_plugins
    registered = {
        "termin.asset_import_plugins": registry.get_import,
        "termin.asset_runtime_plugins": registry.get_runtime,
    }
    declared = {group: set() for group in registered}
    for entry in _checkout_entry_points():
        assert entry.name not in declared[entry.group], entry
        declared[entry.group].add(entry.name)
        plugin = entry.load()()
        assert plugin.type_id == entry.name, entry
        assert type(registered[entry.group](entry.name)) is type(plugin), entry
    for group, types in declared.items():
        assert EXPECTED_EXTENSIONS.keys() <= types, group
        assert "glsl" not in types


def test_default_plugins_route_each_extension_once(plugin_manager):
    registry = plugin_manager.asset_type_plugins
    preloaders = create_default_preloaders(plugin_manager)
    for type_id, extensions in EXPECTED_EXTENSIONS.items():
        plugin = registry.get_import(type_id)
        assert extensions <= plugin.extensions, type_id
        for ext in extensions:
            assert registry.get_for_extension(ext) == [plugin], ext
            matches = [p for p in preloaders if ext in p.extensions]
            assert len(matches) == 1, ext
            assert isinstance(matches[0], PluginPreLoader)
            assert matches[0].resource_type == type_id, ext
    assert registry.get_for_extension(".glsl") == []
    assert registry.get_import("glsl") is None
    assert registry.get_runtime("glsl") is None


@pytest.mark.parametrize(("type_id", "register_import", "register_runtime"), [
    ("audio_clip", audio.register_audio_clip_import_plugin, audio.register_audio_clip_runtime_plugin),
    ("mesh", mesh.register_mesh_import_plugin, mesh.register_mesh_runtime_plugin),
    ("navmesh", navmesh.register_navmesh_import_plugin, navmesh.register_navmesh_runtime_plugin),
    ("voxel_grid", voxels.register_voxel_grid_import_plugin, voxels.register_voxel_grid_runtime_plugin),
])
def test_explicit_plugin_registration(type_id, register_import, register_runtime):
    registry = AssetTypeRegistry()
    register_import(registry)
    register_runtime(registry)
    assert registry.get_runtime(type_id) is not None
    for ext in EXPECTED_EXTENSIONS[type_id]:
        assert registry.get_for_extension(ext.upper()) == [registry.get_import(type_id)], ext
