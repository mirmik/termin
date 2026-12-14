import gc
from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
from uuid import uuid4

import numpy as np
import pytest
from termin.graphics import (
    TcTexture, TextureAddress, TextureEncoding, TextureFilter,
    tc_texture_declare, tc_texture_get_all_info, tc_texture_is_loaded,
)


@pytest.mark.parametrize("channels", [1, 2, 3, 4])
def test_texture_payload_round_trip(channels):
    pixels = np.arange(6 * channels, dtype=np.uint8).reshape(2, 3, channels)
    texture = TcTexture.from_data(pixels, 3, 2, channels, flip_y=False)
    assert texture.is_valid
    assert texture.channels == channels
    assert texture.data_size == pixels.nbytes
    storage, raw = texture.source_pixels()
    assert isinstance(storage, int) and raw == pixels.tobytes()
    np.testing.assert_array_equal(texture.data, pixels)
    uploaded, extent = texture.get_upload_data()
    assert extent == (3, 2)
    np.testing.assert_array_equal(uploaded, pixels)


@pytest.mark.parametrize(
    "size,width,height,channels",
    [(2, 1, 1, 3), (4, 1, 1, 3), (0, 0, 1, 3), (0, 1, 0, 3),
     (3, 1, 1, 0), (5, 1, 1, 5), (3, 2**32 - 1, 2**32 - 1, 4)],
)
def test_invalid_texture_payload_is_rejected(size, width, height, channels):
    with pytest.raises(ValueError, match="buffer size"):
        TcTexture.from_data(np.zeros(size, dtype=np.uint8), width, height, channels)


def test_short_update_does_not_damage_existing_texture():
    pixels = np.array([[[10, 20, 30]]], dtype=np.uint8)
    texture = TcTexture.from_data(pixels, 1, 1, 3, uuid="payload-update-test")
    version = texture.version
    with pytest.raises(ValueError, match="buffer size"):
        TcTexture.from_data(np.zeros(2, dtype=np.uint8), 1, 1, 3, uuid=texture.uuid)
    assert texture.version == version
    np.testing.assert_array_equal(texture.data, pixels)


def _texture_info(uuid):
    gc.collect()
    return [entry for entry in tc_texture_get_all_info() if entry["uuid"] == uuid]


def test_declaration_and_temporary_wrappers_release_their_own_reference():
    uuid = str(uuid4())
    owner = tc_texture_declare(uuid, "lazy")
    assert owner.is_valid and not tc_texture_is_loaded(owner)
    assert not owner.pinned().is_valid
    assert _texture_info(uuid)[0]["ref_count"] == 1
    other = tc_texture_declare(uuid, "lazy")
    assert other._same_record(owner)
    assert _texture_info(uuid)[0]["ref_count"] == 2
    for _ in range(10):
        assert TcTexture.from_uuid(uuid)._same_record(owner)
    del other
    assert _texture_info(uuid)[0]["ref_count"] == 1
    del owner
    assert _texture_info(uuid) == []
    assert not TcTexture.from_uuid(uuid).is_valid


def test_pinned_texture_keeps_pixels_and_sampler_after_reload_and_uuid_reuse():
    uuid = str(uuid4())
    pixels = np.arange(24, dtype=np.uint8).reshape((2, 3, 4))
    owner = tc_texture_declare(uuid, "first")
    assert owner.publish(0, pixels, 3, 2, flip_y=False, transpose=True, name="first",
                         encoding=TextureEncoding.SRGB, mipmap=True,
                         filters=(TextureFilter.NEAREST,) * 3, wraps=(TextureAddress.CLAMP_TO_EDGE,) * 3)
    first = owner.pinned()
    assert first.is_pinned and first.revision == 1
    assert _texture_info(uuid)[0]["ref_count"] == 1
    data = first.data
    upload, size = first.get_upload_data()
    assert size == (2, 3)
    assert owner.set_filters(TextureFilter.LINEAR, TextureFilter.LINEAR, TextureFilter.LINEAR)
    assert owner.version == first.version
    assert owner.revision == first.revision + 1
    replacement = np.full((1, 2, 3), 91, np.uint8)
    assert not owner.publish(first.revision, replacement, 2, 1, 3)
    assert owner.min_filter == TextureFilter.LINEAR
    assert owner.publish(owner.revision, replacement, 2, 1, 3, name="second")
    assert owner.name == "second" and not owner.mipmap
    np.testing.assert_array_equal(owner.data, replacement)
    assert owner._unpublish()
    assert not TcTexture.from_uuid(uuid).is_valid
    assert not owner.publish(owner.revision, replacement, 2, 1, 3)
    del owner
    assert _texture_info(uuid) == []
    live = TcTexture.from_data(replacement, 2, 1, 3, uuid=uuid)
    assert not live._same_record(first)
    assert live._image_key != first._image_key
    assert first.is_valid and tc_texture_is_loaded(first)
    assert first.name == "first" and first.uuid == uuid
    assert first.encoding == TextureEncoding.SRGB and first.mipmap and first.clamp
    assert first.min_filter == TextureFilter.NEAREST
    assert first.source_pixels()[1] == pixels.tobytes()
    with pytest.raises(ValueError, match="pinned"):
        first.publish(first.revision, replacement, 2, 1, 3)
    del first
    gc.collect()
    np.testing.assert_array_equal(data, pixels)
    np.testing.assert_array_equal(upload, pixels.transpose(1, 0, 2))
    np.testing.assert_array_equal(live.data, replacement)


def test_concurrent_numpy_copies_use_one_shape_and_one_payload():
    first = np.full((2, 1, 4), 31, np.uint8)
    second = np.full((1, 3, 3), 91, np.uint8)
    texture = TcTexture.from_data(first, 1, 2, 4, uuid=str(uuid4()))
    gate = Barrier(3, timeout=10)

    def read():
        for _ in range(48):
            gate.wait()
            pixels = texture.data
            upload, size = texture.get_upload_data()
            for value in (pixels, upload):
                if value.shape == first.shape:
                    np.testing.assert_array_equal(value, first)
                else:
                    np.testing.assert_array_equal(value, second)
            assert size == (upload.shape[1], upload.shape[0])
            gate.wait()

    with ThreadPoolExecutor(2) as pool:
        readers = [pool.submit(read) for _ in range(2)]
        for frame in range(48):
            pixels = first if frame % 2 else second
            h, w, c = pixels.shape
            gate.wait()
            assert texture.publish(texture.revision, pixels, w, h, c)
            gate.wait()
        for reader in readers:
            reader.result()
