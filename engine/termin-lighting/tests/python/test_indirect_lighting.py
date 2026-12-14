"""Transport checks for static lighting independent of any GPU or renderer."""

import math

import numpy as np
import pytest

from termin.geombase import Vec3
from termin.lighting import AttenuationCoefficients, Light, LightType, StaticVisibility
from termin.lighting.visibility_example import square

WHITE = (1, 1, 1)
BLACK = (0, 0, 0)
ORIGIN = np.zeros((1, 3), dtype=np.float32)


def cube(half):
    # Intentionally use both inward and outward winding.
    planes = np.array(square(0, 0, half, half) + square(0, 0, -half, half), np.float32)
    return np.concatenate([planes, np.roll(planes, 1, axis=2), np.roll(planes, 2, axis=2)])


def patches(triangles, resolution=1, base=WHITE, emission=BLACK):
    values = np.zeros((len(triangles), resolution, resolution, 12), dtype=np.float32)
    values[..., :3] = base
    values[..., 9:] = emission
    edge1 = triangles[:, 1] - triangles[:, 0]
    edge2 = triangles[:, 2] - triangles[:, 0]
    values[..., 4:7] = np.cross(edge1, edge2)[:, None, None, :]
    return values


def test_sky_miss_excluded_and_floor_reflects_only_upward():
    empty = StaticVisibility(np.empty((0, 3, 3), np.float32))
    np.testing.assert_array_equal(empty.indirect(ORIGIN, np.empty((0, 1, 1, 12), np.float32), WHITE), ORIGIN)
    triangles = np.array(square(0, 0, 0, 50), np.float32)
    surfaces = patches(triangles, base=(0.8, 0.2, 0.6))
    points = np.array([[0, 0, 0.0001], [0, 0, -0.0001]], np.float32)
    field = StaticVisibility(triangles)
    # Half of the sphere sees an almost infinite floor with an unobstructed sky.
    rgb = field.indirect(points, surfaces, (1, 2, 0.5))
    assert rgb.dtype == np.float32 and rgb.flags.c_contiguous
    np.testing.assert_allclose(rgb, [[0.4, 0.2, 0.15], BLACK])
    surfaces[..., 3] = 1  # Geometric visibility is already traced. No second AO factor.
    surfaces[..., 4:7] *= -1
    np.testing.assert_array_equal(field.indirect(points, surfaces, (1, 2, 0.5)), rgb)
    surfaces[..., 8] = 1
    np.testing.assert_array_equal(field.indirect(points, surfaces, WHITE), np.zeros_like(points))


@pytest.mark.parametrize("bounces", [1, 2, 3, 4])
def test_closed_room_matches_finite_diffuse_series(bounces):
    triangles = cube(2)
    base = np.array([0.25, 0.5, 1])
    emission = np.array([2, 0.5, 0.25])
    surfaces = patches(triangles, base=base, emission=emission)
    surfaces[..., 8] = 0.25
    # Every segment ends at another wall. Only the emission can supply energy.
    expected = emission * sum((base * 0.75) ** i for i in range(bounces + 1))
    rgb = StaticVisibility(triangles).indirect(ORIGIN, surfaces, (100, 100, 100), bounces=bounces, samples=512)
    np.testing.assert_allclose(rgb[0], expected)


def test_nearest_blocker_keeps_source_id_and_confines_normal_map():
    outside = cube(4)
    inside = cube(2)
    triangles = np.concatenate([outside, inside])
    surfaces = np.concatenate([patches(outside, emission=(0, 0, 20)), patches(inside)])
    surfaces[len(outside) :, ..., 4:7] = [1, 0.2, 0.3]
    order = np.random.default_rng(42).permutation(len(triangles))
    field = StaticVisibility(triangles[order])
    np.testing.assert_array_equal(field.indirect(ORIGIN, surfaces[order], WHITE, samples=1024, bounces=4), ORIGIN)
    surfaces[len(outside) :, ..., :3] = 0
    surfaces[len(outside) :, ..., 9:] = [0.5, 2, 0]
    np.testing.assert_array_equal(field.indirect(ORIGIN, surfaces[order], WHITE), [[0.5, 2, 0]])
    np.testing.assert_array_equal(field.indirect(ORIGIN, surfaces[order], WHITE, radius=1), ORIGIN)


