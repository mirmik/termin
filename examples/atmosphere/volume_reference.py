"""Analytic checks on the vertical rays of the cloud shadow example."""

from itertools import pairwise

import numpy as np
from termin.geombase import Quat, Vec3
from termin.render import Atmosphere

from bridge import volume
from density import flat


def composite(background, media):
    # Ordered slabs with constant coefficients, independent of the GPU grid.
    boundaries = sorted({z for lo, hi, *_ in media for z in (lo, hi)})
    result = np.array(background, dtype=np.float64)
    for a, b in pairwise(boundaries):
        sigma, source = 0.0, np.zeros(3)
        for lo, hi, density, color, emission in media:
            if lo <= a and b <= hi:
                sigma += density
                source += density * np.array(color) + emission
        trans = np.exp(-sigma * (b - a))
        result = result * trans + source * ((1 - trans) / sigma if sigma else b - a)
    return result


def check_volumes(setup, graph, frame, x, y, check):
    air = graph.get_pass("Atmosphere")
    shadow = graph.get_pass("Cloud Shadows")
    air.set_field("step_size", 4.0)
    air.set_field("local_step_size", 0.04)
    shadow.set_field("resolution", 128)
    shadow.set_field("size_m", 8.0)

    def shot(view, sun):
        air.set_field("fog_enabled", view)
        shadow.set_field("shadows_enabled", sun)
        return frame(graph)[..., :3]

    base = shot(False, False)
    field = Atmosphere()
    # Pixel centres coincide exactly with the centres of map texels. The
    # camera and the sun traverse the same chord in opposite directions.
    dark = (0, 0, 0)
    for box in (False, True):
        moving = volume((-1, 0, 0.72), (0.93, 1.25, 0.3), (0.02, 0, 0), dark, 1.2, 0, box=box)
        field.volumes = [moving]
        setup.state.atmosphere = field
        for t in (20, 83, 20):
            setup.state.atmosphere_time = t
            u, v = (x + 1 - 0.02 * t) / 0.93, y / 1.25
            chord = np.maximum(0, 1 - u**2 - v**2) ** 0.5
            if box:
                chord = (np.maximum(np.abs(u), np.abs(v)) < 1).astype(float)
            transmission = np.exp(-1.2 * 0.6 * chord)
            floor = shot(False, True)
            check("moving_shadow", floor[..., 0], base[..., 0] * transmission, 0.0015)
            check("moving_view", shot(True, False), base * transmission[..., None], 0.0015)
            check("moving_both", shot(True, True), floor * transmission[..., None], 0.0015)

    # A sub-texel absorber fits between all four neighbouring atlas rays.
    # Check its chord alone and together with an atlas-resolved layer.
    shadow.set_field("resolution", 256)
    shadow.set_field("size_m", 12500.0)
    check("large_map_error", shot(False, True)[..., 0] / base[..., 0], transmission, 0.01)
    flat(field.upper, 2, 3, 0.26)
    field.time_seconds = 20
    setup.state.atmosphere = field
    for t in (20, 83, 20):
        setup.state.atmosphere_time = t
        inside = (np.abs(x + 1 - 0.02 * t) < 0.93) & (np.abs(y) < 1.25)
        expected = np.exp(-0.26 - 0.72 * inside)
        check("mixed_map", shot(False, True)[..., 0] / base[..., 0], expected, 0.003)
    slope = 0.35
    north = Vec3(0, 1, 0)
    setup.sun.transform.set_local_rotation(Quat.look_rotation(Vec3(-slope, 0, -1), north))
    start = np.maximum(0.42, (-0.6 - 0.93 - x) / slope)
    end = np.minimum(1.02, (-0.6 + 0.93 - x) / slope)
    chord = np.maximum(0, end - start) * (np.abs(y) < 1.25)
    expected = np.exp(-(0.26 + 1.2 * chord) * np.hypot(1, slope))
    tilted = shot(False, False)
    check("tilted_local", shot(False, True)[..., 0] / tilted[..., 0], expected, 0.003)
    setup.sun.transform.set_local_rotation(Quat.look_rotation(Vec3(0, 0, -1), north))
    field.upper.density = 0
    field.volumes = [volume((0, 0, 0.75), (1.2, 1, 0.25), dark, dark, 1.2, 0.8)]
    setup.state.atmosphere = field
    q = (x / 1.2)**2 + y**2
    tau = np.zeros_like(x)
    for i in range(256):
        r = np.sqrt(q + ((i + 0.5) / 128 - 1)**2)
        weight = np.clip((1 - r) / 0.8, 0, 1)
        tau += (1.2 * 0.5 / 256) * weight**2 * (3 - 2 * weight)
    check("soft_local", shot(False, True)[..., 0] / base[..., 0], np.exp(-tau), 0.01)
    shadow.set_field("resolution", 128)
    shadow.set_field("size_m", 8.0)
    glow = volume((0, 0, 0.5), (1.3, 1, 0.3), dark, dark, 0, 0, emission=(0.5, 0, 0))
    field.time_seconds = 20
    field.volumes = [moving, glow]
    setup.state.atmosphere = field
    check("emission_shadow", shot(False, True), floor, 0)
    check("emission_transmission", shot(True, False)[..., 1:], base[..., 1:] * transmission[..., None], 0.0015)

    # Measure the receiver with the sun off. The uniform ambient term gives
    # each coloured medium a known source at every point.
    setup.sun.get_tc_component("LightComponent").set_field_checked("intensity", 0.0)
    setup.state.ambient_intensity = 1
    probe = tuple(n // 2 for n in x.shape)
    base = shot(False, False)[probe]
    media = [(0.25, 1.45, 0.17, (0.15, 0.18, 0.36), dark),
             (0.2, 0.9, 0.7, (0.8, 0.1, 0.06), dark),
             (0.4, 1.2, 0.4, (0.15, 0.4, 0.8), dark),
             (0.1, 0.7, 0, dark, (0.05, 0.32, 0.0))]
    flat(field.lower, *media[0][:3])
    field.scattering_color = media[0][3]
    sources = []
    for i, (lo, hi, sigma, rgb, glow) in enumerate(media[1:]):
        sources.append(volume((x[probe], y[probe], (lo + hi) / 2), (1.5, 1.5, (hi - lo) / 2),
                              dark, rgb, sigma, 0, box=i != 1, emission=glow))
    for items, expected in ((sources, media), (sources[::-1], media), (sources[:-1], media[:-1])):
        field.volumes = items
        setup.state.atmosphere = field
        sample = shot(True, False)[probe]
        check("mixed_sources", sample, composite(base, expected), 0.0015)
