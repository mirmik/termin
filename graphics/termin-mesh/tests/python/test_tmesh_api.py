import gc
import math
import uuid
from array import array
from concurrent.futures import ThreadPoolExecutor
from threading import Barrier

import numpy as np
import pytest
import termin.mesh
from termin.base._geom_native import Ray3, Vec3


_TRIANGLE_XYZ = (0, 0, 0, 1, 0, 0, 0, 1, 0)
_INVALID_FLOATS = (math.nan, math.inf, 1.0e300, math.ulp(0.0))


def _assert_vec3_approx(actual: Vec3, expected, tol: float = 1e-6) -> None:
    assert tuple(actual) == pytest.approx(tuple(expected), abs=tol)


def test_vertex_layout_building():
    layout = termin.mesh.TcVertexLayout()
    for location, (name, size) in enumerate([("position", 3), ("normal", 3), ("uv", 2)]):
        assert layout.add(name, size, termin.mesh.TcAttribType.FLOAT32, location)

    assert layout.attrib_count == 3
    assert layout.stride == 32
    assert layout.find("uv")["offset"] == 24
    assert layout.attributes == [layout.find(name) for name in ("position", "normal", "uv")]
    assert layout.use_shader_input_locations == 0
    layout.use_shader_input_locations = 1
    assert layout.use_shader_input_locations == 1


def test_skinned_layout_matches_gpu_contract():
    layout = termin.mesh.TcVertexLayout.skinned()
    assert layout.attrib_count == 6
    assert layout.stride == 80
    for location, name in enumerate(("tangent", "joints", "weights"), start=3):
        assert layout.find(name)["location"] == location, name


def _triangle_arrays():
    return np.array(_TRIANGLE_XYZ, dtype=np.float32).reshape(3, 3), np.array([[0, 1, 2]], dtype=np.uint32)


@pytest.mark.parametrize("as_buffer", [False, True], ids=["numpy", "memoryview"])
def test_mesh3_from_shaped_arrays(as_buffer):
    if as_buffer:
        vertices = memoryview(array("f", _TRIANGLE_XYZ)).cast("B").cast("f", (3, 3))
        triangles = memoryview(array("I", [0, 1, 2])).cast("B").cast("I", (1, 3))
    else:
        vertices, triangles = _triangle_arrays()
    mesh = termin.mesh.Mesh3(vertices=vertices, triangles=triangles, name="tri")
    assert mesh.is_valid()
    assert mesh.vertex_count == 3
    assert mesh.triangle_count == 1
    assert mesh.name == "tri"


def test_mesh3_rejects_flat_vertex_buffer_shape():
    triangles = memoryview(array("I", [0, 1, 2])).cast("B").cast("I", (1, 3))
    with pytest.raises(TypeError):
        termin.mesh.Mesh3(vertices=array("f", _TRIANGLE_XYZ), triangles=triangles)


def test_mesh3_transforms_use_vector_geometry_internally():
    vertices = np.array([[1.0, 2.0, 3.0]], dtype=np.float32)
    mesh = termin.mesh.Mesh3(vertices=vertices, triangles=np.empty((0, 3), dtype=np.uint32))

    mesh.translate(2.0, -1.0, 0.5)
    mesh.scale(2.0, 3.0, 4.0)

    np.testing.assert_allclose(mesh.vertices, [[6.0, 3.0, 14.0]])


def test_mesh3_nonuniform_scale_refreshes_existing_normals():
    vertices = np.array(
        [[0.0, 0.0, 0.0], [1.0, 0.0, 1.0], [0.0, 1.0, 1.0]],
        dtype=np.float32,
    )
    triangles = np.array([[0, 1, 2]], dtype=np.uint32)
    mesh = termin.mesh.Mesh3(vertices=vertices, triangles=triangles)
    mesh.compute_normals()

    mesh.scale(2.0, 1.0, 0.5)

    edges = mesh.vertices[mesh.triangles[0, 1:]] - mesh.vertices[mesh.triangles[0, 0]]
    expected = np.cross(edges[0], edges[1])
    expected /= np.linalg.norm(expected)
    np.testing.assert_allclose(mesh.vertex_normals, np.tile(expected, (3, 1)), atol=1e-6)