def test_triangle_texture_barycentrics_and_bilinear_interpolation():
    triangles = np.array(square(0, 0, 0, 12), np.float32)
    surfaces = patches(triangles, resolution=4, base=BLACK)
    y, x = np.indices((4, 4))
    surfaces[0, ..., 9] = (x + 0.5) / 4
    surfaces[0, ..., 10] = (y + 0.5) / 4
    # At (3, -3) on triangle ABC, u=0.25, v=0.375. The downward
    # hemisphere sees that patch, the upward hemisphere sees no emitter.
    point = np.array([[3, -3, 0.00001]], np.float32)
    rgb = StaticVisibility(triangles).indirect(point, surfaces, BLACK, samples=64)
    np.testing.assert_allclose(rgb[0], [0.125, 0.1875, 0], atol=1e-5)


def test_deterministic_sampling_across_batches():
    triangles = cube(2)
    surfaces = patches(triangles, base=(0.1, 0.5, 0.9))
    surfaces[0:2, ..., 9:] = (1, 0.5, 0.25)
    field = StaticVisibility(triangles)
    points = np.random.default_rng(42).uniform(-1, 1, size=(1024, 3)).astype(np.float32)
    full = field.indirect(points, surfaces, BLACK, bounces=3)
    assert np.ptp(full[:, 0]) > 0
    parts = [field.indirect(chunk, surfaces, BLACK, bounces=3) for chunk in np.array_split(points, 7)]
    np.testing.assert_array_equal(np.concatenate(parts), full)
    assert field.indirect(points[:0], surfaces, WHITE).shape == (0, 3)


@pytest.mark.parametrize(
    "shape", [(2, 1, 12), (1, 1, 1, 12), (2, 1, 1, 11), (2, 2, 1, 12), (2, 0, 0, 12), (2, 33, 33, 12)]
)
def test_surface_shape_checked_before_trace(shape):
    field = StaticVisibility(np.array(square(0, 0, 0, 2), np.float32))
    with pytest.raises(ValueError, match="surfaces"):
        field.indirect(ORIGIN, np.zeros(shape, np.float32), BLACK)


@pytest.mark.parametrize(
    "field, value",
    [
        ("sky", (1, 0, np.inf)),
        ("sky", (-1, 1, 1)),
        ("samples", 0),
        ("bounces", 0),
        ("bounces", 5),
        ("radius", 0),
        ("bias", np.nan),
    ],
)
def test_bad_transport_settings(field, value):
    triangles = cube(1)
    kwargs = {"sky": WHITE, field: value}
    with pytest.raises(ValueError, match=field):
        StaticVisibility(triangles).indirect(ORIGIN, patches(triangles), **kwargs)


def test_bad_surface_values():
    triangles = cube(1)
    surfaces = patches(triangles)
    surfaces[3, 0, 0, 9] = np.nan
    with pytest.raises(ValueError, match="triangle 3"):
        StaticVisibility(triangles).indirect(ORIGIN, surfaces, WHITE)


def test_sh_matches_isotropic_mean_for_sky_and_emission():
    triangles = np.array(square(0, 0, 0, 50), np.float32)
    field = StaticVisibility(triangles)
    surfaces = patches(triangles, base=(0.2, 0.4, 0.6), emission=(1, 0, 0))
    points = np.array([[0, 0, 0.0001], [1, 2, 1]], np.float32)
    rgb = field.indirect(points, surfaces, WHITE)
    sh = field.indirect_sh(points, surfaces, WHITE)
    assert sh.shape == (2, 4, 3) and sh.dtype == np.float32 and sh.flags.c_contiguous
    np.testing.assert_array_equal(sh[:, 0], rgb)
    np.testing.assert_array_equal(sh[1:], field.indirect_sh(points[1:], surfaces, WHITE))
    assert field.indirect_sh(points[:0], surfaces, WHITE).shape == (0, 4, 3)


def test_baked_directional_delta_is_exact_and_mixed_has_no_direct_term():
    triangles = np.empty((0, 3, 3), np.float32)
    field = StaticVisibility(triangles)
    surfaces = patches(triangles)
    source = Light(direction=Vec3(3, -4, 0), color=Vec3(0.25, 0.5, 1.5), intensity=4 * math.pi)
    mixed = field.indirect_sh(ORIGIN, surfaces, WHITE, mixed=[source])
    np.testing.assert_array_equal(mixed, np.zeros_like(mixed))
    # L points towards the source. Directions encoded in SH can be negative.
    expected = np.outer([1, -1.2, 1.6, 0], [0.25, 0.5, 1.5])
    for samples in (1, 32, 57):
        baked = field.indirect_sh(ORIGIN, surfaces, WHITE, baked=(source,), samples=samples)
        np.testing.assert_allclose(baked[0], expected)


