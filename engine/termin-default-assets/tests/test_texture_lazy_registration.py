import gc
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Event
from unittest.mock import patch
from uuid import uuid4

import numpy as np

from termin.image import decode_rgba8_file, encode_png_rgba8, write_png_rgba8_file
from termin.default_assets.render.resource_loading import LoadStatus, request
from termin.default_assets.render.texture_asset import TextureAsset
from termin.default_assets.resource_manager import DefaultResourceManager
from termin_assets import PreLoadResult, set_resource_manager_factory
from termin.graphics import (
    TcTexture, TextureFilter, tc_texture_ensure_loaded, tc_texture_get_all_info, tc_texture_is_loaded,
)


def test_texture_file_registration_declares_lazy_core_texture(tmp_path: Path) -> None:
    texture_path = tmp_path / "Grenade.png"
    pixels = np.zeros((2, 2, 4), dtype=np.uint8)
    pixels[:, :, 0] = 255
    pixels[:, :, 3] = 255
    write_png_rgba8_file(texture_path, pixels)

    rm = DefaultResourceManager()
    set_resource_manager_factory(lambda: rm)
    try:
        result = PreLoadResult(
            resource_type="texture",
            path=str(texture_path),
            content=None,
            uuid="lazy-texture-uuid",
            spec_data={
                "uuid": "lazy-texture-uuid",
                "filter": "nearest",
                "wrap": "repeat",
                "mipmaps": True,
            },
        )

        rm.register_file(result)

        asset = rm.get_texture_asset_by_uuid("lazy-texture-uuid")
        assert asset is not None
        assert not asset.is_loaded

        texture = TcTexture.from_uuid("lazy-texture-uuid")
        assert texture.is_valid
        wrapper = rm.get_texture(asset.name)
        assert wrapper.texture_data._same_record(texture)
        assert not asset.is_loaded
        assert not tc_texture_is_loaded(texture)

        assert tc_texture_ensure_loaded(texture)

        loaded = TcTexture.from_uuid("lazy-texture-uuid")
        assert loaded.is_valid
        assert loaded.width == 2
        assert loaded.height == 2
        assert loaded.min_filter == TextureFilter.NEAREST
        assert loaded.mag_filter == TextureFilter.NEAREST
        assert loaded.mip_filter == TextureFilter.NEAREST
        assert not loaded.clamp
        assert loaded.mipmap
        assert loaded.revision == 1
        assert wrapper.texture_data.revision == loaded.revision
        assert tc_texture_is_loaded(loaded)
        assert asset.is_loaded
    finally:
        set_resource_manager_factory(None)
        rm.clear_runtime_state()


def test_identical_procedural_textures_unregister_independently():
    pixels = np.full((2, 1, 4), 35, np.uint8)
    first = TextureAsset.from_data(pixels, encoding="linear", name="first")
    second = TextureAsset.from_data(pixels.copy(), encoding="linear", name="second")
    assert first.uuid != second.uuid
    manager = DefaultResourceManager()
    try:
        manager.register_texture_asset("first", first)
        manager.register_texture_asset("second", second)
        a = manager.get_texture_handle("first")
        b = manager.get_texture_handle("second")
        assert a.set_mipmap(True) and not b.mipmap
        assert a.set_data(np.zeros_like(pixels), 1, 2)
        manager.unregister_texture("first")
        assert not TcTexture.from_uuid(first.uuid).is_valid
        assert manager.get_texture_asset_by_uuid(second.uuid) is second
        assert TcTexture.from_uuid(second.uuid)._same_record(b)
        np.testing.assert_array_equal(b.data, pixels)
        shared = TextureAsset.from_data(np.zeros_like(pixels), encoding="linear", uuid=second.uuid)
        assert shared.texture_data._same_record(b) and not b.data.any()
    finally:
        manager.clear_runtime_state()