@pytest.mark.parametrize("meridians, parallels", [(16, 16), (3, 2), (5, 3)])
def test_uv_sphere_has_non_degenerate_outward_faces_and_finite_vertex_data(
    meridians: int,
    parallels: int,
):
    mesh = termin.mesh.UVSphereMesh(n_meridians=meridians, n_parallels=parallels)
    vertices = mesh.vertices
    triangles = mesh.triangles
    assert len(triangles) == 2 * meridians * (parallels - 1)
    assert np.all(np.diff(np.sort(triangles, axis=1), axis=1) != 0)

    face_points = vertices[triangles]
    face_normals = np.cross(face_points[:, 1] - face_points[:, 0], face_points[:, 2] - face_points[:, 0])
    areas_twice = np.linalg.norm(face_normals, axis=1)
    assert np.all(areas_twice > 1e-6)
    centroids = face_points.mean(axis=1)
    assert np.all(np.einsum("ij,ij->i", face_normals, centroids) > 0.0)
    assert np.isfinite(mesh.vertex_normals).all()
    assert np.isfinite(mesh.tangents).all()


@pytest.fixture
def interleaved_triangle():
    # Keep mutable vertex data private to each publication test.
    vertices = np.array([
        [0, 0, 0, 0, 0, 1, 0, 0],
        [1, 0, 0, 0, 0, 1, 1, 0],
        [0, 1, 0, 0, 0, 1, 0, 1],
    ], dtype=np.float32)
    return vertices, np.arange(3, dtype=np.uint32), termin.mesh.TcVertexLayout.pos_normal_uv()


def test_mesh_registry_set_data_creates_default_submesh(interleaved_triangle):
    handle = termin.mesh.tc_mesh_get_or_create(str(uuid.uuid4()))
    assert handle.is_valid
    assert termin.mesh.tc_mesh_contains(handle.uuid)
    vertices, indices, layout = interleaved_triangle
    assert termin.mesh.tc_mesh_set_data(handle, vertices.ravel(), 3, layout, indices, "pytest-mesh")
    assert handle.vertex_count == 3
    assert handle.index_count == 3
    assert handle.submesh_count == 1
    submesh = handle.submesh_at(0)
    assert submesh is not None
    assert submesh.first_index == 0
    assert submesh.index_count == 3
    assert submesh.material_slot == 0
    assert termin.mesh.tc_mesh_count() >= 1

    all_info = termin.mesh.tc_mesh_get_all_info()
    assert any(info["uuid"] == handle.uuid for info in all_info)


def test_tc_mesh_submesh_ranges_and_material_slots(interleaved_triangle):
    left, _, layout = interleaved_triangle
    right = left.copy()
    right[:, 0] += 2
    vertices = np.vstack([left, right]).ravel()
    indices = np.arange(6, dtype=np.uint32)
    submeshes = [
        termin.mesh.TcSubmesh(first_index=0, index_count=3, material_slot=0, name="left"),
        termin.mesh.TcSubmesh(first_index=3, index_count=3, material_slot=1, name="right"),
    ]

    handle = termin.mesh.TcMesh.from_interleaved_with_submeshes(
        vertices, 6, indices, layout, submeshes, "pytest-submesh-mesh", str(uuid.uuid4()),
    )
    assert handle.is_valid
    assert handle.submesh_count == 2
    for slot, name in enumerate(("left", "right")):
        section = handle.submesh_at(slot)
        assert section is not None
        assert section.first_index == 3 * slot
        assert section.index_count == 3
        assert section.material_slot == slot
        assert section.name == name