@pytest.mark.parametrize("kind", [LightType.POINT, LightType.SPOT])
def test_local_source_attenuation_range_cone_and_occlusion(kind):
    triangles = np.array(square(0, 0, 1.5, 20), np.float32)
    field = StaticVisibility(triangles)
    surfaces = patches(triangles, base=BLACK)
    source = Light(
        type=kind,
        direction=Vec3(0, 0, -1),
        position=Vec3(0, 0, 1),
        intensity=16 * math.pi,
        attenuation=AttenuationCoefficients(1, 1, 2),
        inner_angle=math.pi / 6,
        outer_angle=math.pi / 3,
    )

    def received():
        return field.indirect_sh(ORIGIN, surfaces, BLACK, baked=[source])[0]

    expected = np.outer([1, 0, 0, 2], WHITE)
    np.testing.assert_allclose(received(), expected)  # The plane behind the light cannot shadow it.
    source.position = Vec3(0, 0, 2)
    np.testing.assert_array_equal(received(), np.zeros_like(expected))
    source.position = Vec3(0, 0, 1)
    source.range = 1 / 0.9
    np.testing.assert_allclose(received(), expected * 0.5)
    source.range = 1.0
    np.testing.assert_array_equal(received(), np.zeros_like(expected))
    source.range = 0.5
    np.testing.assert_array_equal(received(), np.zeros_like(expected))
    if kind == LightType.SPOT:
        source.range = None
        cosine = (math.cos(source.inner_angle) + math.cos(source.outer_angle)) / 2
        source.direction = Vec3(math.sqrt(1 - cosine**2), 0, -cosine)
        np.testing.assert_allclose(received(), expected * 0.5)
        source.direction = Vec3(1, 0, 0)
        np.testing.assert_array_equal(received(), np.zeros_like(expected))


def test_mixed_and_baked_share_one_diffuse_path_but_only_baked_has_direct_sun():
    floor = np.array(square(0, 0, 0, 1e5), np.float32)
    field = StaticVisibility(floor)
    surfaces = patches(floor, base=(0.8, 0.4, 0.2))
    surfaces[..., 8] = 0.25
    sun = Light(direction=Vec3(0, 0, -1), intensity=math.pi)
    points = np.array([[0, 0, 0.0001]], np.float32)
    mixed = field.indirect_sh(points, surfaces, BLACK, mixed=[sun], samples=4096, radius=1e5)[0]
    baked = field.indirect_sh(points, surfaces, BLACK, baked=[sun], samples=4096, radius=1e5)[0]
    # The lower hemisphere sees constant radiance rho * pi / pi. E[z] over
    # that hemisphere is -1/2, so the Z coefficient is the negative of DC.
    expected = np.outer([1, 0, 0, -1], [0.3, 0.15, 0.075])
    np.testing.assert_allclose(mixed, expected, atol=0.0004)
    np.testing.assert_allclose(baked - mixed, np.outer([0.25, 0, 0, 0.5], WHITE), atol=1e-7)
    # No illumination from below the geometric horizon, even with a normal map.
    surfaces[..., 4:7] = [1, 0, 0.1]
    sun.direction = Vec3(-1, 0, 0.1)
    np.testing.assert_array_equal(field.indirect_sh(points, surfaces, BLACK, mixed=[sun]), np.zeros((1, 4, 3)))


def test_occlusion_at_diffuse_hit_and_at_receiver():
    triangles = cube(2)
    surfaces = patches(triangles)
    field = StaticVisibility(triangles)
    sun = Light(direction=Vec3(-1, 0, -1), intensity=10)
    lamp = Light(type=LightType.POINT, position=Vec3(0, 0, 3))
    dark = field.indirect_sh(ORIGIN, surfaces, BLACK, mixed=[sun], baked=[lamp], bounces=4, samples=512)
    np.testing.assert_array_equal(dark, np.zeros_like(dark))


def test_each_light_connection_in_a_closed_room_has_one_reflectance_factor_per_bounce():
    triangles = cube(2)
    field = StaticVisibility(triangles)
    lamp = Light(type=LightType.POINT, position=Vec3(0, 0, 0), intensity=math.pi)

    def series(rho):
        surfaces = patches(triangles, base=(rho, rho, rho))
        sums = [
            field.indirect_sh(ORIGIN, surfaces, BLACK, mixed=[lamp], samples=512, bounces=n)[0] for n in range(1, 5)
        ]
        return np.diff(sums, axis=0, prepend=np.zeros((1, 4, 3)))

    full, half = series(1), series(0.5)
    assert np.all(full[:, 0] > 0)
    np.testing.assert_allclose(half, full * (0.5 ** np.arange(1, 5))[:, None, None], atol=2e-7)


