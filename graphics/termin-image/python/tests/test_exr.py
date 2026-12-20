"""Exercise the RGB(A) EXR writer with and without a host image decoder."""

import shutil
import struct
import subprocess
from unittest.mock import patch

import numpy as np
import pytest

from termin.image import decode_rgba8, encode_exr, encode_png_rgba8, write_exr_file


@pytest.fixture
def pixels():
    # Deliberately asymmetric corners, zero-alpha color, negatives, highlights
    # and values that would change in a half-precision round trip.
    return np.array([
        [[-1.25, 0.42, 3.141592, 0.625], [0, 2.25, -0.5, 0], [1, 2, 3, 1]],
        [[2.8125, 0.002, 0.125, 1], [-1, 0.005, 1.42, 0.875], [1.003, 0.5, 3.125, 0.25]],
    ], dtype=np.float32)


@pytest.mark.parametrize("channels", [3, 4])
@pytest.mark.parametrize("dtype", [np.float16, np.float32, ">f4"])
def test_write_exr_round_trip_with_ffmpeg(tmp_path, pixels, channels, dtype):
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg is None:
        pytest.skip("Independent OpenEXR decode requires FFmpeg")
    source = pixels.astype(dtype)[::-1, :, :channels]
    path = tmp_path / "свет и тень.exr"
    write_exr_file(path, source)

    # FFmpeg raw float frames are planar G, B, R, (A). Preserve the decoder's
    # sample type and disable implicit pixel-format conversion.
    fmt = "gbrapf32le" if channels == 4 else "gbrpf32le"
    decoded = subprocess.run(
        [ffmpeg, "-v", "error", "-i", str(path), "-frames:v", "1",
         "-c:v", "rawvideo", "-pix_fmt", "+" + fmt, "-f", "rawvideo", "pipe:1"],
        capture_output=True, timeout=15,
    )
    assert decoded.returncode == 0, decoded.stderr
    planes = np.frombuffer(decoded.stdout, dtype="<f4").reshape(channels, *source.shape[:2])
    rgba = planes[[2, 0, 1, 3][:channels]].transpose(1, 2, 0)
    np.testing.assert_array_equal(rgba, source.astype(np.float32))


@pytest.mark.parametrize("channels", [3, 4])
def test_file_and_memory_preserve_scanlines(tmp_path, pixels, channels):
    source = pixels[:, :, :channels]
    original = source.copy()
    source.flags.writeable = False
    encoded = encode_exr(source)
    path = tmp_path / "frame.exr"
    path.write_bytes(b"old capture")
    write_exr_file(str(path), source)
    assert path.read_bytes() == encoded
    np.testing.assert_array_equal(source, original)
    assert struct.unpack_from("<II", encoded) == (20000630, 2)
    # Check the final row and its chunk header even without FFmpeg on the host.
    row = source[-1, :, ::-1].T.astype("<f4").tobytes()
    assert encoded.endswith(struct.pack("<ii", 1, len(row)) + row)


@pytest.mark.parametrize("shape", [(3,), (2, 3), (2, 3, 1), (2, 3, 5), (0, 1, 4), (1, 0, 3), (1, 2, 3, 4)])
def test_bad_shape_preserves_existing_file(tmp_path, shape):
    path = tmp_path / "frame.exr"
    path.write_bytes(b"old")
    with pytest.raises(ValueError, match="height, width"):
        write_exr_file(path, np.empty(shape, dtype=np.float32))
    assert path.read_bytes() == b"old"


@pytest.mark.parametrize("dtype", [np.uint8, np.int32, np.float64])
def test_rejects_unsupported_pixel_types(dtype):
    with pytest.raises(TypeError, match="float16 or float32"):
        encode_exr(np.zeros((1, 1, 4), dtype=dtype))


def test_write_error_cleans_up_and_reports_destination(tmp_path, pixels, caplog):
    directory = tmp_path / "not-a-file.exr"
    directory.mkdir()
    with pytest.raises(OSError):
        write_exr_file(directory, pixels)
    assert list(tmp_path.iterdir()) == [directory]
    assert directory.name in caplog.text
    with pytest.raises(FileNotFoundError):
        write_exr_file(tmp_path / "missing" / "frame.exr", pixels)


def test_interrupted_write_preserves_previous_capture(tmp_path, pixels):
    def interrupt(stream, data):
        stream.write(b"partial frame")
        raise OSError("disk full")

    path = tmp_path / "frame.exr"
    path.write_bytes(b"previous frame")
    with patch("termin.image._exr._write", interrupt), pytest.raises(OSError, match="disk full"):
        write_exr_file(path, pixels)
    assert path.read_bytes() == b"previous frame"
    assert list(tmp_path.iterdir()) == [path]


def test_png_path_still_encodes_rgba8():
    rgba = np.array([[[0, 64, 128, 77], [255, 128, 0, 250]]], dtype=np.uint8)
    np.testing.assert_array_equal(decode_rgba8(encode_png_rgba8(rgba)).to_numpy(), rgba)
