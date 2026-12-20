"""Single-part, uncompressed scanline OpenEXR for linear render captures.

Layout: https://openexr.com/en/latest/OpenEXRFileLayout.html
"""

from __future__ import annotations

import logging
from io import BytesIO
from pathlib import Path
from struct import pack
from tempfile import TemporaryDirectory
from typing import BinaryIO

import numpy as np


def _attribute(name: bytes, kind: bytes, value: bytes) -> bytes:
    return name + b"\0" + kind + b"\0" + pack("<i", len(value)) + value


def _header(width: int, height: int, channels: int) -> bytes:
    # Channel type FLOAT (2), pLinear and reserved bytes zero, full resolution.
    channel = pack("<i4xii", 2, 1, 1)
    names = (b"B", b"G", b"R") if channels == 3 else (b"A", b"B", b"G", b"R")
    chlist = b"".join(name + b"\0" + channel for name in names) + b"\0"
    window = pack("<4i", 0, 0, width - 1, height - 1)
    return b"".join((
        pack("<II", 20000630, 2),  # Magic, version 2 with no feature flags.
        _attribute(b"channels", b"chlist", chlist),
        _attribute(b"compression", b"compression", b"\0"),
        _attribute(b"dataWindow", b"box2i", window),
        _attribute(b"displayWindow", b"box2i", window),
        _attribute(b"lineOrder", b"lineOrder", b"\0"),
        _attribute(b"pixelAspectRatio", b"float", pack("<f", 1.0)),
        _attribute(b"screenWindowCenter", b"v2f", pack("<ff", 0.0, 0.0)),
        _attribute(b"screenWindowWidth", b"float", pack("<f", 1.0)),
        b"\0",
    ))


def _pixels(data: np.ndarray) -> np.ndarray:
    array = np.asarray(data)
    if array.ndim != 3 or array.shape[2] not in (3, 4) or not array.shape[0] or not array.shape[1]:
        raise ValueError("EXR expects a non-empty (height, width, 3 or 4) array")
    if array.dtype.kind != "f" or array.dtype.itemsize not in (2, 4):
        raise TypeError(f"EXR expects float16 or float32 pixels, got {array.dtype}")
    height, width, channels = array.shape
    if height > 0x7FFFFFFF or width * channels * 4 > 0x7FFFFFFF:
        raise ValueError(f"EXR image height or scanline size exceeds int32: {width}x{height}")
    return array


def _write(stream: BinaryIO, pixels: np.ndarray) -> None:
    height, width, channels = pixels.shape
    header = _header(width, height, channels)
    stream.write(header)

    # Each 64-bit offset points to a chunk containing y, byte count and one row.
    row_bytes = width * channels * 4
    first = len(header) + 8 * height
    for y in range(height):
        stream.write(pack("<Q", first + y * (8 + row_bytes)))

    # EXR stores one plane per channel within each row, in alphabetical order.
    # Convert only the current row, including for strided RGB views of RGBA.
    for y, row in enumerate(pixels):
        stream.write(pack("<ii", y, row_bytes))
        stream.write(np.ascontiguousarray(row[:, ::-1].T, dtype="<f4"))


def encode_exr(data: np.ndarray) -> bytes:
    """Encode top-down linear RGB(A) float16/float32 as uncompressed FLOAT EXR."""
    stream = BytesIO()
    _write(stream, _pixels(data))
    return stream.getvalue()


def write_exr_file(path: str | Path, data: np.ndarray) -> None:
    """Write linear RGB(A) float16/float32 as FLOAT EXR, preserving alpha as supplied."""
    pixels = _pixels(data)
    destination = Path(path)
    try:
        # Keep an earlier capture intact if writing or closing the stream fails.
        with TemporaryDirectory(prefix=".termin-exr-", dir=destination.parent) as directory:
            staged = Path(directory) / "frame.exr"
            with staged.open("wb") as stream:
                _write(stream, pixels)
            staged.replace(destination)
    except OSError:
        logging.getLogger(__name__).exception("Failed to write EXR to %s", destination)
        raise
