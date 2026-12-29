import numpy as np
import pytest

from termin.default_assets.render.texture_asset import TextureAsset
from termin.editor_core.material_texture_sources import MaterialTextureSourceCatalog
from termin.engine import SceneKey, SceneRole
from termin.render_framework import render_target_new


def _texture(manager, name, uuid, encoding, rgba):
    asset = TextureAsset.from_data(np.array([[rgba]], dtype=np.uint8), name=name, uuid=uuid, encoding=encoding)
    manager.register_texture_asset(name, asset)


@pytest.fixture
def textures(resource_manager):
    _texture(resource_manager, "brick", "brick-uuid", "srgb", [128, 128, 128, 64])
    _texture(resource_manager, "normal_map", "normal-uuid", "linear", [128, 128, 255, 64])
    return resource_manager


@pytest.fixture
def make_target(engine, request):
    def create(name, scene=None):
        handle = render_target_new(name)
        request.addfinalizer(handle.free)
        if scene is not None:
            handle.scene = scene
            engine.rendering_manager.register_managed_render_target(handle)
        return handle

    yield create
    for handle in engine.render_topology.managed_render_targets:
        engine.rendering_manager.unregister_managed_render_target(handle)


def test_choices_include_all_encodings_but_exclude_ambiguous_render_targets(engine, make_target, textures):
    scene = engine.scene_manager.create_scene(SceneKey("game", SceneRole.RUNTIME))
    panel = make_target("Panel", scene)
    catalog = MaterialTextureSourceCatalog(textures, scene_getter=lambda: scene, topology=engine.render_topology)
    assert [(item.tag, item.identifier) for item in catalog.choices("normal", expected_encoding="srgb")] == [
        ("default", ""), ("rt_color", "Panel"), ("rt_depth", "Panel"),
        ("file", "brick-uuid"), ("file", "normal-uuid"),
    ]
    with pytest.raises(ValueError, match="channel"):
        catalog.resolve_render_target("Panel", "unknown")

    # The topology checks uniqueness on registration, but a later rename can still collide.
    other = make_target("Other", scene)
    other.name = panel.name
    assert not catalog.has_render_target("Panel")
    assert not catalog.live_render_targets()
    assert catalog.resolve_render_target("Panel", "color") is None
    assert not any(item.tag.startswith("rt_") for item in catalog.choices())


def test_material_target_scope_survives_scene_switch_and_detach(engine, make_target, resource_manager):
    a, b = [engine.scene_manager.create_scene(SceneKey(name, SceneRole.RUNTIME)) for name in ("a", "b")]
    outside, first, second = make_target("Panel"), make_target("Panel", a), make_target("Panel", b)
    current = None
    catalog = MaterialTextureSourceCatalog(resource_manager, scene_getter=lambda: current, topology=engine.render_topology)
    assert not catalog.has_render_target("Panel")
    assert catalog.resolve_render_target("Panel", "color") is None

    current = b
    assert catalog.has_render_target("Panel")
    assert catalog.preview_pixels("rt_color", "Panel", "white") is None
    assert all(t.color_texture is None for t in (outside, first, second))
    second.ensure_textures()
    assert catalog.resolve_render_target("Panel", "color")._same_record(second.color_texture)
    assert catalog.resolve_render_target("Panel", "depth")._same_record(second.depth_texture)
    assert catalog.preview_pixels("rt_color", "Panel", "white") is None  # GPU-only attachment

    current = a
    assert catalog.resolve_render_target("Panel", "color") is None
    current = b
    engine.rendering_manager.unregister_managed_render_target(second)
    assert not catalog.has_render_target("Panel")
    assert catalog.resolve_render_target("Panel", "color") is None
    assert outside.color_texture is None and first.color_texture is None


def test_material_texture_file_previews_use_actual_asset_encoding(textures):
    catalog = MaterialTextureSourceCatalog(textures)
    srgb = catalog.preview_pixels("file", "brick-uuid", "white", "linear")
    linear = catalog.preview_pixels("file", "normal-uuid", "normal", "srgb")
    np.testing.assert_array_equal(srgb, [[[128, 128, 128, 64]]])
    np.testing.assert_array_equal(linear, [[[188, 188, 255, 64]]])
    source = textures.get_texture_asset_by_uuid("normal-uuid").texture_data
    np.testing.assert_array_equal(source.data, [[[128, 128, 255, 64]]])


def test_material_texture_sources_keep_duplicate_names_distinct_by_uuid(textures):
    _texture(textures, "brick", "other-brick-uuid", "srgb", [255, 0, 0, 255])
    catalog = MaterialTextureSourceCatalog(textures)
    bricks = [c for c in catalog.choices() if c.tag == "file" and c.label.startswith("brick")]
    assert [(c.label, c.identifier) for c in bricks] == [
        ("brick [brick-uu]", "brick-uuid"),
        ("brick [other-br]", "other-brick-uuid"),
    ]
    np.testing.assert_array_equal(
        catalog.preview_pixels("file", "other-brick-uuid", "white", "srgb"),
        [[[255, 0, 0, 255]]],
    )
