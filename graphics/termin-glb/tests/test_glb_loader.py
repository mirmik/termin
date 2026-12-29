import numpy as np
import pytest

from glb_mesh_fixtures import GlbBuffer, write_glb, write_gltf
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.geombase import Mat44
from termin.glb import NativeStaticMeshDocument, loader as glb_loader_module
from termin.glb.loader import (
    GLBNodeData,
    GLBSkinData,
    _build_scene_data,
    _read_accessor,
    load_glb_file,
    load_glb_file_normalized,
)
from termin.glb_adapters.asset import GLBAsset
from termin.glb_adapters.instantiator import _glb_mesh_to_tc_mesh, _populate_tc_skeleton_from_glb


def _indexed_mesh(buffer, positions, uvs, *index_sets):
    attributes = {
        "POSITION": buffer.add(positions),
        "NORMAL": buffer.add([(0, 0, 1)] * len(positions)),
        "TEXCOORD_0": buffer.add(uvs),
    }
    return {
        "name": "IndexedMesh",
        "primitives": [
            {"attributes": attributes, "indices": buffer.add(indices, 5123)} for indices in index_sets
        ],
    }


@pytest.fixture
def triangle_gltf(tmp_path):
    buffer = GlbBuffer()
    mesh = _indexed_mesh(
        buffer, [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [(0, 0), (1, 0), (0, 1)], [0, 1, 2],
    )
    mesh["primitives"][0]["material"] = 0
    (tmp_path / "triangle.png").write_bytes(b"\x89PNG\r\n\x1a\n")
    return write_gltf(
        tmp_path, buffer, scene=0, scenes=[{"nodes": [0]}],
        nodes=[{"mesh": 0, "name": "TriangleNode"}], meshes=[mesh],
        textures=[{"source": 0}], images=[{"uri": "triangle.png", "mimeType": "image/png"}],
        materials=[{
            "name": "TriangleMaterial",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 0},
                "metallicFactor": 0.25, "roughnessFactor": 0.75,
            },
            "normalTexture": {"index": 0, "scale": 0.5},
            "occlusionTexture": {"index": 0}, "emissiveTexture": {"index": 0},
            "emissiveFactor": [0.1, 0.2, 0.3],
        }],
    )


def test_load_gltf_with_external_bin_and_texture(triangle_gltf):
    scene = load_glb_file(triangle_gltf)
    [mesh] = scene.meshes
    [texture] = scene.textures
    [material] = scene.materials
    assert mesh.name == "IndexedMesh"
    assert mesh.vertices.shape == (3, 3)
    assert mesh.uvs.shape == (3, 2)
    assert texture.index == texture.image_index == 0
    assert texture.name == "Texture_0"
    assert texture.source_path == triangle_gltf.parent / "triangle.png"
    assert texture.data.startswith(b"\x89PNG")
    assert texture.sampler_index is None
    assert texture.sampler == {}
    assert material.base_color_texture == material.metallic_roughness_texture == 0
    assert material.normal_texture == material.occlusion_texture == material.emissive_texture == 0
    assert material.metallic_factor == 0.25
    assert material.roughness_factor == 0.75
    assert material.normal_scale == 0.5
    assert material.emissive_factor.tolist() == pytest.approx([0.1, 0.2, 0.3])


def test_load_gltf_primitive_without_material_uses_default_material(tmp_path):
    buffer = GlbBuffer()
    primitive = {"attributes": {"POSITION": buffer.add([(0, 0, 0), (1, 0, 0), (0, 1, 0)])}}
    path = write_gltf(tmp_path, buffer, meshes=[{"primitives": [primitive]}], materials=[{"name": "Unused"}])

    scene = load_glb_file(path)
    assert len(scene.materials) == 1
    assert scene.meshes[0].material_index == scene.meshes[0].submeshes[0].material_index == -1