def test_morph_inputs_have_distinct_ids_and_readonly_target_major_views():
    vertices = np.zeros((3, 8), dtype=np.float32)
    indices = np.arange(3, dtype=np.uint32)
    layout = termin.mesh.TcVertexLayout.pos_normal_uv()
    args = (vertices, 3, indices, layout, [])
    deltas = np.arange(18, dtype=np.float32).reshape(2, 3, 3)
    weights = np.array([0.25, -0.125], dtype=np.float32)
    create = termin.mesh.TcMesh.from_interleaved_with_submeshes
    base = create(*args)
    morph = create(*args, morph_positions=deltas, morph_weights=weights)
    zero = create(*args, morph_positions=deltas)
    assert base.mesh.morph_target_count == 0 and base.mesh.morph_positions is None
    assert len({morph.uuid, base.uuid, zero.uuid}) == 3
    assert morph.mesh.morph_target_count == 2
    assert np.array_equal(morph.mesh.morph_weights, weights)
    assert np.array_equal(morph.mesh.morph_normals, np.zeros_like(deltas))
    assert np.array_equal(zero.mesh.morph_weights, np.zeros_like(weights))
    retained = morph.mesh.morph_positions
    assert not retained.flags.writeable
    morph._replace_content(base, morph.version)
    del morph
    assert np.array_equal(retained, deltas)
    with pytest.raises(ValueError, match="morph deltas"):
        create(*args, morph_normals=deltas[:, :2, :])
    with pytest.raises(ValueError, match="morph deltas"):
        termin.mesh.TcMeshDraft.from_interleaved(*args, morph_positions=deltas, morph_weights=weights[:1])


def _tc_mesh(vertices, triangles):
    mesh = termin.mesh.Mesh3(vertices=vertices, triangles=triangles)
    return termin.mesh.TcMesh.from_mesh3(mesh, uuid=str(uuid.uuid4()))


def _triangle_tc_mesh():
    return _tc_mesh(*_triangle_arrays())


def test_mesh_data_view_survives_temporary_handle_and_pool_growth():
    view = _triangle_tc_mesh().mesh
    expected_uuid = view.uuid
    extra = [termin.mesh.TcMesh.get_or_create(str(uuid.uuid4())) for _ in range(128)]
    assert view.uuid == expected_uuid
    assert view.vertex_count == 3
    np.testing.assert_array_equal(view.get_indices_buffer(), [0, 1, 2])
    assert all(mesh.is_valid for mesh in extra)


def _mesh_records(key):
    return [info for info in termin.mesh.tc_mesh_get_all_info() if info["uuid"] == key]


def test_python_mesh_record_owners_and_detached_geometry(interleaved_triangle):
    key = str(uuid.uuid4())
    owner = termin.mesh.tc_mesh_declare(key, "record")
    assert _mesh_records(key)[0]["ref_count"] == 1
    second = termin.mesh.tc_mesh_declare(key)
    third = termin.mesh.tc_mesh_get_or_create(key)
    fourth = termin.mesh.TcMesh.from_uuid(key)
    assert _mesh_records(key)[0]["ref_count"] == 4
    del second, third, fourth
    gc.collect()
    assert _mesh_records(key)[0]["ref_count"] == 1

    vertices, indices, layout = interleaved_triangle
    assert termin.mesh.tc_mesh_set_data(owner, vertices, 3, layout, indices)
    held = owner.mesh
    assert held.ref_count == 1
    old_key = held.version_key
    old_section = held.submesh_at(0)
    old_section.index_count = 1
    assert held.submesh_at(0).index_count == 3
    vertices[1, 0] = 5
    assert termin.mesh.tc_mesh_set_data(owner, vertices, 3, layout, indices)
    assert owner.mesh.version == held.version + 1
    assert owner.mesh.vertices[1, 0] == 5
    assert held.vertices[1, 0] == 1
    assert owner._unpublish()
    assert termin.mesh.tc_mesh_get(key) is None
    del owner
    gc.collect()
    assert _mesh_records(key) == []
    assert held.ref_count == 0
    replacement = termin.mesh.TcMesh.get_or_create(key)
    assert termin.mesh.tc_mesh_set_data(replacement, vertices, 3, layout, indices)
    assert replacement.mesh.version_key != old_key
    assert held.vertices[1, 0] == 1
    np.testing.assert_array_equal(held.triangles, [[0, 1, 2]])
    del held
    gc.collect()
    assert _mesh_records(key)[0]["ref_count"] == 1
    del replacement
    gc.collect()
    assert _mesh_records(key) == []


