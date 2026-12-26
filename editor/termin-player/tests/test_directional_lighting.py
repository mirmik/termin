"""Directional sidecars can be read and sampled on CPU, without an editor or renderer."""

import math

import numpy as np
import pytest

from termin.geombase import Vec3
from termin.lighting import AttenuationCoefficients, Light, LightType, StaticVisibility
from termin.lighting.visibility_example import square
from termin.player._lighting_artifact import Lighting, settings_for
from termin.player._lighting_probes import probe_grid


def _inputs():
    bounds = {"min": [0, 0, 0], "max": [1, 1, 1]}
    grid = probe_grid(bounds, 1, directional=True)
    obj = {"floor": {"name": "Floor", "digest": "a", "surface_digest": "b", "bounds": bounds}}
    return "test", settings_for("preview", 1, 1), obj, grid, np.zeros((4, 4, 4), dtype=np.uint8), (0, 0, 0)


def test_signed_hdr_roundtrip_and_interpolation_before_clamping(tmp_path):
    path = tmp_path / "demo.scene.lighting"
    sh = np.zeros((4, 4, 4, 4, 3), dtype=np.float32)
    sh[..., 0, :] = [65536, 0.125, 1]
    sh[..., 1, :] = [-98304, 0.25, 0]
    sh[:, :, 2, 1, :] *= -1
    sh[..., 3, 2] = 0.5
    lighting = Lighting(*_inputs(), sh=sh)
    lighting.write(path)
    original = path.read_bytes()
    assert original.startswith(b"TERMIN-LIGHTING 3\n")
    read = Lighting.read(path)
    np.testing.assert_array_equal(read.sh, sh)
    point = read.sample([0, 0, 0], [(4, 0, 0), (0, 0, -1)])
    assert point["indirect_rgb"] == [65536, 0.125, 1]
    assert point["directions"][0]["diffuse_rgb"] == [0, 0.375, 1]
    assert point["directions"][0]["surface_rgb"] == [65536, 0.125, 1]
    assert point["directions"][1]["diffuse_rgb"] == [65536, 0.125, 0.5]
    mid = read.sample([0.5, 0, 0], [(1, 0, 0)])
    assert mid["directions"][0]["diffuse_rgb"] == point["indirect_rgb"]
    assert read.sample([3, 0, 0], [(1, 0, 0)])["directions"][0]["diffuse_rgb"] == [0, 0, 0]
    assert read.sample([2.1, 0, 0], [(-1, 0, 0)])["directions"][0]["surface_rgb"] == [0, 0, 0]
    read.write(path)
    assert path.read_bytes() == original
    path.write_bytes(original[:-1])
    with pytest.raises(ValueError, match="checksum"):
        Lighting.read(path)


def test_old_rgb_field_is_isotropic(tmp_path):
    path = tmp_path / "legacy.scene.lighting"
    rgb = np.ones((4, 4, 4, 3), dtype=np.float32)
    lighting = Lighting(*_inputs(), indirect=rgb)
    lighting.write(path)
    assert path.read_bytes().startswith(b"TERMIN-LIGHTING 2\n")
    read = Lighting.read(path)
    assert read.representation == "rgb" and not read.lights
    sample = read.sample([1, 1, 1], [(1, 0, 0), (-1, 0, 0)])
    for direction in sample["directions"]:
        assert direction["diffuse_rgb"] == sample["indirect_rgb"] == [1, 1, 1]
        assert direction["surface_rgb"] == direction["diffuse_rgb"]


def test_directional_grid_accounts_for_four_layers():
    bounds = {"min": [0, 0, 0], "max": [200, 200, 200]}
    assert probe_grid(bounds, 1)["probes"] == 203**3
    with pytest.raises(ValueError, match="Increase --spacing"):
        probe_grid(bounds, 1, directional=True)


