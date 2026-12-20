"""Pixel comparisons in decoded 8-bit channel values, independent of the renderer."""

from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np


@dataclass(frozen=True, eq=False)
class ImageDiff:
    """Measurements and top-down (height, width) maps, with excluded deltas zeroed."""

    pixel_delta: np.ndarray = field(repr=False)
    ignored: np.ndarray = field(repr=False)
    changed: np.ndarray = field(repr=False)
    compared_pixels: int
    changed_pixels: int
    max_delta: int
    mean_absolute_error: float

    @property
    def changed_fraction(self) -> float:
        return self.changed_pixels / self.compared_pixels

    @property
    def changed_bounds(self) -> tuple[int, int, int, int] | None:
        """Half-open (left, top, right, bottom) enclosing all changes above tolerance."""
        if not self.changed_pixels:
            return None
        rows = np.flatnonzero(self.changed.any(axis=1))
        cols = np.flatnonzero(self.changed.any(axis=0))
        return int(cols[0]), int(rows[0]), int(cols[-1]) + 1, int(rows[-1]) + 1

    def to_rgba8(self, background: np.ndarray | None = None) -> np.ndarray:
        """Highlight changes in red to yellow and excluded regions in blue."""
        image = np.empty((*self.changed.shape, 4), dtype=np.uint8)
        image[..., 3] = 255
        if background is None:
            image[..., :3] = 16
        else:
            rgb = _pixels(background, "background")[..., :3]
            if rgb.shape[:2] != self.changed.shape:
                raise ValueError("Background and comparison dimensions differ")
            gray = rgb.sum(axis=2, dtype=np.uint16) // 12 + 16
            image[..., :3] = gray[..., None]
        image[self.ignored, :3] = (42, 72, 116)
        image[self.changed, :3] = (255, 0, 32)
        image[..., 1][self.changed] = self.pixel_delta[self.changed]
        return image


def _pixels(data: np.ndarray, name: str) -> np.ndarray:
    array = np.asarray(data)
    if array.ndim != 3 or array.shape[2] not in (3, 4) or not array.size:
        raise ValueError(f"{name} must be a non-empty RGB or RGBA image, got {array.shape}")
    if array.dtype != np.uint8:
        raise TypeError(f"{name} must have uint8 channels, got {array.dtype}")
    return array


def compare_images(
    reference: np.ndarray,
    actual: np.ndarray,
    *,
    mask: np.ndarray | None = None,
    tolerance: int = 0,
    include_alpha: bool = True,
) -> ImageDiff:
    """Compare RGB(A) uint8 arrays. True mask entries are excluded from all metrics.

    A pixel changes when any selected channel differs by more than tolerance.
    The maximum and mean absolute errors include sub-threshold deviations.
    """
    if type(tolerance) is not int or not 0 <= tolerance <= 255:
        raise ValueError("tolerance must be an integer in [0, 255]")
    reference = _pixels(reference, "reference")
    actual = _pixels(actual, "actual")
    if not include_alpha:
        reference, actual = reference[..., :3], actual[..., :3]
    if reference.shape != actual.shape:
        raise ValueError(f"Image shapes differ: reference {reference.shape}, actual {actual.shape}")

    shape = reference.shape[:2]
    if mask is None:
        ignored = np.zeros(shape, dtype=bool)
    else:
        ignored = np.asarray(mask)
        if ignored.dtype != np.bool_:
            raise TypeError("mask must be a boolean array with True for excluded pixels")
        if ignored.shape != shape:
            raise ValueError(f"Mask shape {ignored.shape} does not match image dimensions {shape}")
        ignored = ignored.copy()
    compared = ignored.size - int(np.count_nonzero(ignored))
    if not compared:
        raise ValueError("Mask excludes every pixel")

    # Widen before subtracting so a drop from 255 to 0 remains a difference of 255.
    errors = np.subtract(actual, reference, dtype=np.int16)
    np.abs(errors, out=errors)
    if mask is not None:
        errors[ignored] = 0
    delta = errors.max(axis=2).astype(np.uint8)
    changed = delta > tolerance
    for array in (delta, ignored, changed):
        array.flags.writeable = False
    return ImageDiff(
        pixel_delta=delta,
        ignored=ignored,
        changed=changed,
        compared_pixels=compared,
        changed_pixels=int(np.count_nonzero(changed)),
        max_delta=int(delta.max()),
        mean_absolute_error=float(errors.sum(dtype=np.int64)) / (compared * errors.shape[2]),
    )