def test_load_gltf_webp_texture_extension_from_buffer_view(tmp_path):
    image_bytes = b"RIFF\x0c\x00\x00\x00WEBPVP8 "
    buffer = GlbBuffer()
    image = {"bufferView": buffer.view(image_bytes), "mimeType": "image/webp", "name": "EmbeddedWebP"}
    path = write_gltf(
        tmp_path, buffer, extensionsUsed=["EXT_texture_webp"], images=[image],
        materials=[{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
        textures=[{"extensions": {"EXT_texture_webp": {"source": 0}}, "sampler": 0}],
        samplers=[{"wrapS": 33071}],
    )

    scene = load_glb_file(path)
    [texture] = scene.textures
    assert texture.index == scene.materials[0].base_color_texture == 0
    assert texture.name == "EmbeddedWebP"
    assert texture.mime_type == "image/webp"
    assert texture.data == image_bytes
    assert texture.sampler_index == 0
    assert texture.sampler == {"wrapS": 33071}


def test_load_gltf_multi_primitive_mesh_as_submeshes(tmp_path, monkeypatch):
    buffer = GlbBuffer()
    positions = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (2, 0, 0), (3, 0, 0), (2, 1, 0)]
    mesh = _indexed_mesh(buffer, positions, [(0, 0)] * 6, [0, 1, 2], [3, 4, 5])
    for index, primitive in enumerate(mesh["primitives"]):
        primitive["material"] = index
    path = write_gltf(
        tmp_path, buffer, meshes=[mesh], materials=[{"name": "Red", "doubleSided": True}, {"name": "Blue"}],
    )
    messages = []
    monkeypatch.setattr(glb_loader_module.log, "info", messages.append)

    scene = load_glb_file(path)
    [loaded] = scene.meshes
    assert [material.double_sided for material in scene.materials] == [True, False]
    np.testing.assert_array_equal(loaded.vertices, positions)
    assert loaded.indices.tolist() == [0, 1, 2, 3, 4, 5]
    assert [(s.first_index, s.index_count, s.material_index, s.material_slot) for s in loaded.submeshes] == [
        (0, 3, 0, 0), (3, 3, 1, 1),
    ]
    assert scene.mesh_index_map[0] == [0]

    # The two primitives refer to the same vertex stream. The trace distinguishes
    # their total input count from the number of vertices actually published.
    events = [msg.split() for msg in messages if msg.startswith("[GLBLoad] ")]
    phases = [event[1] for event in events]
    markers = ("begin", "primitive-begin", "assemble-indexed-begin", "assemble-indexed-end", "complete")
    indices = [phases.index(name) for name in markers]
    assert indices == sorted(indices)
    summary = events[phases.index("assemble-indexed-end")]
    assert {"source_vertices=12", "source_indices=6", "vertices=6"} <= set(summary)
    assert {"duration_ms", "thread"} <= {field.partition("=")[0] for field in summary}


def test_load_gltf_preserves_source_indexing_and_uv_seams(tmp_path):
    # The triangles share vertex 2, but the coincident vertices 0 and 4 have distinct UVs.
    positions = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (0, 0, 0)]
    uvs = [(0, 0), (1, 0), (1, 1), (0, 1), (0.25, 0)]
    indices = [0, 1, 2, 4, 2, 3]
    buffer = GlbBuffer()
    mesh = _indexed_mesh(buffer, positions, uvs, indices)

    [loaded] = load_glb_file(write_gltf(tmp_path, buffer, meshes=[mesh])).meshes
    np.testing.assert_array_equal(loaded.vertices, positions)
    np.testing.assert_array_equal(loaded.uvs, uvs)
    assert loaded.indices.tolist() == indices
    assert loaded.submeshes[0].index_count == len(indices)


def test_legacy_skeleton_publisher_uses_column_major_inverse_bind_storage():
    from termin.skeleton import TcSkeleton

    node = GLBNodeData(
        name="Joint",
        children=[],
        mesh_index=None,
        translation=np.zeros(3, dtype=np.float32),
        rotation=np.asarray([0.0, 0.0, 0.0, 1.0], dtype=np.float32),
        scale=np.ones(3, dtype=np.float32),
    )
    inverse_bind = np.eye(4, dtype=np.float32)
    inverse_bind[:3, 3] = (-2.0, -3.0, -4.0)
    skin = GLBSkinData(
        name="Skin",
        joint_node_indices=[0],
        inverse_bind_matrices=inverse_bind.reshape(1, 4, 4),
    )
    skeleton = TcSkeleton.create("LegacyColumnMajor")

    assert _populate_tc_skeleton_from_glb(skeleton, skin, [node])
    inverse_bind_matrix = skeleton.bones[0]["inverse_bind_matrix"]
    assert isinstance(inverse_bind_matrix, Mat44)
    assert (
        inverse_bind_matrix[3, 0],
        inverse_bind_matrix[3, 1],
        inverse_bind_matrix[3, 2],
    ) == pytest.approx((-2.0, -3.0, -4.0))


def test_glb_mesh_to_tc_mesh_generates_tangent_layout(triangle_gltf):
    scene_data = load_glb_file(triangle_gltf)
    tc_mesh = _glb_mesh_to_tc_mesh(scene_data.meshes[0], "pytest-glb-tangent-layout")

    assert tc_mesh.is_valid
    mesh_data = tc_mesh.mesh
    assert mesh_data.layout.find("tangent") is not None
    assert mesh_data.stride == 48
    vertices = np.asarray(mesh_data.get_vertices_buffer()).reshape((-1, 12))
    np.testing.assert_allclose(vertices[:, 8:12], [[1.0, 0.0, 0.0, 1.0]] * 3)


