from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Any

import numpy as np
from termin_nanobind.runtime import preload_sdk_libs

from ._diff import ImageDiff, compare_images
from ._exr import encode_exr as encode_exr, write_exr_file as write_exr_file

preload_sdk_libs("termin_image")

from termin.image._image_native import decode_rgba8 as _decode_rgba8_native
from termin.image._image_native import encode_png_rgba8 as _encode_png_rgba8_native
from termin.image._image_native import supported_rgba8_extensions as _supported_rgba8_extensions_native


SUPPORTED_RGBA8_EXTENSIONS = frozenset(_supported_rgba8_extensions_native())


@dataclass(frozen=True)
class DecodedImage:
    width: int
    height: int
    channels: int
    format: str
    data: bytes

    def to_numpy(self, *, copy: bool = True) -> np.ndarray:
        array = np.frombuffer(self.data, dtype=np.uint8).reshape((self.height, self.width, self.channels))
        if copy:
            return np.ascontiguousarray(array.copy())
        return array


def decode_rgba8(content: bytes | bytearray | memoryview, source_hint: str = "") -> DecodedImage:
    result = _decode_rgba8_native(content, source_hint)
    return DecodedImage(
        width=int(result["width"]),
        height=int(result["height"]),
        channels=int(result["channels"]),
        format=str(result["format"]),
        data=bytes(result["data"]),
    )


def decode_rgba8_file(path: str | Path) -> DecodedImage:
    image_path = Path(path)
    return decode_rgba8(image_path.read_bytes(), str(image_path))


def _rgba8_bytes(data: Any) -> tuple[bytes, int, int]:
    array = np.asarray(data, dtype=np.uint8)
    if array.ndim != 3 or array.shape[2] != 4:
        raise ValueError("PNG encode expects an array shaped (height, width, 4)")
    contiguous = np.ascontiguousarray(array)
    height, width = contiguous.shape[:2]
    return contiguous.tobytes(), int(width), int(height)


def encode_png_rgba8(data: Any) -> bytes:
    raw, width, height = _rgba8_bytes(data)
    return bytes(_encode_png_rgba8_native(raw, width, height))


def write_png_rgba8_file(path: str | Path, data: Any) -> None:
    Path(path).write_bytes(encode_png_rgba8(data))


def _read_png(path: str | Path) -> np.ndarray:
    image = decode_rgba8_file(path)
    if image.format != "png":
        raise ValueError(f"{path}: expected PNG, got {image.format}")
    return image.to_numpy(copy=False)


def compare_png(
    reference: str | Path,
    actual: str | Path,
    *,
    mask: str | Path | None = None,
    tolerance: int = 0,
    include_alpha: bool = True,
    output: str | Path | None = None,
) -> ImageDiff:
    """Compare two saved PNGs and optionally write a highlighted copy of the reference.

    A mask pixel excludes the sample if its alpha and at least one RGB channel are nonzero.
    """
    before = _read_png(reference)
    after = _read_png(actual)
    ignored = None
    if mask is not None:
        pixels = _read_png(mask)
        ignored = (pixels[..., 3] != 0) & pixels[..., :3].any(axis=2)
    result = compare_images(before, after, mask=ignored, tolerance=tolerance, include_alpha=include_alpha)
    if output is not None:
        path = Path(output)
        # A missing parent followed by ".." can become an alias of the baseline
        # only after the parent has been created.
        path.parent.mkdir(parents=True, exist_ok=True)
        if path.exists() and any(path.samefile(src) for src in (reference, actual, mask) if src is not None):
            raise ValueError(f"Diff output would overwrite an input image: {path}")
        write_png_rgba8_file(path, result.to_rgba8(before))
    return result
