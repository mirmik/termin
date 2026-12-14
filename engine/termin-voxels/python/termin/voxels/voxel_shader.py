"""Voxel display shaders with slice clipping."""

from __future__ import annotations

import logging
import os
import sys
from pathlib import Path

import numpy as np

from termin.graphics import TcShader


VOXEL_DISPLAY_SHADER_UUID = "termin-engine-voxel-display"
_VOXEL_DISPLAY_SHADER_SOURCE = f"{VOXEL_DISPLAY_SHADER_UUID}.slang"
_BUILTIN_SHADER_CATALOG = "engine-shader-catalog.json"
_LOG = logging.getLogger(__name__)


def voxel_display_params(
    bounds_min,
    bounds_max,
    *,
    color_below=(1.0, 1.0, 1.0, 1.0),
    color_above=(1.0, 1.0, 1.0, 1.0),
    color_surface=(1.0, 1.0, 1.0, 1.0),
    slice_axis=(0.0, 0.0, 1.0),
    fill_fraction: float = 1.0,
) -> dict[str, np.ndarray]:
    """Pack linear RGBA and grid-local bounds for VoxelDisplay and debug meshes."""
    return {
        "u_color_below": np.asarray(color_below, dtype=np.float32),
        "u_color_above": np.asarray(color_above, dtype=np.float32),
        "u_color_surface": np.asarray(color_surface, dtype=np.float32),
        "u_slice_axis_fill_percent": np.array([*slice_axis, fill_fraction], dtype=np.float32),
        "u_bounds_min": np.array([*bounds_min, 0.0], dtype=np.float32),
        "u_bounds_max": np.array([*bounds_max, 0.0], dtype=np.float32),
    }


def _candidate_builtin_shader_roots() -> list[Path]:
    roots: list[Path] = []

    explicit_root = os.environ.get("TERMIN_BUILTIN_SHADER_ROOT")
    if explicit_root:
        roots.append(Path(explicit_root))

    sdk_root = os.environ.get("TERMIN_SDK")
    if sdk_root:
        roots.append(Path(sdk_root) / "share" / "termin" / "builtin_shaders")

    roots.append(Path.cwd() / "share" / "termin" / "builtin_shaders")
    roots.append(Path(sys.prefix) / "share" / "termin" / "builtin_shaders")
    return roots


def _builtin_shader_load_diagnostics() -> str:
    lines = [
        f"TERMIN_SDK={os.environ.get('TERMIN_SDK', '<unset>')}",
        "TERMIN_BUILTIN_SHADER_ROOT="
        f"{os.environ.get('TERMIN_BUILTIN_SHADER_ROOT', '<unset>')}",
        f"cwd={Path.cwd()}",
        f"sys.prefix={sys.prefix}",
        "candidate built-in shader roots:",
    ]
    for root in _candidate_builtin_shader_roots():
        catalog_path = root / _BUILTIN_SHADER_CATALOG
        shader_path = root / _VOXEL_DISPLAY_SHADER_SOURCE
        lines.append(
            "  "
            f"{root} "
            f"(root_exists={root.exists()}, "
            f"catalog_exists={catalog_path.exists()}, "
            f"shader_exists={shader_path.exists()})"
        )
    return "\n".join(lines)


def voxel_display_shader() -> TcShader:
    """Creates shader for voxel display with slice clipping."""
    shader = TcShader.from_builtin_catalog(VOXEL_DISPLAY_SHADER_UUID)
    if not shader.is_valid:
        diagnostics = _builtin_shader_load_diagnostics()
        _LOG.error(
            "Failed to load built-in shader '%s'\n%s",
            VOXEL_DISPLAY_SHADER_UUID,
            diagnostics,
        )
        raise RuntimeError(
            f"Failed to load built-in shader '{VOXEL_DISPLAY_SHADER_UUID}'\n"
            f"{diagnostics}"
        )
    return shader
