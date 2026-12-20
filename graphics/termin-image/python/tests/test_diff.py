"""Array-level metrics, PNG decoding and input preservation."""

import os

import numpy as np
import pytest

from termin.image import compare_images, compare_png, decode_rgba8_file, write_png_rgba8_file


def test_identical_strided_rgb():
    image = np.arange(60, dtype=np.uint8).reshape(3, 5, 4)[::-1, ::2, :3]
    image.flags.writeable = False
    result = compare_images(image, image.copy())
    assert result.compared_pixels == 9
    assert result.changed_pixels == 0
    assert result.changed_fraction == result.max_delta == result.mean_absolute_error == 0
    assert result.changed_bounds is None
    assert not result.changed.any()
    assert not result.ignored.any()


def test_highlight_clipping_and_thresholds():
    reference = np.full((6, 8, 3), 192, dtype=np.uint8)
    actual = reference.copy()
    actual[1:3, 4:7] = 255
    actual[4, 1, 0] = 189
    actual[5, 0] = 0
    mask = np.zeros((6, 8), dtype=bool)
    mask[5] = True
    result = compare_images(reference, actual, mask=mask, tolerance=3)
    assert result.compared_pixels == 40
    assert result.changed_pixels == 6
    assert result.changed_fraction == 6 / 40
    assert result.max_delta == 63
    assert result.mean_absolute_error == (6 * 3 * 63 + 3) / (40 * 3)
    assert result.changed_bounds == (4, 1, 7, 3)
    assert result.pixel_delta[4, 1] == 3 and not result.changed[4, 1]
    assert result.pixel_delta[5, 0] == 0
    assert result.changed[1:3, 4:7].all()
    assert compare_images(reference, actual, mask=mask, tolerance=63).changed_pixels == 0
    # The script can reuse the per-pixel map to apply a stricter local rule.
    assert (result.pixel_delta[4] > 2).sum() == 1
    mask[:] = False
    assert result.ignored[5].all()
    for array in (result.ignored, result.pixel_delta, result.changed):
        assert not array.flags.writeable


def test_alpha_and_rgb_under_transparency():
    a = np.array([[[255, 0, 0, 0], [0, 0, 0, 255]]], dtype=np.uint8)
    b = np.zeros_like(a)
    rgba = compare_images(a, b)
    assert rgba.changed_pixels == 2 and rgba.max_delta == 255
    assert rgba.mean_absolute_error == 510 / 8
    rgb = compare_images(a, b, include_alpha=False)
    assert rgb.mean_absolute_error == 255 / 6
    np.testing.assert_array_equal(rgb.pixel_delta, [[255, 0]])
    assert rgb.changed_bounds == (0, 0, 1, 1)


def test_compare_files_and_mask_colors(tmp_path):
    a, b, mask = [tmp_path / name for name in ("a.png", "b.png", "ignore.png")]
    reference = np.full((1, 4, 4), 255, dtype=np.uint8)
    actual = reference.copy()
    actual[0, :3, 0] = [230, 0, 240]
    write_png_rgba8_file(a, reference)
    write_png_rgba8_file(b, actual)
    write_png_rgba8_file(mask, [[[0, 0, 0, 255], [255, 255, 255, 255], [255, 255, 255, 0], [0, 1, 0, 1]]])
    saved = [path.read_bytes() for path in (a, b, mask)]
    out = tmp_path / "diff" / "changes.png"
    diff = compare_png(a, b, mask=mask, output=out, tolerance=15)
    np.testing.assert_array_equal(diff.ignored, [[False, True, False, True]])
    assert diff.compared_pixels == 2 and diff.changed_pixels == 1
    assert diff.changed_bounds == (0, 0, 1, 1)
    assert diff.max_delta == 25
    assert diff.mean_absolute_error == 40 / 8
    view = decode_rgba8_file(out).to_numpy()
    np.testing.assert_array_equal(view, diff.to_rgba8(reference))
    np.testing.assert_array_equal(view[0, 0], [255, 25, 32, 255])
    np.testing.assert_array_equal(view[0, 1], [42, 72, 116, 255])
    assert view[0, 2, 0] == view[0, 2, 1] == view[0, 2, 2]
    for path in (a, b, mask, tmp_path / "nested" / ".." / a.name):
        with pytest.raises(ValueError, match="overwrite"):
            compare_png(a, b, mask=mask, output=path)
    assert [path.read_bytes() for path in (a, b, mask)] == saved


def test_hard_link_to_reference_cannot_be_output(tmp_path):
    path = tmp_path / "baseline.png"
    write_png_rgba8_file(path, [[[125, 0, 0, 255]]])
    other = tmp_path / "alias.png"
    try:
        os.link(path, other)
    except OSError as error:
        pytest.skip(f"Hard links unavailable: {error}")
    with pytest.raises(ValueError, match="overwrite"):
        compare_png(path, path, output=other)


@pytest.mark.parametrize("value", [-1, 256, True, 1.5])
def test_bad_tolerance(value):
    src = np.zeros((1, 1, 3), dtype=np.uint8)
    with pytest.raises(ValueError, match="tolerance"):
        compare_images(src, src, tolerance=value)


def test_bad_inputs():
    src = np.zeros((3, 2, 4), dtype=np.uint8)
    with pytest.raises(ValueError, match="shapes differ"):
        compare_images(src, src[:2])
    with pytest.raises(ValueError, match="non-empty"):
        compare_images(src[:0], src)
    with pytest.raises(TypeError, match="uint8"):
        compare_images(src.astype(np.float32), src)
    with pytest.raises(TypeError, match="boolean"):
        compare_images(src, src, mask=src[..., 0])
    with pytest.raises(ValueError, match="Mask shape"):
        compare_images(src, src, mask=np.zeros((2, 3), dtype=bool))
    with pytest.raises(ValueError, match="every pixel"):
        compare_images(src, src, mask=np.ones((3, 2), dtype=bool))