def test_catalog_unpublishes_only_its_generation_and_keeps_builtin_pins(tmp_path: Path):
    uuid = str(uuid4())
    source = tmp_path / "source.png"
    write_png_rgba8_file(source, np.full((2, 1, 4), 71, np.uint8))
    manager = DefaultResourceManager()
    manager.register_builtin_textures()
    builtin = manager.get_texture_handle("__white_1x1__")
    retired = TextureAsset(name="image", source_path=source, uuid=uuid)
    manager.register_texture_asset("image", retired)
    assert not retired.is_loaded
    gc.collect()
    assert next(t for t in tc_texture_get_all_info() if t["uuid"] == uuid)["ref_count"] == 1
    old = retired.texture_data
    assert old is not None
    manager.unregister_texture("image")
    assert retired.cached_data is None
    assert not TcTexture.from_uuid(uuid).is_valid
    assert old.is_valid and old.data[0, 0, 0] == 71
    fresh = TextureAsset(name="image", source_path=source, uuid=uuid)
    manager.register_texture_asset("image", fresh)
    current = manager.get_handle_by_uuid("tc_texture", uuid)
    assert not current._same_record(old)
    assert not retired.reload()
    assert manager.find_texture_name(old) is None
    assert manager.find_texture_name(current) == "image"
    assert not tc_texture_is_loaded(current)
    manager.clear_runtime_state()
    assert fresh.cached_data is None
    assert not TcTexture.from_uuid(uuid).is_valid
    assert TcTexture.white_1x1()._same_record(builtin)


def test_catalog_texture_load_and_reload_use_one_decoder_and_reject_sampler_edits(tmp_path: Path):
    source = tmp_path / "coordinated.png"
    write_png_rgba8_file(source, np.full((2, 1, 4), 71, np.uint8))
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    uuid = str(uuid4())
    spec = PreLoadResult(resource_type="texture", path=str(source), content=None, uuid=uuid, spec_data={"uuid": uuid})
    try:
        assert manager.register_file(spec)
        asset = manager.get_texture_asset_by_uuid(uuid)
        record = asset.cached_data
        entered, release = Event(), Event()

        def decode(path):
            image = decode_rgba8_file(path)
            entered.set()
            assert release.wait(10)
            return image

        with patch("termin.image.decode_rgba8_file", side_effect=decode) as decoder, ThreadPoolExecutor(1) as pool:
            loading = pool.submit(asset.ensure_loaded)
            try:
                assert entered.wait(5)
                pending = request(asset)
                assert pending.status == LoadStatus.PENDING
                assert asset.data is None and asset.texture_data is None
                assert not asset._load() and not tc_texture_ensure_loaded(record)
                assert decoder.call_count == 1
            finally:
                release.set()
            assert loading.result(timeout=5) and pending.wait() == LoadStatus.LOADED
            assert asset.texture_data is record and record.revision == 1
            previous = record.pinned()
            write_png_rgba8_file(source, np.full((2, 1, 4), 90, np.uint8))
            entered.clear()
            release.clear()
            reloading = pool.submit(manager.reload_file, spec)
            try:
                assert entered.wait(5)
                assert request(asset, reload=True).status == LoadStatus.PENDING
                assert asset.data is record and record.revision == previous.revision
                assert record.set_filters(TextureFilter.NEAREST, TextureFilter.NEAREST, TextureFilter.NEAREST)
            finally:
                release.set()
            assert not reloading.result(timeout=5)
            assert decoder.call_count == 2
        assert asset.is_loaded and asset.version == 0
        assert record.min_filter == TextureFilter.NEAREST
        assert record.revision == previous.revision + 1
        np.testing.assert_array_equal(record.data, previous.data)
        assert manager.reload_file(spec)
        assert asset.version == 1 and record.revision == previous.revision + 2
        assert record.data[0, 0, 0] == 90
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def test_sampler_change_during_file_decode_rejects_stale_reload(tmp_path: Path):
    source = tmp_path / "source.png"
    pixels = np.full((2, 1, 4), 71, np.uint8)
    write_png_rgba8_file(source, pixels)
    asset = TextureAsset.from_file(source)
    live = asset.texture_data
    held = live.pinned()
    write_png_rgba8_file(source, np.full((1, 2, 4), 98, np.uint8))
    decoding = Event()
    resume = Event()

    def decode(path):
        decoding.set()
        assert resume.wait(10)
        return decode_rgba8_file(path)

    with patch("termin.image.decode_rgba8_file", decode), ThreadPoolExecutor(1) as pool:
        result = pool.submit(asset.reload_with_spec, {"mipmaps": True, "wrap": "repeat"})
        try:
            assert decoding.wait(10)
            assert asset.wrap == "clamp" and not asset.mipmaps
            assert live.set_filters(TextureFilter.NEAREST, TextureFilter.NEAREST, TextureFilter.NEAREST)
        finally:
            resume.set()
        assert not result.result(timeout=10)
    assert live.version == held.version
    assert live.revision == held.revision + 1
    assert live.min_filter == TextureFilter.NEAREST and held.min_filter == TextureFilter.LINEAR
    assert not live.mipmap and not asset.mipmaps
    assert live.clamp and asset.wrap == "clamp"
    np.testing.assert_array_equal(live.data, pixels)
    assert asset.reload()
    assert live.revision == held.revision + 2
    assert live.data.shape == (1, 2, 4)
    np.testing.assert_array_equal(held.data, pixels)


