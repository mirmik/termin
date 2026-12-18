"""Run the numerical examples in an isolated interpreter on the installed SDK."""

import json
import os
from pathlib import Path
import subprocess
import sys

import pytest


def _run(name, tmp_path):
    example = Path(__file__).resolve().parents[3] / "examples/atmosphere"
    result = subprocess.run(
        [sys.executable, "-I", str(example), name, str(tmp_path)],
        env={**os.environ, "TERMIN_BACKEND": "vulkan", "XDG_CACHE_HOME": str(tmp_path)},
        capture_output=True, text=True, timeout=240, check=False,
    )
    if result.returncode == 77:
        pytest.skip("Vulkan backend not compiled")
    assert result.returncode == 0, result.stdout + result.stderr
    for diagnostic in ("[ERROR]", "Validation Error:"):
        assert diagnostic not in result.stdout + result.stderr, result.stdout + result.stderr
    return json.loads((tmp_path / f"{name}.json").read_text(encoding="utf-8"))


@pytest.mark.full
def test_fog_composition_reference(tmp_path):
    data = _run("composition", tmp_path)
    scene = json.loads((tmp_path / "Panels.scene").read_text(encoding="utf-8"))["scene"]
    assert scene["extensions"]["render_mount"]["render_target_configs"][0]["pipeline_name"] == "HomogeneousFogMSAA4"
    for path in ("Forward", "Deferred"):
        for samples in (1, 4):
            name = f"{path}{samples}"
            result = data[name]
            assert (tmp_path / f"{name}.png").stat().st_size > 0
            groups = [
                "clear", "visible", "sky", "wall", "final", "rod", "near", "far", "overlap",
                "perspective_60", "perspective_10", "occluded_60", "occluded_10",
            ]
            if samples == 4:
                groups.extend(("rod_edge_sky", "rod_edge_wall"))
            for key in groups:
                assert result[key]["pixels"] > 100, (name, key, result[key])
                assert result[key]["max"] < 0.003, (name, key, result[key])
            assert result["center_depth_model"]["max"] > 0.1
            assert result["opaque_model_overlap"]["max"] > 0.1


def test_installed_atmosphere_density_and_time(tmp_path):
    results = _run("density", tmp_path)
    for key in ("homogeneous_2.45", "homogeneous_0.23", "above", "below", "grazing", "upper_period", "lower_motion"):
        assert results[key] <= 0.0015
    for key in ("disabled", "empty", "no_medium", "occluded", "alpha_2.45", "alpha_0.23"):
        assert results[key] == 0
    for key in ("seek", "paused"):
        assert results[key] <= 1e-6
    for key in ("motion_lower", "motion_upper"):
        assert results[key] > 0.01


@pytest.mark.full
def test_flight_uses_saved_clouds_and_camera(tmp_path):
    results = _run("clouds", tmp_path)
    assert results["readback"]
    assert results["paused"] <= 1e-6 and results["seek"] <= 1e-6
    assert results["first_half_meter"]["inside"] > 0.001
    assert results["first_half_meter"]["opening"] <= 1e-6
    assert results["motion_mean"] > 0.005
    saved = json.loads((tmp_path / "Lighthouse.scene").read_text(encoding="utf-8"))["scene"]
    assert saved["extensions"]["render_mount"]["render_target_configs"][0]["pipeline_name"] == "Atmosphere"
    assert saved["extensions"]["render_state"]["atmosphere"]["time_seconds"] == 20


@pytest.mark.full
def test_sunlit_atmosphere_shadows_and_independent_emission(tmp_path):
    results = _run("sunlight", tmp_path)
    for key in ("inside", "outside", "maps_off", "sun_below", "opening", "ambient"):
        assert results[key] <= 0.0015
    for key in ("beam_left", "beam_right", "split_7.6", "split_8.1", "split_8.6"):
        assert results[key] <= 0.006
    assert results["dense_red"] < results["thin_red"] < results["column_red"]
    assert results["no_source"] == results["bypass"] == 0
    assert results["emission"] < 0.0015 and results["emission_absorbed"] < 0.0015
    assert results["refinement_mean"] < 0.003 and results["refinement_max"] < 0.025


@pytest.mark.full
def test_shared_cloud_map_tracks_the_same_sun_in_air_and_on_receivers(tmp_path):
    results = _run("shadows", tmp_path)
    for path in ("Forward", "Deferred"):
        data = results[path]
        for key in ("surface", "column", "inside", "below", "rotate", "tilted"):
            assert data[key] < 0.0015, (path, key, data[key])
        for key in ("above", "outside", "lamp_emission", "disabled", "paused", "seek"):
            assert data[key] == 0, (path, key)
        assert data["motion"] > 0.01
        assert data["spot_x"] < 0.001 and data["beam_x"] < 0.001
        for component in zip(*data["probe"], strict=True):
            assert component.index(max(component)) == 2


@pytest.mark.full
def test_half_resolution_preserves_one_pixel_rod_and_disjoint_intervals(tmp_path):
    results = _run("reconstruction", tmp_path)
    for path in ("SunlitAtmosphere", "CloudShadows"):
        data = results[path]
        assert data["unresolved"] > 0.1
        assert data["refined"] <= 0.001
        for key in ("alpha", "empty", "switch", "disabled", "skip_full", "skip_half"):
            assert data[key] == 0, (path, key, data[key])