def test_python_readers_keep_geometry_after_the_last_wrapper_is_released(interleaved_triangle):
    key = str(uuid.uuid4())
    owner = termin.mesh.tc_mesh_declare(key, "parallel")
    vertices, indices, layout = interleaved_triangle
    assert termin.mesh.tc_mesh_set_data(owner, vertices, 3, layout, indices)
    phase = Barrier(3, timeout=10)

    def read():
        view = termin.mesh.TcMesh.from_uuid(key).mesh
        phase.wait()
        phase.wait()
        assert view.version == 1
        assert view.vertices[1, 0] == 1
        assert view.triangles[0, 2] == 2
        return view

    with ThreadPoolExecutor(max_workers=2) as pool:
        readers = [pool.submit(read) for _ in range(2)]
        phase.wait()
        vertices[1, 0] = 5
        assert termin.mesh.tc_mesh_set_data(owner, vertices, 3, layout, indices)
        assert owner.mesh.vertices[1, 0] == 5
        assert owner._unpublish()
        del owner
        gc.collect()
        assert _mesh_records(key) == []
        phase.wait()
        for reader in readers:
            assert reader.result().ref_count == 0


def test_rejected_short_vertex_buffer_preserves_geometry():
    owner = _triangle_tc_mesh()
    before = owner.mesh
    with pytest.raises(ValueError, match="shorter"):
        termin.mesh.tc_mesh_set_data(
            owner, np.zeros(2, dtype=np.float32), 3, before.layout, before.get_indices_buffer()
        )
    assert owner.mesh.version_key == before.version_key


def _raw_ray(origin: Vec3, direction: Vec3) -> Ray3:
    ray = Ray3()
    ray.origin = origin
    ray.direction = direction
    return ray


def test_tc_mesh_raycast_returns_typed_read_only_hit():
    mesh = _triangle_tc_mesh()
    hit = mesh.raycast(Ray3(Vec3(0.25, 0.25, 1.0), Vec3.down()))

    assert isinstance(hit, termin.mesh.TcMeshRayHit)
    assert isinstance(hit.distance, float)
    assert isinstance(hit.position, Vec3)
    assert isinstance(hit.normal, Vec3)
    assert isinstance(hit.barycentric, Vec3)
    assert hit.distance == pytest.approx(1.0)
    _assert_vec3_approx(hit.position, (0.25, 0.25, 0.0))
    _assert_vec3_approx(hit.normal, (0.0, 0.0, 1.0))
    _assert_vec3_approx(hit.barycentric, (0.5, 0.25, 0.25))
    assert hit.triangle_index == 0
    assert hit.indices == (0, 1, 2)
    assert isinstance(hit.indices, tuple)

    with pytest.raises(AttributeError):
        hit.distance = 2.0
    with pytest.raises(AttributeError):
        hit.position = Vec3.zero()
    with pytest.raises(AttributeError):
        hit.indices = (2, 1, 0)


@pytest.mark.parametrize("direction_scale", [0.25, 4.0, 1.0e300])
def test_tc_mesh_raycast_distance_is_metric_for_non_unit_ray(direction_scale: float):
    mesh = _triangle_tc_mesh()
    origin = Vec3(0.25, 0.25, 1.0)
    ray = _raw_ray(origin, Vec3(0.0, 0.0, -direction_scale))

    hit = mesh.raycast(ray)

    assert hit is not None
    assert hit.distance == pytest.approx(1.0)
    normalized_direction = ray.direction.try_normalized()
    assert normalized_direction is not None
    _assert_vec3_approx(hit.position, origin + normalized_direction * hit.distance)


@pytest.mark.parametrize("distance", [-1.0, 1.0])
def test_raycast_range_includes_endpoints_without_expanding_to_adjacent_floats(distance):
    mesh = _triangle_tc_mesh()
    ray = Ray3(Vec3(0.25, 0.25, distance), Vec3.down())
    hit = mesh.raycast(ray, min_distance=distance, max_distance=distance)
    assert hit is not None
    assert hit.distance == pytest.approx(distance)
    _assert_vec3_approx(hit.position, (0.25, 0.25, 0.0))

    # Both neighbouring doubles round to the hit in float32.
    for toward in (-math.inf, math.inf):
        neighbor = math.nextafter(distance, toward)
        assert mesh.raycast(ray, neighbor, neighbor) is None
        assert mesh.raycast(ray, min(distance, neighbor), max(distance, neighbor)) is not None
    assert mesh.raycast(ray, distance - 1.0, distance - 0.001) is None


def test_tc_mesh_raycast_reports_miss_and_rejects_old_flat_signature():
    mesh = _triangle_tc_mesh()

    assert mesh.raycast(Ray3(Vec3(2.0, 2.0, 1.0), Vec3.down())) is None
    with pytest.raises(TypeError):
        mesh.raycast((0.25, 0.25, 1.0), (0.0, 0.0, -1.0))