def test_glb_asset_loads_gltf_from_source_path(triangle_gltf):
    manager = DefaultResourceManager()
    asset = GLBAsset(scene_data=None, name="triangle", source_path=triangle_gltf)
    asset.set_resource_manager(manager)

    assert asset.ensure_loaded()
    assert len(asset.scene_data.meshes) == 1


def _matrix_to_gltf_values(matrix: np.ndarray) -> list[float]:
    return matrix.T.reshape(-1).tolist()


def _matrix_from_trs(translation, quaternion, scale) -> np.ndarray:
    x, y, z, w = quaternion
    rotation = np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
    ], dtype=np.float32)
    matrix = np.eye(4, dtype=np.float32)
    matrix[:3, :3] = rotation @ np.diag(scale)
    matrix[:3, 3] = translation
    return matrix


def test_load_gltf_decomposes_column_major_matrix_before_coordinate_conversion(tmp_path):
    source = np.array([[0, -3, 0, 1], [2, 0, 0, 2], [0, 0, 4, 3], [0, 0, 0, 1]], dtype=float)
    y_to_z = np.array([[1, 0, 0, 0], [0, 0, -1, 0], [0, 1, 0, 0], [0, 0, 0, 1]])
    path = write_gltf(
        tmp_path, scene=0, scenes=[{"nodes": [0]}], nodes=[{"matrix": _matrix_to_gltf_values(source)}],
    )

    for loader, expected in ((load_glb_file, source), (load_glb_file_normalized, y_to_z @ source @ y_to_z.T)):
        node = loader(path).nodes[0]
        np.testing.assert_allclose(_matrix_from_trs(node.translation, node.rotation, node.scale), expected, atol=1e-5)


@pytest.mark.parametrize("backend", ["python", "cgltf"])
@pytest.mark.parametrize("sx,sy,sz", [
    (-2, 3, 4),
    (0, 3, 4), (2, 0, 4), (2, 3, 0),
    (2, 0, 0), (0, 3, 0), (0, 0, 4),
    (0, 0, 0),
])
def test_load_gltf_decomposes_reflected_and_zero_scale_matrix_nodes(tmp_path, backend, sx, sy, sz):
    rotation = np.array([[2, -10, 11], [14, 5, 2], [-5, 10, 10]]) / 15
    source = np.eye(4)
    source[:3, :3] = rotation @ np.diag([sx, sy, sz])
    source[:3, 3] = [4, 5, 6]
    path = write_glb(tmp_path / "matrix-rank.glb", {
        "asset": {"version": "2.0"},
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"matrix": _matrix_to_gltf_values(source)}],
    }, b"")

    def read_trs():
        if backend == "python":
            node = load_glb_file(path).nodes[0]
            return node.translation, node.rotation, node.scale
        node = NativeStaticMeshDocument(path).prepared_rig_data(convert_to_z_up=False)["nodes"][0]
        return node["translation"], node["rotation"], node["scale"]

    translation, quaternion, restored_scale = read_trs()
    assert np.linalg.norm(quaternion) == pytest.approx(1.0, abs=1e-6)
    np.testing.assert_allclose(_matrix_from_trs(translation, quaternion, restored_scale), source, atol=1e-5)
    _, second_quaternion, second_scale = read_trs()
    np.testing.assert_array_equal(quaternion, second_quaternion)
    np.testing.assert_array_equal(restored_scale, second_scale)


@pytest.mark.parametrize("convert_to_z_up,blender_z_up_fix", [
    (False, False), (True, False), (False, True), (True, True),
])
def test_portable_nodes_normalize_authored_rotations_before_float32_and_pose_fixes(
    tmp_path, convert_to_z_up, blender_z_up_fix,
):
    directions = np.asarray([[1.0, 2.0, 3.0, 4.0], [-4.0, 3.0, -2.0, 1.0]])

    def load(rotations):
        path = write_gltf(
            tmp_path, scene=0, scenes=[{"nodes": [0]}],
            nodes=[
                {"name": "Root", "children": [1], "rotation": rotations[0].tolist()},
                {"name": "Joint", "rotation": rotations[1].tolist()},
            ],
            skins=[{"joints": [1]}],
        )
        scene = load_glb_file_normalized(
            path, convert_to_z_up=convert_to_z_up, blender_z_up_fix=blender_z_up_fix,
        )
        return np.array([node.rotation for node in scene.nodes])

    expected = load(directions / np.linalg.norm(directions, axis=1, keepdims=True))
    for magnitude in (5e-324, 1e-300, 7.0, 1e300, 2.5e307):
        actual = load(directions * magnitude)
        assert np.isfinite(actual).all(), magnitude
        np.testing.assert_allclose(np.linalg.norm(actual, axis=1), 1.0, atol=1e-6, err_msg=f"{magnitude=}")
        np.testing.assert_allclose(actual, expected, atol=1e-6, err_msg=f"{magnitude=}")