def test_invalid_light_rejected_before_sampling():
    triangles = cube(2)
    field = StaticVisibility(triangles)
    with pytest.raises(ValueError, match="intensity"):
        field.indirect_sh(ORIGIN, patches(triangles), BLACK, mixed=[Light(intensity=-1)])
    with pytest.raises(ValueError, match="direction"):
        field.indirect_sh(ORIGIN, patches(triangles), BLACK, baked=[Light(direction=Vec3(0, 0, 0))])
    with pytest.raises(TypeError):
        field.indirect_sh(ORIGIN, patches(triangles), BLACK, mixed=["lamp"])


UP = np.array([[0, 0, 1]], np.float32)


def test_surface_sky_is_cosine_weighted_and_only_above_the_world_horizon():
    empty = np.empty((0, 3, 3), np.float32)
    field = StaticVisibility(empty)
    normals = np.array([[0, 0, 2], [1, 0, 0], [3, 0, 4], [3, 0, -4], [0, 0, -1]], np.float32)
    points = np.zeros_like(normals)
    sky = (0.25, 1, 2)
    result = field.surface_light(points, normals, patches(empty), sky, samples=4096, geometric_normals=None)
    assert result.shape == (5, 4) and result.dtype == np.float32 and result.flags.c_contiguous
    # Integral of the visible cosine lobe above the horizon is (1 + n.z) / 2.
    np.testing.assert_allclose(result[:, 0], [1, 0.5, 0.9, 0.1, 0], atol=0.002)
    np.testing.assert_allclose(result[:, 1:], result[:, :1] * sky)
    assert field.surface_light(points[:0], normals[:0], patches(empty), sky).shape == (0, 4)


def test_surface_receiver_has_no_self_emission_or_self_shadow():
    floor = np.array(square(0, 0, 0, 100), np.float32)
    field = StaticVisibility(floor)
    surfaces = patches(floor, base=BLACK, emission=(10, 4, 5))
    surfaces[..., 8] = 1  # The receiving material is applied only in the shader.
    for bias in (0, 0.001):
        np.testing.assert_array_equal(field.surface_light(ORIGIN, UP, surfaces, WHITE, bias=bias), [[1, 1, 1, 1]])
        np.testing.assert_array_equal(field.surface_light(ORIGIN, -UP, surfaces, WHITE, bias=bias), [[0, 0, 0, 0]])

    # Rasterization put the receiver just below the floor. Offset along the
    # face, then reject rays aimed into the floor by the tilted normal map.
    point = np.array([[0, 0, -0.0005]], np.float32)
    normal = np.array([[1, 0, 0.05]], np.float32)
    result = field.surface_light(point, normal, surfaces, BLACK, geometric_normals=UP, samples=512)
    assert 0.5 < result[0, 0] < 0.55
    np.testing.assert_array_equal(result[:, 1:], ORIGIN)


@pytest.mark.parametrize("kind", [LightType.POINT, LightType.SPOT])
def test_direct_surface_lights_use_unbiased_attenuation_cosine_and_visibility(kind):
    floor = np.array(square(0, 0, 0, 100), np.float32)
    sun = Light(direction=Vec3(3, 0, -4), color=Vec3(1, 0, 0), intensity=math.pi)
    lamp = Light(
        type=kind,
        direction=Vec3(0, 0, -1),
        position=Vec3(0, 0, 2),
        color=Vec3(0, 1, 0),
        intensity=4 * math.pi,
        attenuation=AttenuationCoefficients.inverse_square(),
    )
    mixed = Light(direction=Vec3(0, 0, -1), color=Vec3(0, 0, 1), intensity=math.pi)

    def received(triangles, samples):
        return StaticVisibility(triangles).surface_light(
            ORIGIN,
            UP,
            patches(triangles, base=BLACK),
            BLACK,
            mixed=[mixed],
            baked=[sun, lamp],
            samples=samples,
            bias=0.25,
        )

    for samples in (1, 32):
        np.testing.assert_allclose(received(floor, samples), [[1, 0.8, 1, 0]])
    roof = floor + np.array([0, 0, 1], np.float32)
    np.testing.assert_array_equal(received(np.concatenate([floor, roof]), 32), [[0, 0, 0, 0]])

    empty = np.empty((0, 3, 3), np.float32)
    tilted = np.array([[1, 0, 0.1]], np.float32)
    sun.direction = Vec3(-1, 0, 0.1)
    result = StaticVisibility(empty).surface_light(
        ORIGIN, tilted, patches(empty), BLACK, baked=[sun], geometric_normals=UP
    )
    np.testing.assert_array_equal(result[:, 1:], ORIGIN)