@pytest.mark.parametrize("x", _INVALID_FLOATS)
def test_raycast_rejects_unrepresentable_origin(x):
    ray = _raw_ray(Vec3(x, 0.25, 1.0), Vec3.down())
    assert _triangle_tc_mesh().raycast(ray) is None


@pytest.mark.parametrize("direction", [
    Vec3.zero(), Vec3(math.nan, 0.0, -1.0), Vec3(math.inf, 0.0, -1.0),
], ids=["zero", "nan", "infinite"])
def test_raycast_rejects_invalid_direction(direction):
    ray = _raw_ray(Vec3(0.25, 0.25, 1.0), direction)
    assert _triangle_tc_mesh().raycast(ray) is None


@pytest.mark.parametrize("lower, upper", [
    (math.nan, 2.0), (0.0, math.inf), (2.0, 1.0), (-1.0e300, 2.0), (0.0, 1.0e300),
])
def test_raycast_rejects_invalid_range(lower, upper):
    ray = Ray3(Vec3(0.25, 0.25, 1.0), Vec3.down())
    assert _triangle_tc_mesh().raycast(ray, min_distance=lower, max_distance=upper) is None


def _box(width=3.0, depth=3.0, *, split_vertices=False):
    x, y = width / 2, depth / 2
    vertices = np.array([
        [-x, -y, 0.5], [x, -y, 0.5], [x, y, 0.5], [-x, y, 0.5],
        [-x, -y, 3.5], [x, -y, 3.5], [x, y, 3.5], [-x, y, 3.5],
    ], dtype=np.float32)
    # Top starts at triangle 0, front (-Y) at 4 and right (+X) at 6.
    faces = np.array([
        [4, 5, 6, 7], [0, 3, 2, 1], [0, 1, 5, 4],
        [1, 2, 6, 5], [2, 3, 7, 6], [3, 0, 4, 7],
    ], dtype=np.uint32)
    triangles = faces[:, [0, 1, 2, 0, 2, 3]].reshape(-1, 3)
    if split_vertices:
        vertices = vertices[triangles.ravel()]
        triangles = np.arange(triangles.size, dtype=np.uint32).reshape(-1, 3)
    return _tc_mesh(vertices, triangles)


@pytest.fixture
def cube():
    return _box()


@pytest.fixture
def wall():
    return _box(width=20, depth=1, split_vertices=True)


def _assert_edge(hit, point, distance, *, tol=1e-6):
    assert hit is not None
    _assert_vec3_approx(hit.point, point, tol)
    assert hit.distance == pytest.approx(distance, abs=tol)


def test_surface_edge_queries_return_typed_read_only_hits(cube):
    point = Vec3(1.3, 0.0, 3.5)
    hits = (
        cube.find_surface_edge(start_triangle=0, point=point, normal=Vec3.up()),
        cube.find_surface_edge_aligned(
            start_triangle=0, point=point, normal=Vec3.up(),
            edge_direction=Vec3.unit_y(), max_angle_degrees=0.0,
        ),
        cube.find_nearest_surface_edge(point=point),
    )
    for hit in hits:
        assert type(hit) is termin.mesh.TcMeshSurfaceEdgeHit
        assert isinstance(hit.point, Vec3)
        assert isinstance(hit.indices, tuple)
        assert len(hit.indices) == 2
        assert all(isinstance(index, int) for index in hit.indices)
        assert isinstance(hit.distance, float)
        assert isinstance(hit.side, int)
        _assert_edge(hit, (1.5, 0.0, 3.5), 0.2)

    hit = hits[0]
    with pytest.raises(AttributeError):
        hit.point = Vec3.zero()
    with pytest.raises(AttributeError):
        hit.indices = (0, 1)
    with pytest.raises(AttributeError):
        hit.distance = 1.0
    with pytest.raises(AttributeError):
        hit.side = 0
    with pytest.raises(TypeError):
        hit["point"]