def test_in_memory_reload_keeps_metadata_and_pixels_until_decode_succeeds():
    asset = TextureAsset.from_data(np.full((1, 2, 4), 35, np.uint8), encoding="linear")
    live = asset.texture_data
    before = live.pinned()
    settings = {"uuid": asset.uuid, "encoding": "srgb", "filter": "nearest", "mipmaps": True}

    assert not asset.load_from_content(b"broken", settings)
    assert live.revision == before.revision
    assert asset.encoding == "linear" and not asset.mipmaps
    assert asset.filter == "linear"
    assert asset.load_from_content(encode_png_rgba8(np.full((2, 1, 4), 187, np.uint8)), settings)
    assert live._same_record(asset.texture_data)
    assert live.revision == before.revision + 1
    assert asset.encoding == "srgb" and asset.mipmaps and live.mipmap
    assert asset.filter == "nearest" and live.min_filter == TextureFilter.NEAREST
    assert live.data[0, 0, 0] == 187 and before.data[0, 0, 0] == 35


def test_stale_file_reload_cannot_roll_back_winning_import_settings(tmp_path: Path):
    source = tmp_path / "source.png"
    write_png_rgba8_file(source, np.full((2, 1, 4), 71, np.uint8))
    asset = TextureAsset.from_file(source)
    held = asset.texture_data.pinned()
    decoded = Event()
    resume = Event()

    def decode(path):
        result = decode_rgba8_file(path)
        if not decoded.is_set():
            decoded.set()
            assert resume.wait(10)
        return result

    with patch("termin.image.decode_rgba8_file", decode), ThreadPoolExecutor(1) as pool:
        slower = pool.submit(asset.reload_with_spec, {"wrap": "repeat", "filter": "nearest"})
        try:
            assert decoded.wait(10)
            write_png_rgba8_file(source, np.full((1, 1, 4), 123, np.uint8))
            assert asset.reload_with_spec({"encoding": "linear", "mipmaps": True})
        finally:
            resume.set()
        assert not slower.result(timeout=10)

    live = asset.texture_data
    assert live.revision == held.revision + 1
    assert live.mipmap and asset.mipmaps and asset.encoding == "linear"
    assert asset.filter == "linear" and asset.wrap == "clamp"
    assert live.data[0, 0, 0] == 123 and held.data[0, 0, 0] == 71