def test_surface_color_bleed_from_sky_and_both_light_modes_ignores_material_ao():
    floor = np.array(square(0, 0, 0, 100), np.float32)
    field = StaticVisibility(floor)
    surfaces = patches(floor, base=(0.8, 0.4, 0.2))
    surfaces[..., 8] = 0.25
    sun = Light(direction=Vec3(0, 0, -1), color=Vec3(0, 1, 2), intensity=math.pi)
    # A downward-facing receiver sees only the floor, illuminated by the sky
    # and sun. Direct sun has zero cosine even in baked mode.
    expected = [[0, 0.6, 0.6, 0.45]]
    for mode in ("mixed", "baked"):
        for ao in (0, 1):
            surfaces[..., 3] = ao
            result = field.surface_light(UP, -UP, surfaces, WHITE, **{mode: [sun]})
            np.testing.assert_allclose(result, expected)


@pytest.mark.parametrize("bounces", [1, 2, 3, 4])
def test_closed_surface_receives_only_emission_and_its_reflections(bounces):
    triangles = cube(2)
    rho = np.array([0.25, 0.5, 0.75])
    emission = np.array([1.5, 0.25, 0.5])
    surfaces = patches(triangles, base=rho, emission=emission)
    lamp = Light(type=LightType.POINT, position=Vec3(0, 0, 4), intensity=100)
    received = StaticVisibility(triangles).surface_light(
        -2 * UP,
        UP,
        surfaces,
        (10, 20, 30),
        baked=[lamp],
        bounces=bounces,
        samples=256,
    )
    assert received[0, 0] == 0
    np.testing.assert_allclose(received[0, 1:], emission * sum(rho**i for i in range(bounces + 1)))


def test_surface_sky_and_emission_share_paths_independent_of_batch_and_texel_order():
    canopy = np.array(square(0, 0, 1, 1), np.float32)
    field = StaticVisibility(canopy)
    emission = (2, 0, 1)
    sky = (0.5, 1, 2)
    surfaces = patches(canopy, base=BLACK, emission=emission)
    points = np.zeros((1024, 3), np.float32)
    points[:, 0] = np.linspace(-2, 2, len(points))

    def sample(points):
        normals = np.tile(UP, (len(points), 1))
        return field.surface_light(points, normals, surfaces, sky, geometric_normals=normals)

    whole = sample(points)
    visible = whole[:, :1]
    assert np.ptp(visible) > 0.3
    np.testing.assert_allclose(whole[:, 1:], visible * sky + (1 - visible) * emission)
    order = np.random.default_rng(42).permutation(len(points))
    parts = [sample(chunk) for chunk in np.array_split(points[order], 5)]
    np.testing.assert_array_equal(np.concatenate(parts), whole[order])


def test_surface_input_domain():
    triangles = cube(1)
    field = StaticVisibility(triangles)
    surfaces = patches(triangles)
    with pytest.raises(ValueError, match="normals"):
        field.surface_light(ORIGIN, UP[:0], surfaces, WHITE)
    with pytest.raises(ValueError, match="geometric_normals"):
        field.surface_light(ORIGIN, UP, surfaces, WHITE, geometric_normals=UP[:0])
    for bad in (ORIGIN, UP * np.nan):
        with pytest.raises(ValueError, match="geometric normal"):
            field.surface_light(ORIGIN, UP, surfaces, WHITE, geometric_normals=bad)
    with pytest.raises(TypeError):
        field.surface_light(ORIGIN, UP, surfaces, WHITE, geometric_normals=UP.astype(np.float64))
    with pytest.raises(ValueError, match="surfaces"):
        field.surface_light(ORIGIN, UP, surfaces[:2], WHITE)
    with pytest.raises(ValueError, match="samples"):
        field.surface_light(ORIGIN, UP, surfaces, WHITE, samples=0)
    surfaces[2, ..., 5] = np.nan
    with pytest.raises(ValueError, match="triangle 2"):
        field.surface_light(ORIGIN, UP, surfaces, WHITE)
