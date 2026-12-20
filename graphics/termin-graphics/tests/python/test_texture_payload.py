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


def test_identical_pixels_have_independent_records_by_default():
    pixels = np.arange(16, dtype=np.uint8).reshape(2, 2, 4)
    owner = TcTexture.from_data(pixels, 2, 2, name="first", source_path="first.png")
    twin = TcTexture.from_data(pixels.copy(), 2, 2, name="first", source_path="first.png")
    assert owner.uuid != twin.uuid and not owner._same_record(twin)
    assert owner.set_clamp(True) and owner.set_mipmap(True)
    previous = owner.pinned()
    other = TcTexture.from_data(pixels.copy(), 2, 2, name="other", source_path="other.png")
    assert owner.revision == previous.revision
    assert owner.name == "first" and owner.source_path == "first.png"
    assert owner.mipmap and owner.clamp
    assert not twin.mipmap and not twin.clamp
    assert not other._same_record(owner) and other.source_path == "other.png"
    assert owner.set_data(np.zeros_like(pixels), 2, 2)
    for unchanged in (other, twin, previous):
        np.testing.assert_array_equal(unchanged.data, pixels)


def test_opt_in_content_identity_and_explicit_uuid_reimport():
    pixels = np.arange(12, dtype=np.uint8).reshape(2, 2, 3)
    owner = TcTexture.from_data(pixels, 2, 2, 3, content_uuid=True)
    original = owner.pinned()
    shared = TcTexture.from_data(pixels.copy(), 2, 2, 3, content_uuid=True, name="shared", mipmap=True)
    assert shared._same_record(owner)
    assert owner.mipmap and owner.name == "shared" and not original.mipmap
    srgb = TcTexture.from_data(pixels, 2, 2, 3, content_uuid=True, encoding=TextureEncoding.SRGB)
    assert not srgb._same_record(owner)
    replacement = TcTexture.from_data(np.zeros_like(pixels), 2, 2, 3, uuid=owner.uuid)
    assert replacement._same_record(shared) and not owner.mipmap
    assert not owner.data.any()
    np.testing.assert_array_equal(original.data, pixels)
    with pytest.raises(ValueError, match="mutually exclusive"):
        TcTexture.from_data(pixels, 2, 2, 3, uuid=owner.uuid, content_uuid=True)
    assert not owner.data.any()


def test_create_edit_and_fill_cpu_texture_without_loading_catalog_declarations():
    uid = str(uuid4())
    declared = tc_texture_declare(uid, "lazy")
    assert not TcTexture.create(uid).is_valid
    assert TcTexture.get_or_create(uid)._same_record(declared)
    assert not tc_texture_is_loaded(declared) and not declared.revision

    owner = TcTexture.create()
    assert owner.is_valid and owner.data is None
    assert owner.set_clamp(True) and owner.set_mipmap(True)
    other = TcTexture.from_uuid(owner.uuid)
    before = owner.pinned()
    pixels = np.full((2, 3, 4), 71, np.uint8)
    assert owner.set_data(pixels, 3, 2)
    assert before.data is None
    assert other.mipmap and other.clamp
    np.testing.assert_array_equal(other.data, pixels)
    assert not tc_texture_is_loaded(declared)

    # A caller explicitly supplying pixels may fill a cold record directly.
    assert declared.set_data(pixels, 3, 2)
    assert tc_texture_is_loaded(declared) and declared.revision == 1
    assert declared.name == "lazy"


def test_set_data_replaces_only_pixels_and_preserves_a_pinned_reader():
    pixels = np.arange(16, dtype=np.uint8).reshape(2, 2, 4)
    owner = TcTexture.from_data(
        pixels, 2, 2, flip_x=True, flip_y=False, transpose=True, name="probe", source_path="probe.png",
        encoding=TextureEncoding.SRGB, mipmap=True,
        filters=(TextureFilter.NEAREST, TextureFilter.LINEAR, TextureFilter.NEAREST),
        wraps=(TextureAddress.CLAMP_TO_EDGE, TextureAddress.REPEAT, TextureAddress.MIRRORED_REPEAT),
    )
    other = TcTexture.from_uuid(owner.uuid)
    before = other.pinned()
    replacement = np.full((1, 3, 3), 91, np.uint8)
    assert owner.set_data(replacement, 3, 1, 3)
    for current in (owner, other):
        assert current.version == before.version + 1 and current.revision == before.revision + 1
        assert current.name == "probe" and current.source_path == "probe.png"
        assert current.encoding == TextureEncoding.SRGB and current.mipmap
        assert current.flip_x and not current.flip_y and current.transpose
        assert (current.min_filter, current.mag_filter, current.mip_filter) == (
            TextureFilter.NEAREST, TextureFilter.LINEAR, TextureFilter.NEAREST,
        )
        assert (current.address_u, current.address_v, current.address_w) == (
            TextureAddress.CLAMP_TO_EDGE, TextureAddress.REPEAT, TextureAddress.MIRRORED_REPEAT,
        )
        np.testing.assert_array_equal(current.data, replacement)
    np.testing.assert_array_equal(before.data, pixels)


def test_set_data_rejections_preserve_current_and_pinned_pixels():
    pixels = np.arange(16, dtype=np.uint8).reshape(2, 2, 4)
    owner = TcTexture.from_data(pixels, 2, 2, encoding=TextureEncoding.SRGB)
    before = owner.pinned()
    for width, height, channels in ((0, 1, 4), (2, 2, 5), (1, 1, 4), (3, 2, 4)):
        with pytest.raises(ValueError, match="buffer size"):
            owner.set_data(pixels, width, height, channels)
    for invalid in (pixels.astype(np.float32), pixels[:, ::-1]):
        with pytest.raises(TypeError):
            owner.set_data(invalid, 2, 2)
    assert not owner.set_data(np.zeros(4, np.uint8), 2, 2, 1)  # R8 cannot be sRGB.
    assert not before.set_data(np.zeros_like(pixels), 2, 2)
    assert owner.revision == before.revision
    np.testing.assert_array_equal(owner.data, pixels)
    np.testing.assert_array_equal(before.data, pixels)
    builtin = TcTexture.white_1x1()
    revision = builtin.revision
    assert not builtin.set_data(pixels, 2, 2)
    assert builtin.revision == revision and builtin.width == 1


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


def test_texture_draft_copies_input_and_checks_generation_and_revision_at_commit():
    uuid = str(uuid4())
    owner = tc_texture_declare(uuid, "staged")
    pixels = np.arange(24, dtype=np.uint8).reshape((2, 3, 4))
    original = pixels.copy()
    draft = owner.prepare(0, pixels, 3, 2, mipmap=True)
    pixels.fill(1)
    assert not tc_texture_is_loaded(owner)
    assert draft.commit()
    assert _texture_info(uuid)[0]["memory_bytes"] == original.nbytes + 4
    np.testing.assert_array_equal(owner.data, original)
    with pytest.raises(RuntimeError, match="already consumed"):
        draft.commit()
    stale = owner.prepare(owner.revision, pixels, 3, 2)
    assert owner.set_filters(TextureFilter.NEAREST, TextureFilter.NEAREST, TextureFilter.NEAREST)
    assert not stale.commit()
    np.testing.assert_array_equal(owner.data, original)
    retired = owner.prepare(owner.revision, pixels, 3, 2)
    assert owner._unpublish()
    replacement = tc_texture_declare(uuid, "replacement")
    assert not retired.commit()
    assert not tc_texture_is_loaded(replacement)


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