@pytest.mark.parametrize("scale", [1.0e-300, 1.0e300])
def test_surface_edge_query_direction_magnitude_is_ignored(cube, scale):
    point = Vec3(1.3, 0.0, 3.5)
    up = Vec3(0.0, 0.0, scale)
    for hit in (
        cube.find_surface_edge(0, point, up, up=up),
        cube.find_surface_edge_aligned(0, point, up, Vec3(0.0, scale, 0.0), 0.0, up=up),
        cube.find_nearest_surface_edge(point, up=up),
    ):
        _assert_edge(hit, (1.5, 0.0, 3.5), 0.2)


@pytest.mark.parametrize("x", _INVALID_FLOATS)
def test_surface_edge_queries_reject_unrepresentable_points(cube, x):
    point = Vec3(x, 0.0, 3.5)
    assert cube.find_surface_edge(0, point, Vec3.up()) is None
    assert cube.find_nearest_surface_edge(point) is None


@pytest.mark.parametrize("direction", [
    Vec3.zero(), Vec3(math.nan, 0.0, 1.0), Vec3(math.inf, 0.0, 1.0),
], ids=["zero", "nan", "infinite"])
def test_surface_edge_queries_reject_invalid_directions(cube, direction):
    point = Vec3(1.3, 0.0, 3.5)
    assert cube.find_surface_edge(0, point, normal=direction) is None
    assert cube.find_surface_edge(0, point, Vec3.up(), up=direction) is None
    assert cube.find_surface_edge_aligned(0, point, Vec3.up(), direction, 10.0) is None
    assert cube.find_nearest_surface_edge(point, up=direction) is None


@pytest.mark.parametrize("metric", [
    Vec3.zero(), Vec3(-1.0, 1.0, 1.0), Vec3(1.0e-9, 1.0, 1.0),
    *(Vec3(x, 1.0, 1.0) for x in _INVALID_FLOATS),
], ids=["zero", "negative", "below-floor", "nan", "infinite", "overflow", "underflow"])
def test_surface_edge_rejects_invalid_metric(cube, metric):
    assert cube.find_surface_edge(0, Vec3(1.3, 0.0, 3.5), Vec3.up(), metric=metric) is None


@pytest.mark.parametrize("x, scale", [
    (np.finfo(np.float32).max, 2.0),
    (np.finfo(np.float32).smallest_subnormal, 1.0e-8),
], ids=["overflow", "underflow"])
def test_surface_edge_rejects_unrepresentable_metric_product(cube, x, scale):
    point = Vec3(float(x), 0.0, 3.5)
    assert cube.find_surface_edge(0, point, Vec3.up(), metric=Vec3(scale, 1.0, 1.0)) is None


@pytest.mark.parametrize("angle", [
    math.nan, math.inf, -math.inf, -0.001, -math.ulp(0.0), math.nextafter(90.0, math.inf), 90.001,
])
def test_surface_edge_aligned_query_rejects_invalid_angle(cube, angle):
    assert cube.find_surface_edge_aligned(0, Vec3(1.3, 0.0, 3.5), Vec3.up(), Vec3.unit_y(), angle) is None


def test_surface_edge_queries_reject_invalid_handle_and_start_triangle(cube):
    assert termin.mesh.TcMesh().find_nearest_surface_edge(point=Vec3.zero()) is None
    invalid = cube.triangle_count
    point = Vec3(1.3, 0.0, 3.5)
    assert cube.find_surface_edge(invalid, point, Vec3.up()) is None
    assert cube.find_surface_edge_aligned(invalid, point, Vec3.up(), Vec3.unit_y(), 10.0) is None


def test_surface_edge_query_loads_declared_mesh_before_validating_start_triangle(interleaved_triangle):
    mesh_uuid = str(uuid.uuid4())
    declared = termin.mesh.tc_mesh_declare(mesh_uuid, "surface-edge-lazy")
    vertices, indices, layout = interleaved_triangle

    def load_mesh(context):
        assert context.uuid == mesh_uuid
        assert context.matches(declared)
        return termin.mesh.TcMeshDraft.from_interleaved(vertices, 3, indices, layout, [])

    assert not termin.mesh.tc_mesh_is_loaded(declared)
    token = termin.mesh.tc_mesh_register_loader(load_mesh)
    try:
        hit = declared.find_surface_edge(
            start_triangle=0,
            point=Vec3(0.25, 0.125, 0.0),
            normal=Vec3.up(),
        )
    finally:
        assert termin.mesh.tc_mesh_unregister_loader(token)

    assert termin.mesh.tc_mesh_is_loaded(declared)
    _assert_edge(hit, (0.25, 0.0, 0.0), 0.125)