def _wall(step, *, angle=0, shift=0, blue=False, floor=False, line=False):
    a = math.radians(angle)
    rotation = np.array([[math.cos(a), -math.sin(a), 0], [math.sin(a), math.cos(a), 0], [0, 0, 1]])
    faces = square(0, 0, shift + 0.02, 20) + square(0, 0, shift + 0.04, 20)
    triangles = np.ascontiguousarray(np.array(faces)[:, :, [2, 0, 1]] @ rotation.T, dtype=np.float32)
    if floor:
        triangles = np.concatenate([triangles, np.array(square(0, 0, 0, 20), np.float32)])
    field = StaticVisibility(triangles)
    surfaces = np.zeros((len(triangles), 1, 1, 12), np.float32)
    surfaces[:, 0, 0, 4:7] = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])

    def light(x, color):
        pos = rotation @ [x, 2, 0.35 if floor else 0]
        return Light(type=LightType.POINT, position=Vec3(*map(float, pos)), color=Vec3(*color),
                     intensity=4 * math.pi, attenuation=AttenuationCoefficients(1, 0, 0))

    lights = [light(-0.2, (1, 0, 0))]
    if blue:
        lights.append(light(0.26, (0, 0, 1)))
    size = (7, 1, 1) if line else (7, 7, 7)
    origin = [-(n // 2) * step for n in size]
    grid = dict(size=size, spacing=step, origin=origin, probes=math.prod(size))
    points = np.ascontiguousarray(np.indices(size[::-1], dtype=np.float32)[::-1].reshape(3, -1).T)
    points *= step
    points += np.float32(origin)
    bias = min(0.001, step * 0.01)
    points[:, 2] += bias
    sh = field.indirect_sh(points, surfaces, (0, 0, 0), baked=lights, bias=bias).reshape(*size[::-1], 4, 3)
    filtered = field.filter_indirect(sh, origin, step, bias=bias)
    bsp = field.probe_bsp(size, origin, step, bias)
    data = Lighting("wall", settings_for("preview", step, 1), {}, grid, np.zeros(size[::-1], np.uint8),
                    (0, 0, 0), sh=filtered, bsp=bsp)
    return data, rotation[:, 0]


def _surface(data, point, normal):
    return data.sample(point, [normal])["directions"][0]["surface_rgb"]


@pytest.mark.parametrize("step", [0.2, 0.1, 0.05])
@pytest.mark.parametrize("line", [False, True])
def test_opaque_wall_preserves_lit_side_and_blocks_baked_source(step, line):
    data, n = _wall(step, line=line)
    assert _surface(data, n * 0.04, n) == [0, 0, 0]
    # Only the four corners at x=0 see the source. At y=z=0 their
    # interpolated irradiance equals that of the central lit probe.
    center = 0 if line else 3
    dc, x, _, _ = data.sh[center, center, 3]
    assert _surface(data, n * 0.02, -n) == pytest.approx(dc - x, abs=1e-4)
    assert _surface(data, n * 0.03, n) == [0, 0, 0]


@pytest.mark.parametrize("angle", [0, 20, 45])
def test_moving_receiver_at_oblique_wall(angle):
    data, n = _wall(0.2, angle=angle, blue=True)
    for distance in (0, 0.001, 0.025, 0.08, 0.17):
        for normal in (n, -n, [0, 0, 1]):
            red, _, blue = _surface(data, n * (0.04 + distance), normal)
            if distance or np.array_equal(normal, n):
                assert red == 0 and blue > 0.5
            red, _, blue = _surface(data, n * (0.02 - distance), normal)
            if distance or np.array_equal(normal, -n):
                assert blue == 0 and red > 0.5


def test_floor_sees_opposite_rooms_with_identical_probe_values():
    left, _ = _wall(0.2, floor=True, blue=True)
    right, _ = _wall(0.2, floor=True, blue=True, shift=0.14)
    np.testing.assert_array_equal(left.sh, right.sh)
    p, up = [0.1, 0, 0], [0, 0, 1]
    r, _, b = _surface(left, p, up)
    assert r == 0 and b > 1
    r, _, b = _surface(right, p, up)
    assert b == 0 and r > 1


def test_open_space_retains_directional_interpolation():
    inputs = _inputs()
    grid = inputs[3]
    field = StaticVisibility(np.empty((0, 3, 3), np.float32))
    data = field.probe_bsp(grid["size"], grid["origin"], grid["spacing"])
    sh = np.random.default_rng(42).random((4, 4, 4, 4, 3), dtype=np.float32)
    previous = Lighting(*inputs, sh=sh)
    current = Lighting(*inputs, sh=sh, bsp=data)
    assert current.summary()["probe_visibility"]["nodes"] == 0
    normals = [(1, 2, 3), (0, 0, -1)]
    for point in ([0, 0, 0], [0.9, 0.6, 0.2], [2, 2, 2]):
        assert current.sample(point, normals) == previous.sample(point, normals)


def test_smooth_bias_on_sphere_next_to_wall():
    # Prism at 40 cm spacing. On the right sphere, the old half-step
    # crossed x=0.4 at receiver x=0.46299... and jumped along Y as well.
    grid = dict(size=[5, 5, 3], spacing=0.4, origin=[0, -2.8, 0], probes=75)
    roots = np.full((3, 5, 5), 255, dtype="<u4")
    roots[:-1, :-1, 0] = 0xaa
    sh = np.zeros((*roots.shape, 4, 3), np.float32)
    sh[..., 0, 0] = np.arange(5)[:, None]
    sh[:, :, 0, 0, 2] = 1
    sky = (sh[..., 0, 0] * 60).astype(np.uint8)
    data = Lighting("sphere", settings_for("preview", 0.4, 1), {}, grid, sky, (0, 0, 0),
                    sh=sh, bsp=roots.tobytes())

    def sample(x):
        nx = (x - 0.6) / 0.435
        n = np.array([nx, -math.sqrt(1 - nx * nx), 0])
        point = np.array([0.6, -1.56, 0.68]) + 0.435 * n
        result = data.sample(point, [n])["directions"][0]
        assert result["surface_rgb"][2] == 0
        return result["surface_rgb"][0], result["surface_sky_visibility"]

    for x in (0.4, 0.463, 0.8):
        assert sample(x - 1e-5) == pytest.approx(sample(x + 1e-5), abs=2e-4)
    # Midway through the adjacent cell, half the normal bias is restored.
    assert sample(0.6)[0] == pytest.approx((-1.56 - 0.435 - 0.1 + 2.8) / 0.4, abs=1e-5)
    assert _surface(data, [1.01, -1.6, 0.5], [0, -1, 0])[0] == pytest.approx(2.5)


@pytest.mark.parametrize("axes", [1, 2, 3])
def test_bias_cannot_reach_through_masked_face_edge_or_corner(axes):
    grid = dict(size=[3, 3, 3], spacing=1, origin=[0, 0, 0], probes=27)
    roots = np.full((3, 3, 3), 255, dtype="<u4")
    roots[1, 1, 1] = 0
    sh = np.zeros((*roots.shape, 4, 3), np.float32)
    sh[2, 2, 2, 0] = 1
    data = Lighting("corner", settings_for("preview", 1, 1), {}, grid, np.zeros(roots.shape, np.uint8),
                    (0, 0, 0), sh=sh, bsp=roots.tobytes())
    normal = np.array([1] * axes + [0] * (3 - axes))
    for d in (0.001, 0.1, 0.25, 0.45):
        point = np.where(normal, 1 - d, 1.5)
        assert _surface(data, point, normal) == [0, 0, 0]


def _colored_planes(grid, faces):
    return _colored_geometry(grid, np.array(faces, np.float32)[:, :, [2, 0, 1]])


def _colored_geometry(grid, triangles):
    field = StaticVisibility(np.ascontiguousarray(triangles, dtype=np.float32))
    shape = grid["size"][::-1]
    bsp = field.probe_bsp(grid["size"], grid["origin"], grid["spacing"])
    sh = np.zeros((*shape, 4, 3), np.float32)
    sh[:, :, 0, 0, 0] = 1
    sh[:, :, -1, 0, 2] = 1
    return Lighting("wall", settings_for("preview", grid["spacing"], 1), {}, grid,
                    np.zeros(shape, np.uint8), (0, 0, 0), sh=sh, bsp=bsp)


def test_wall_on_float32_lattice_excludes_coplanar_probes():
    grid = dict(size=[3, 2, 2], spacing=0.2, origin=[-0.2, 0, 0], probes=12)
    data = _colored_planes(grid, square(0, 0, 0, 10))
    assert _surface(data, [0, 0.1, 0.1], [1, 0, 0]) == pytest.approx([0, 0, 1])
    assert _surface(data, [0, 0.1, 0.1], [-1, 0, 0]) == pytest.approx([1, 0, 0])


def test_receiver_sees_around_finite_wall_edge():
    grid = dict(size=[2, 2, 2], spacing=1, origin=[0, 0, 0], probes=8)
    data = _colored_planes(grid, square(-0.5, 0, 0.5, 1))
    # Wall ends at y=0.5. The segment to (0,1,z) clears its edge at
    # receiver y=0.45, the one to (0,0,z) at y=0.55.
    up = [0, 0, 1]
    assert _surface(data, [0.55, 0.44, 0.5], up) == pytest.approx([0, 0, 1])
    assert 0 < _surface(data, [0.55, 0.46, 0.5], up)[0] < 0.45
    assert _surface(data, [0.55, 0.56, 0.5], up) == pytest.approx([0.45, 0, 0.55])


def _first_cell_masks(data, points):
    refs = np.full(len(points), data._roots[0, 0, 0])
    for _depth in range(16):
        active = refs >= 256
        if not active.any():
            break
        nodes = data._nodes[refs[active] - 256]
        plane = nodes["plane"]
        side = (plane[:, :3] * points[active]).sum(1) + plane[:, 3]
        refs[active] = np.where(side >= 0, nodes["positive"], nodes["negative"])
    return refs


def test_probe_on_wall_is_blocked_for_every_receiver_region():
    # The upper +X, -Y probe lies on the triangle at y=0. The second
    # triangle splits the receivers into regions with different centroids.
    # A hit rounded past the far endpoint used to expose this probe in one.
    grid = dict(size=[2, 2, 2], spacing=1, origin=[0, 0, 0], probes=8)
    data = _colored_geometry(grid, [
        [[1.7, 0, 0.1], [0.2, 0, 1.2], [1.7, 0, 1.2]],
        [[0.1, 0.25, -1], [0.1, -2, 2], [0.1, 0.25, 2]],
    ])
    points = np.array([[0.05, 0.6, 0.5], [0.05, 0.05, 0.5], [0.8, 0.8, 0.5]])
    np.testing.assert_array_equal(_first_cell_masks(data, points), [0xdf, 0x55, 0xce])


def test_thin_or_duplicate_face_cannot_cancel_wall_silhouette():
    # Look just below and above the lower edge from both sides. A sliver
    # one float32 step wide shares that edge with the wall.
    grid = dict(size=[2, 2, 2], spacing=1, origin=[0, 0, 0], probes=8)
    a, b = [-1, 0.5, 0.6], [2, 0.5, 0.6]
    c, d = [-1, 0.5, 2], [2, 0.5, 2]
    wall = [[a, b, c], [b, d, c]]
    points = np.array([[0.5, y, z] for y in (0.75, 0.25) for z in (0.86, 0.95)])
    for extra in ([[a, b, [2, 0.50000006, 0.6]]], [face[::-1] for face in wall]):
        data = _colored_geometry(grid, wall + extra)
        np.testing.assert_array_equal(_first_cell_masks(data, points), [0xcf, 0xcc, 0x3f, 0x33])


def test_faceted_post_visibility_matches_segment_tests_within_split_budget():
    # A vertical section of the Room lamp stem, in cell coordinates.
    # Projecting all shared edges from all corners exhausted the 256 cuts
    # and gave 172 incorrect masks on this sample.
    grid = dict(size=[2, 2, 2], spacing=1, origin=[0, 0, 0], probes=8)
    angles = np.arange(16) * (2 * np.pi / 16)
    ring = np.column_stack((0.25 + 0.1375 * np.cos(angles), 0.5 + 0.1375 * np.sin(angles))).astype(np.float32)
    sides = np.array([
        [[*a, -1], [*b, -1], [*b, 2], [*a, 2]] for a, b in zip(ring, np.roll(ring, -1, axis=0), strict=True)
    ])
    data = _colored_geometry(grid, sides[:, [[0, 1, 2], [0, 2, 3]]].reshape(-1, 3, 3))
    points = np.random.default_rng(42).uniform(0.001, 0.999, (4096, 3))

    # The sides span every possible Z. Intersect the XY segments with
    # the polygon edges independently of the triangle tracer and BSP.
    def cross(a, b):
        return a[..., 0] * b[..., 1] - a[..., 1] * b[..., 0]

    edges = sides[:, 1, :2] - sides[:, 0, :2]
    start = points[:, None, :2]
    offset = ring - start
    expected = np.zeros(len(points), np.uint32)
    for i, corner in enumerate(((0, 0), (1, 0), (0, 1), (1, 1))):
        ray = corner - start
        det = cross(ray, edges)
        t = cross(offset, edges) / det
        u = cross(offset, ray) / det
        blocked = ((t >= 0) & (t <= 1) & (u >= 0) & (u <= 1)).any(axis=1)
        expected[~blocked] |= 0x11 << i
    actual = _first_cell_masks(data, points)
    assert np.count_nonzero(actual != expected) < len(points) // 100


def test_bridge_cuts_preserve_probe_visibility():
    # Reduced from ColdRelay's first bridge span. Inferring adjacency from
    # shared faces produced 1120 vertices at depth 12 on these three triangles
    # and incorrectly exposed the +X probe through the bridge.
    vertices = np.array([
        [71.88429, 56.53393, -6.7266436],
        [72.03749, 56.73107, -6.69236],
        [72.20451, 55.49385, -0.32432508],
        [72.051315, 55.29671, -0.35860825],
        [72.24464, 55.373436, -1.689],
        [72.51105, 55.49926, -1.5519999],
        [72.317276, 55.245, -1.5519999],
    ], np.float32)
    triangles = vertices[[[0, 1, 2], [0, 2, 3], [4, 5, 6]]]
    grid = dict(size=[2, 2, 2], spacing=1, origin=[72, 55, -2], probes=8)
    data = _colored_geometry(grid, triangles)
    # Include both sides of the first cut. Depth-first subdivision spent
    # the whole budget in one subtree and left the other side unpartitioned.
    points = np.array([[0.025, 0.475, 0.475], [0.25, 0.25, 0.25], [0.5, 0.5, 0.5], [0.5, 0.75, 0.9]])
    # Reference masks from the eight receiver-to-probe segment tests.
    np.testing.assert_array_equal(_first_cell_masks(data, points), [0xb9, 0x3b, 0xfe, 0xff])


def test_oblique_triangle_masks_match_segment_intersections():
    rng = np.random.default_rng(42)
    grid = dict(size=[2, 2, 2], spacing=1, origin=[0, 0, 0], probes=8)
    probes = np.indices((2, 2, 2))[::-1].reshape(3, -1).T.astype(float)
    probes[:, 2] += 0.001
    for _ in range(10):
        triangle = rng.uniform(-0.3, 1.3, (1, 3, 3)).astype(np.float32)
        data = _colored_geometry(grid, triangle)
        points = rng.random((2000, 3))
        # Solve a + u*(b-a) + v*(c-a) = point + t*(probe-point)
        # independently of the bake BVH and its intersection code.
        a, b, c = triangle[0].astype(float)
        rays = probes - points[:, None]
        system = np.stack([np.broadcast_to(b-a, rays.shape), np.broadcast_to(c-a, rays.shape), -rays], -1)
        u, v, t = np.linalg.solve(system, (points[:, None] - a)[..., None])[..., 0].transpose(2, 0, 1)
        blocked = (u >= 0) & (v >= 0) & (u + v <= 1) & (t >= 0) & (t <= 1)
        expected = (~blocked) @ (1 << np.arange(8))
        np.testing.assert_array_equal(_first_cell_masks(data, points), expected)