@pytest.mark.parametrize("rotation", [
    [0.0, 0.0, 0.0, 0.0], [float("nan"), 0.0, 0.0, 1.0],
    [0.0, float("inf"), 0.0, 1.0], [0.0, 0.0, -float("inf"), 1.0],
    [0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0, 2.0],
])
def test_portable_invalid_later_node_rotation_logs_and_preserves_existing_nodes(
    monkeypatch, rotation,
):
    scene = _build_scene_data({
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Retained", "rotation": [1.0, 2.0, 3.0, 4.0]}],
    }, [])
    retained_nodes = scene.nodes
    retained_roots = scene.root_nodes
    retained_rotation = scene.nodes[0].rotation.copy()
    messages = []
    monkeypatch.setattr(glb_loader_module.log, "error", lambda message, **_: messages.append(message))

    with pytest.raises(ValueError, match="node 2.*Broken"):
        glb_loader_module._parse_nodes({
            "scene": 0, "scenes": [{"nodes": [1]}],
            "nodes": [
                {"name": "First", "rotation": [0.0, 0.0, 0.0, 2.0]},
                {"name": "Second", "rotation": [1.0, 0.0, 0.0, 1.0]},
                {"name": "Broken", "rotation": rotation},
            ],
        }, scene)

    assert scene.nodes is retained_nodes
    assert len(scene.nodes) == 1
    assert scene.root_nodes is retained_roots
    assert scene.nodes[0].name == "Retained"
    np.testing.assert_array_equal(scene.nodes[0].rotation, retained_rotation)
    assert any("node 2" in message and "Broken" in message and "rotation" in message for message in messages)


@pytest.mark.parametrize(
    ("node", "message"),
    [
        ({"matrix": [1.0] * 16, "translation": [0.0, 0.0, 0.0]}, "both matrix and TRS"),
        ({"matrix": [1.0, 0.0, 0.0, 0.0] * 4}, "matrix must be affine"),
        ({"matrix": [1.0, 0.5, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]}, "contains shear"),
    ],
)
def test_load_gltf_rejects_nonrepresentable_matrix_nodes(node, message):
    with pytest.raises(ValueError, match=message):
        _build_scene_data({"nodes": [node]}, [])


def test_load_gltf_rejects_matrix_animation_target():
    with pytest.raises(ValueError, match="must not be an animation target"):
        _build_scene_data({
            "nodes": [{"matrix": _matrix_to_gltf_values(np.eye(4, dtype=np.float32))}],
            "animations": [{"channels": [{"target": {"node": 0, "path": "translation"}}]}],
        }, [])


def test_load_gltf_normalizes_quantized_attributes_without_normalizing_joints_or_indices():
    buffer = GlbBuffer()
    # The fourth byte of each signed normal is padding.
    normal = buffer.add([(-128, 0, 127, 99)] * 3, 5120, normalized=True)
    accessor = buffer.accessors[normal]
    accessor["type"] = "VEC3"
    buffer.views[accessor["bufferView"]]["byteStride"] = 4
    uvs = np.array([(0, 65535), (32768, 16384), (65535, 0)])
    joints = np.arange(12).reshape(3, 4)
    weights = np.array([(0, 64, 128, 255)] * 3)
    attributes = {
        "POSITION": buffer.add([(0, 0, 0), (1, 0, 0), (0, 1, 0)]),
        "NORMAL": normal,
        "TEXCOORD_0": buffer.add(uvs, 5123, normalized=True),
        "JOINTS_0": buffer.add(joints, 5121),
        "WEIGHTS_0": buffer.add(weights, 5121, normalized=True),
    }
    primitive = {"attributes": attributes, "indices": buffer.add([0, 1, 2], 5123)}
    mesh = _build_scene_data({
        "extensionsUsed": ["KHR_mesh_quantization"],
        "meshes": [{"primitives": [primitive]}],
        "bufferViews": buffer.views, "accessors": buffer.accessors,
    }, [bytes(buffer.data)]).meshes[0]

    np.testing.assert_allclose(mesh.normals, [[-1.0, 0.0, 1.0]] * 3, atol=1e-6)
    np.testing.assert_allclose(mesh.uvs, uvs / 65535, atol=1e-6)
    np.testing.assert_allclose(mesh.joint_weights, weights / 255, atol=1e-6)
    np.testing.assert_array_equal(mesh.joint_indices, joints)
    assert mesh.normals.dtype == mesh.uvs.dtype == mesh.joint_weights.dtype == np.float32
    assert mesh.joint_indices.dtype == mesh.indices.dtype == np.uint32
    assert mesh.indices.tolist() == [0, 1, 2]


def test_read_accessor_rejects_sparse_data_without_buffer_view():
    with pytest.raises(ValueError, match="sparse accessor 0 is not supported"):
        _read_accessor({"accessors": [{"sparse": {}}]}, [], 0)
