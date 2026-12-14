from types import SimpleNamespace

import numpy as np
import pytest

from termin.editor_core.material_texture_sources import MaterialTextureSourceCatalog
from termin.graphics import TextureEncoding


class _Texture:
    def __init__(self, data, encoding):
        self.data = data
        self.encoding = TextureEncoding.SRGB if encoding == "srgb" else TextureEncoding.LINEAR

    def pinned(self):
        return self


class _Resources:
    def __init__(self):
        self.pixels = {
            "brick": np.array([[[128, 128, 128, 64]]], dtype=np.uint8),
            "normal_map": np.array([[[128, 128, 255, 64]]], dtype=np.uint8),
        }
        self.assets = tuple(
            SimpleNamespace(
                name=name,
                uuid=uuid,
                encoding=encoding,
                texture_data=_Texture(self.pixels[name], encoding),
            )
            for name, uuid, encoding in (
                ("brick", "brick-uuid", "srgb"),
                ("normal_map", "normal-uuid", "linear"),
            )
        )

    def iter_runtime_assets(self, type_id):
        assert type_id == "texture"
        return self.assets

    def get_texture_asset_by_uuid(self, uuid):
        return next((asset for asset in self.assets if asset.uuid == uuid), None)


class _RenderTarget:
    alive = True
    kind = "texture_2d"
    name = "MainRT"
    color_texture = object()
    depth_texture = object()

    def ensure_textures(self) -> None:
        raise AssertionError("inspector previews must leave attachments alone")


def test_material_texture_sources_merge_defaults_render_targets_and_files(monkeypatch):
    target = _RenderTarget()
    scene = SimpleNamespace(is_alive=lambda: True, render_target_configs=[])
    monkeypatch.setattr("termin.render.scene_render_mount", lambda s: s)
    catalog = MaterialTextureSourceCatalog(
        _Resources(),
        scene_getter=lambda: scene,
        topology=SimpleNamespace(render_targets=lambda s: [target] if s is scene else []),
    )

    choices = catalog.choices("normal", expected_encoding="srgb")

    assert [(choice.tag, choice.identifier) for choice in choices] == [
        ("default", ""),
        ("rt_color", "MainRT"),
        ("rt_depth", "MainRT"),
        ("file", "brick-uuid"),
        ("file", "normal-uuid"),
    ]
    assert catalog.resolve_render_target("MainRT", "color") is target.color_texture
    assert catalog.resolve_render_target("MainRT", "depth") is target.depth_texture


def test_material_target_preview_and_selection_reject_ambiguous_names(monkeypatch):
    scene = SimpleNamespace(is_alive=lambda: True, render_target_configs=[])
    monkeypatch.setattr("termin.render.scene_render_mount", lambda s: s)
    first, second = _RenderTarget(), _RenderTarget()
    targets = [first, second]
    catalog = MaterialTextureSourceCatalog(
        _Resources(), scene_getter=lambda: scene,
        topology=SimpleNamespace(render_targets=lambda _: targets),
    )
    assert not catalog.has_render_target("MainRT")
    assert not catalog.live_render_targets()
    assert catalog.resolve_render_target("MainRT", "color") is None
    assert not any(item.tag.startswith("rt_") for item in catalog.choices())
    targets.pop()
    first.color_texture = _Texture(np.array([[[1, 2, 3, 4]]], dtype=np.uint8), "srgb")
    assert catalog.preview_pixels("rt_color", "MainRT", "white") is first.color_texture.data
    with pytest.raises(ValueError, match="channel"):
        catalog.resolve_render_target("MainRT", "unknown")


def test_material_target_scope_survives_scene_switch_and_detach():
    from termin.engine import EngineCore, SceneKey, SceneRole
    from termin.render_framework import render_target_new

    engine = EngineCore()
    keys = [SceneKey(name, SceneRole.RUNTIME) for name in ("source-a", "source-b")]
    a, b = [engine.scene_manager.create_scene(key) for key in keys]
    outside, first, second = [render_target_new("Panel") for _ in range(3)]
    first.scene, second.scene = a, b
    current = None
    catalog = MaterialTextureSourceCatalog(
        _Resources(), scene_getter=lambda: current, topology=engine.render_topology,
    )
    try:
        engine.rendering_manager.register_managed_render_target(first)
        engine.rendering_manager.register_managed_render_target(second)
        assert not catalog.has_render_target("Panel")
        assert catalog.resolve_render_target("Panel", "color") is None
        current = b
        assert catalog.has_render_target("Panel")
        assert catalog.preview_pixels("rt_color", "Panel", "white") is None
        assert all(t.color_texture is None for t in (outside, first, second))
        second.ensure_textures()
        assert catalog.resolve_render_target("Panel", "color")._same_record(second.color_texture)
        assert catalog.resolve_render_target("Panel", "depth")._same_record(second.depth_texture)
        current = a
        assert catalog.resolve_render_target("Panel", "color") is None
        assert first.color_texture is None
        current = b
        engine.rendering_manager.unregister_managed_render_target(second)
        assert not catalog.has_render_target("Panel")
        assert catalog.resolve_render_target("Panel", "color") is None
        assert outside.color_texture is None and first.color_texture is None
    finally:
        for target in tuple(engine.render_topology.managed_render_targets):
            engine.rendering_manager.unregister_managed_render_target(target)
        for target in (outside, first, second):
            target.free()
        for key in keys:
            engine.scene_manager.close_scene(key)


def test_material_texture_file_previews_use_actual_asset_encoding():
    resources = _Resources()
    catalog = MaterialTextureSourceCatalog(resources)

    srgb_preview = catalog.preview_pixels("file", "brick-uuid", "white", "linear")
    linear_preview = catalog.preview_pixels("file", "normal-uuid", "normal", "srgb")

    assert srgb_preview is resources.pixels["brick"]
    np.testing.assert_array_equal(
        linear_preview,
        np.array([[[188, 188, 255, 64]]], dtype=np.uint8),
    )
    np.testing.assert_array_equal(
        resources.pixels["normal_map"],
        np.array([[[128, 128, 255, 64]]], dtype=np.uint8),
    )


def test_material_texture_sources_keep_duplicate_names_distinct_by_uuid():
    resources = _Resources()
    duplicate_pixels = np.array([[[255, 0, 0, 255]]], dtype=np.uint8)
    resources.assets += (
        SimpleNamespace(
            name="brick",
            uuid="other-brick-uuid",
            encoding="srgb",
            texture_data=_Texture(duplicate_pixels, "srgb"),
        ),
    )
    catalog = MaterialTextureSourceCatalog(resources)

    choices = catalog.choices()

    brick_choices = [choice for choice in choices if choice.tag == "file" and choice.label.startswith("brick")]
    assert [(choice.label, choice.identifier) for choice in brick_choices] == [
        ("brick [brick-uu]", "brick-uuid"),
        ("brick [other-br]", "other-brick-uuid"),
    ]
    np.testing.assert_array_equal(
        catalog.preview_pixels("file", "other-brick-uuid", "white", "srgb"),
        duplicate_pixels,
    )
