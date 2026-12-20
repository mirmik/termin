import numpy as np

from termin.render.texture_handle import get_normal_texture_handle, get_white_texture_handle
from termin.render.texture import Texture, get_normal_texture, get_white_texture
from termin.graphics import TcTexture


def test_texture_wrapper_is_independent_unless_sharing_is_requested() -> None:
    pixels = np.arange(8, dtype=np.uint8).reshape(1, 2, 4)
    a = Texture.from_data(pixels, 2, 1, "first.png")
    b = Texture.from_data(pixels.copy(), 2, 1, "second.png")
    assert a.asset.uuid != b.asset.uuid
    assert a.texture_data.source_path == "first.png"
    assert a.texture_data.set_clamp(True) and not b.texture_data.clamp
    shared = Texture.from_data(pixels, 2, 1, uuid=b.asset.uuid)
    assert shared.texture_data._same_record(b.texture_data)
    by_content = Texture.from_data(pixels, 2, 1, content_uuid=True)
    again = Texture.from_data(pixels.copy(), 2, 1, content_uuid=True)
    assert by_content.texture_data._same_record(again.texture_data)


def test_default_texture_helpers_return_tc_texture() -> None:
    white = get_white_texture_handle()
    white_srgb = get_white_texture_handle("srgb")
    normal = get_normal_texture_handle()

    assert isinstance(white, TcTexture)
    assert isinstance(normal, TcTexture)
    assert white.is_valid
    assert normal.is_valid
    assert white.uuid == "__white_1x1__"
    assert white_srgb.uuid == "__white_srgb_1x1__"
    assert white_srgb.uuid != white.uuid
    assert normal.uuid == "__normal_1x1__"
    _, pixels = normal.source_pixels()
    np.testing.assert_array_equal(np.frombuffer(pixels, dtype=np.float16), [0.5, 0.5, 1.0, 1.0])


def test_default_texture_helpers_keep_no_python_singletons() -> None:
    first_white_handle = get_white_texture_handle()
    second_white_handle = get_white_texture_handle()
    first_white = get_white_texture()
    second_white = get_white_texture()

    assert first_white_handle is not second_white_handle
    assert first_white is not second_white
    assert first_white_handle.uuid == second_white_handle.uuid == "__white_1x1__"
    assert first_white.texture_data is not second_white.texture_data
    assert first_white.texture_data.uuid == second_white.texture_data.uuid

    first_normal_handle = get_normal_texture_handle()
    second_normal_handle = get_normal_texture_handle()
    first_normal = get_normal_texture()
    second_normal = get_normal_texture()

    assert first_normal_handle is not second_normal_handle
    assert first_normal is not second_normal
    assert first_normal_handle.uuid == second_normal_handle.uuid == "__normal_1x1__"
    assert first_normal.texture_data is not second_normal.texture_data
    assert first_normal.texture_data.uuid == second_normal.texture_data.uuid