@pytest.mark.parametrize("along", [-1.0, 0.0, 1.0])
@pytest.mark.parametrize("x,y", [(1, 0), (-1, 0), (0, 1), (0, -1)], ids=["right", "left", "back", "front"])
def test_surface_edge_query_finds_symmetric_top_cube_edges(cube, x, y, along):
    outward = Vec3(x, y, 0)
    center_line = Vec3(-y * along, x * along, 3.5)
    point = center_line + outward * 1.3
    edge = cube.find_surface_edge(0, point, Vec3.up())
    _assert_edge(edge, center_line + outward * 1.5, 0.2)


def test_surface_edge_query_ignores_unshared_internal_diagonal():
    mesh = _box(split_vertices=True)
    edge = mesh.find_surface_edge(0, Vec3(0.1, 0.0, 3.5), Vec3.up())
    _assert_edge(edge, (1.5, 0.0, 3.5), 1.4)


def test_surface_edge_query_finds_nearest_edge_on_vertical_surface(cube):
    edge = cube.find_surface_edge(6, Vec3(1.5, 0.0, 2.5), Vec3.unit_x())
    _assert_edge(edge, (1.5, 0.0, 3.5), 1.0)


def test_surface_edge_metric_affects_distance_and_direction_but_keeps_local_coordinates(cube):
    point = Vec3(0.9, 1.3, 3.5)
    metric = Vec3(0.1, 1.0, 1.0)
    # The diagonal is 45 degrees from Y locally and about 6 degrees in the metric.
    diagonal = Vec3(1.0, 1.0, 0.0)
    assert cube.find_surface_edge_aligned(0, point, Vec3.up(), diagonal, 10.0) is None
    for hit in (
        cube.find_surface_edge(0, point, Vec3.up(), metric=metric),
        cube.find_surface_edge_aligned(0, point, Vec3.up(), diagonal, 10.0, metric=metric),
    ):
        _assert_edge(hit, (1.5, 1.3, 3.5), 0.06)


def test_surface_edge_queries_preserve_tilted_coplanar_connectivity_with_anisotropic_metric():
    mesh = _tc_mesh(
        np.array([[0, 0, 0], [1, -1, 0], [1, -1, 1], [0, 0, 1]], dtype=np.float32),
        np.array([[0, 1, 2], [0, 2, 3]], dtype=np.uint32),
    )
    point = Vec3(0.6, -0.6, 0.4)
    metric = Vec3(100.0, 1.0, 1.0)
    for hit in (
        mesh.find_surface_edge(0, point, Vec3(-1.0, -1.0, 0.0), up=Vec3.unit_z(), metric=metric),
        mesh.find_nearest_surface_edge(point, up=Vec3.unit_z(), metric=metric),
    ):
        _assert_edge(hit, (0.6, -0.6, 0.0), 0.4, tol=1e-5)
        assert hit.indices == (0, 1)


def test_wall_top_short_edge_is_found_with_or_without_a_start_triangle(wall):
    point = Vec3(-9.8, 0.0, 3.5)
    for hit in (wall.find_surface_edge(0, point, Vec3.up()), wall.find_nearest_surface_edge(point)):
        _assert_edge(hit, (-10.0, 0.0, 3.5), 0.2)


def test_wall_front_finds_short_vertical_edge_near_end(wall):
    edge = wall.find_surface_edge(4, Vec3(-9.8, -0.5, 2.0), Vec3(0.0, -1.0, 0.0))
    _assert_edge(edge, (-10.0, -0.5, 2.0), 0.2)
    assert edge.side == -1


def test_wall_direction_filter_selects_distant_end_over_nearby_top(wall):
    point = Vec3(-5.0, -0.5, 3.3)
    normal = Vec3(0.0, -1.0, 0.0)
    _assert_edge(wall.find_surface_edge(4, point, normal), (-5.0, -0.5, 3.5), 0.2)
    vertical = wall.find_surface_edge_aligned(4, point, normal, Vec3.up(), 10.0)
    _assert_edge(vertical, (-10.0, -0.5, 3.3), 5.0)
    assert vertical.side == -1
    assert wall.find_surface_edge_aligned(4, point, normal, Vec3.unit_y(), 10.0) is None
