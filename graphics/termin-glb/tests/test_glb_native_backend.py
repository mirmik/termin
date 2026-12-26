import copy
import gc
import json
from pathlib import Path
import struct
import uuid

import numpy as np
import pytest

from glb_mesh_fixtures import (
    write_animated_color_glb as _write_animated_color_glb,
    write_directional_triangle_glb as _write_directional_triangle_glb,
    write_glb as _write_glb,
)
from termin.geombase import Mat44
from termin.base import log
from termin.mesh import tc_mesh_get
from termin.glb import NativePrimitiveInfo, NativeStaticMeshDocument
from termin.glb import _glb_native
from termin.glb.native import NativeGLBSceneData
from termin.glb_adapters.asset import GLBAsset
from termin.glb_adapters.instantiator import instantiate_glb
from termin.default_assets.resource_manager import DefaultResourceManager


_FIXTURES = Path(__file__).parents[3] / "termin-thirdparty" / "cgltf" / "fuzz" / "data"


def _write_bulk_animation_glb(path: Path) -> Path:
    times = struct.pack("<2f", 0.0, 1.0)
    translations = struct.pack("<6f", 1.0, 2.0, 3.0, 7.0, 8.0, 9.0)
    scales = struct.pack("<6f", 1.0, 2.0, 3.0, 3.0, 6.0, 9.0)
    binary = times + translations + scales
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(times)},
                {
                    "buffer": 0,
                    "byteOffset": len(times),
                    "byteLength": len(translations),
                },
                {
                    "buffer": 0,
                    "byteOffset": len(times) + len(translations),
                    "byteLength": len(scales),
                },
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR"},
                {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"},
                {"bufferView": 2, "componentType": 5126, "count": 2, "type": "VEC3"},
            ],
            "nodes": [{"name": "Animated"}],
            "animations": [
                {
                    "name": "ExactTracks",
                    "samplers": [
                        {"input": 0, "output": 1, "interpolation": "STEP"},
                        {"input": 0, "output": 2, "interpolation": "LINEAR"},
                    ],
                    "channels": [
                        {"sampler": 0, "target": {"node": 0, "path": "translation"}},
                        {"sampler": 1, "target": {"node": 0, "path": "scale"}},
                    ],
                }
            ],
        },
        binary,
    )


def _write_column_major_skin_glb(path: Path) -> Path:
    inverse_bind = struct.pack(
        "<16f",
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        -2.0, -3.0, -4.0, 1.0,
    )
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(inverse_bind)},
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 1, "type": "MAT4"},
            ],
            "nodes": [{"name": "Joint"}],
            "skins": [{"name": "Skin", "joints": [0], "inverseBindMatrices": 0}],
        },
        inverse_bind,
    )


def _write_production_native_glb(
    path: Path, *, duplicate_animation_name: bool = False, mesh_name: str = "Body", ensure_ascii: bool = True,
    width: float = 1.0, with_skin: bool = False, extra_meshes: tuple[str, ...] = (),
) -> Path:
    positions = struct.pack(
        "<9f", 0.0, 0.0, 0.0, width, 0.0, 0.0, 0.0, 1.0, 0.0
    )
    indices = struct.pack("<3H", 0, 1, 2)
    times = struct.pack("<2f", 0.0, 1.0)
    translations = struct.pack("<6f", 0.0, 0.0, 0.0, 2.0, 3.0, 4.0)
    chunks = (positions, indices, times, translations)
    offsets = []
    binary = b""
    for chunk in chunks:
        offsets.append(len(binary))
        binary += chunk
    animation = {
        "name": "Move",
        "samplers": [{"input": 2, "output": 3, "interpolation": "STEP"}],
        "channels": [
            {
                "sampler": 0,
                "target": {"node": 1, "path": "translation"},
            }
        ],
    }
    animations = [animation]
    if duplicate_animation_name:
        animations.append(animation.copy())
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "scene": 0,
            "scenes": [{"nodes": [0]}],
            "bufferViews": [
                {
                    "buffer": 0,
                    "byteOffset": offset,
                    "byteLength": len(chunk),
                }
                for offset, chunk in zip(offsets, chunks, strict=True)
            ],
            "accessors": [
                {
                    "bufferView": 0,
                    "componentType": 5126,
                    "count": 3,
                    "type": "VEC3",
                },
                {
                    "bufferView": 1,
                    "componentType": 5123,
                    "count": 3,
                    "type": "SCALAR",
                },
                {
                    "bufferView": 2,
                    "componentType": 5126,
                    "count": 2,
                    "type": "SCALAR",
                },
                {
                    "bufferView": 3,
                    "componentType": 5126,
                    "count": 2,
                    "type": "VEC3",
                },
            ],
            "meshes": [
                {
                    "name": name,
                    "primitives": [
                        {
                            "attributes": {"POSITION": 0},
                            "indices": 1,
                            "mode": 4,
                        }
                    ],
                }
                for name in (mesh_name, *extra_meshes)
            ],
            "nodes": [
                {"name": "Root", "scale": [2.0, 2.0, 2.0], "children": [1]},
                {"name": "Animated", "translation": [1.0, 0.0, 0.0]},
                {"name": "MeshResource", "mesh": 0},
                *({"name": name, "mesh": i} for i, name in enumerate(extra_meshes, 1)),
            ],
            "animations": animations,
            "skins": [{"name": "Skin", "joints": [1]}] if with_skin else [],
        },
        binary,
        ensure_ascii=ensure_ascii,
    )


def _write_indexed_triangle_glb(path: Path, component_type: int | None, indices=(0, 1, 2)) -> Path:
    positions = b"".join(
        struct.pack("<4f", *position, 99.0)
        for position in ((1.0, 2.0, 3.0), (4.0, 5.0, 6.0), (7.0, 8.0, 9.0))
    )
    buffer_views = [{"buffer": 0, "byteOffset": 0, "byteLength": len(positions), "byteStride": 16}]
    accessors = [
        {
            "bufferView": 0,
            "componentType": 5126,
            "count": 3,
            "type": "VEC3",
        }
    ]
    primitive = {"attributes": {"POSITION": 0}, "mode": 4}
    binary = positions
    if component_type is not None:
        formats = {5121: "B", 5123: "H", 5125: "I"}
        index_data = struct.pack("<3" + formats[component_type], *indices)
        index_offset = len(binary)
        binary += index_data
        buffer_views.append(
            {"buffer": 0, "byteOffset": index_offset, "byteLength": len(index_data)}
        )
        accessors.append(
            {
                "bufferView": 1,
                "componentType": component_type,
                "count": 3,
                "type": "SCALAR",
            }
        )
        primitive["indices"] = 1
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": buffer_views,
            "accessors": accessors,
            "meshes": [{"name": "StridedTriangle", "primitives": [primitive]}],
        },
        binary,
    )


def _write_sparse_triangle_glb(path: Path) -> Path:
    sparse_indices = struct.pack("<3B", 0, 1, 2)
    sparse_values = struct.pack(
        "<9f", 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0
    )
    binary = sparse_indices + b"\0" + sparse_values
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": 3},
                {"buffer": 0, "byteOffset": 4, "byteLength": len(sparse_values)},
            ],
            "accessors": [
                {
                    "componentType": 5126,
                    "count": 3,
                    "type": "VEC3",
                    "sparse": {
                        "count": 3,
                        "indices": {"bufferView": 0, "componentType": 5121},
                        "values": {"bufferView": 1},
                    },
                }
            ],
            "meshes": [
                {
                    "name": "SparseTriangle",
                    "primitives": [{"attributes": {"POSITION": 0}, "mode": 4}],
                }
            ],
        },
        binary,
    )


def _write_normalized_tangent_glb(
    path: Path, *, include_tangent: bool = True, mirrored_uv: bool = False
) -> Path:
    positions = struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0)
    normals = struct.pack("<9b", 127, 0, -128, 127, 0, -128, 127, 0, -128)
    uv_values = (0, 65535, 65535, 65535, 0, 0) if mirrored_uv else (0, 0, 65535, 0, 0, 65535)
    uvs = struct.pack("<6H", *uv_values)
    tangents = struct.pack("<12b", 127, 0, 0, 127, 127, 0, 0, 127, 127, 0, 0, -128)
    binary = positions + normals + b"\0" * 3 + uvs + tangents
    attributes = {
        "POSITION": 0,
        "NORMAL": 1,
        "TEXCOORD_0": 2,
    }
    if include_tangent:
        attributes["TANGENT"] = 3
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(positions)},
                {"buffer": 0, "byteOffset": 36, "byteLength": len(normals)},
                {"buffer": 0, "byteOffset": 48, "byteLength": len(uvs)},
                {"buffer": 0, "byteOffset": 60, "byteLength": len(tangents)},
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                {
                    "bufferView": 1,
                    "componentType": 5120,
                    "normalized": True,
                    "count": 3,
                    "type": "VEC3",
                },
                {
                    "bufferView": 2,
                    "componentType": 5123,
                    "normalized": True,
                    "count": 3,
                    "type": "VEC2",
                },
                {
                    "bufferView": 3,
                    "componentType": 5120,
                    "normalized": True,
                    "count": 3,
                    "type": "VEC4",
                },
            ],
            "meshes": [
                {
                    "name": "NormalizedTangent",
                    "primitives": [
                        {
                            "attributes": attributes,
                            "mode": 4,
                        }
                    ],
                }
            ],
        },
        binary,
    )


def _mesh_snapshot(mesh):
    return (
        mesh.uuid, mesh.name, mesh.version, mesh.stride,
        mesh.vertex_count, mesh.index_count, mesh.submesh_count,
        np.asarray(mesh.mesh.get_vertices_buffer()).tobytes(),
        np.asarray(mesh.mesh.get_indices_buffer()).tobytes(),
        tuple((section.name, section.material_slot) for section in mesh.submeshes),
    )


def _assert_direction_build_rejected_without_publication(path: Path, semantic: str, location: str):
    sentinel_uuid = str(uuid.uuid4())
    sentinel_path = _write_indexed_triangle_glb(path.parent / "sentinel.glb", 5123)
    sentinel = NativeStaticMeshDocument(sentinel_path).build_mesh(
        0, sentinel_uuid, name="unchanged sentinel", convert_to_z_up=False
    )
    before = _mesh_snapshot(sentinel)
    fresh_uuid = str(uuid.uuid4())
    errors = []
    log.capture_start(128)
    try:
        for target_uuid in (sentinel_uuid, fresh_uuid):
            with pytest.raises(RuntimeError, match="^invalid_format:") as failure:
                document = NativeStaticMeshDocument(path)
                document.build_mesh(0, target_uuid, name="replacement", convert_to_z_up=False)
            errors.append(str(failure.value))
        records, dropped = log.capture_drain(128)
    finally:
        log.capture_stop()
    assert dropped == 0
    for message in errors:
        assert path.name in message
        assert "mesh[0]" in message
        assert "primitive[0]" in message
        assert semantic in message
        assert location in message
    error_records = [message for level, message in records if level == log.Level.ERROR]
    assert len(error_records) >= 2
    assert all(any(message.removeprefix("invalid_format: ") in record for record in error_records) for message in errors)
    assert _mesh_snapshot(sentinel) == before
    assert _mesh_snapshot(tc_mesh_get(sentinel_uuid)) == before
    assert tc_mesh_get(fresh_uuid) is None


def _write_multi_primitive_glb(path: Path) -> Path:
    first = struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0)
    second = struct.pack("<9f", 2.0, 0.0, 0.0, 3.0, 0.0, 0.0, 2.0, 1.0, 0.0)
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(first)},
                {"buffer": 0, "byteOffset": len(first), "byteLength": len(second)},
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
            ],
            "materials": [{"name": "First"}, {"name": "Second"}],
            "meshes": [
                {
                    "name": "Multi",
                    "primitives": [
                        {"attributes": {"POSITION": 0}, "material": 0, "mode": 4},
                        {"attributes": {"POSITION": 1}, "material": 1, "mode": 4},
                    ],
                }
            ],
        },
        first + second,
    )


def _write_material_texture_glb(path: Path, *, texture_transform: bool = False) -> Path:
    positions = struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0)
    fallback = b"PNG-fallback"
    webp = b"WEBP-selected"
    base_color_view = {"index": 0, "texCoord": 0}
    if texture_transform:
        base_color_view["extensions"] = {
            "KHR_texture_transform": {"offset": [0.25, 0.5]}
        }
    binary = positions + fallback + webp
    return _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "extensionsUsed": ["EXT_texture_webp"],
            "extensionsRequired": ["EXT_texture_webp"],
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(positions)},
                {
                    "buffer": 0,
                    "byteOffset": len(positions),
                    "byteLength": len(fallback),
                },
                {
                    "buffer": 0,
                    "byteOffset": len(positions) + len(fallback),
                    "byteLength": len(webp),
                },
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}
            ],
            "images": [
                {"name": "Fallback", "mimeType": "image/png", "bufferView": 1},
                {"name": "SelectedWebP", "mimeType": "image/webp", "bufferView": 2},
            ],
            "samplers": [
                {"magFilter": 9728, "minFilter": 9987, "wrapS": 33071, "wrapT": 33648}
            ],
            "textures": [
                {
                    "name": "WebPTexture",
                    "source": 0,
                    "sampler": 0,
                    "extensions": {"EXT_texture_webp": {"source": 1}},
                },
                {"name": "DefaultSampler", "source": 1},
            ],
            "materials": [
                {
                    "name": "NativePBR",
                    "pbrMetallicRoughness": {
                        "baseColorFactor": [0.1, 0.2, 0.3, 0.4],
                        "baseColorTexture": base_color_view,
                        "metallicFactor": 0.6,
                        "roughnessFactor": 0.7,
                        "metallicRoughnessTexture": {"index": 1},
                    },
                    "normalTexture": {"index": 1, "scale": 0.8},
                    "occlusionTexture": {"index": 1, "strength": 0.9},
                    "emissiveTexture": {"index": 0},
                    "emissiveFactor": [0.4, 0.5, 0.6],
                    "alphaMode": "MASK",
                    "alphaCutoff": 0.25,
                    "doubleSided": True,
                }
            ],
            "meshes": [
                {
                    "name": "MaterialTriangle",
                    "primitives": [
                        {"attributes": {"POSITION": 0}, "material": 0, "mode": 4}
                    ],
                }
            ],
        },
        binary,
    )


def test_native_backend_reports_pinned_cgltf_revision():
    info = _glb_native.backend_info()

    assert info == {
        "name": "cgltf",
        "cgltf_version": "1.15",
        "cgltf_revision": "85cd62382dfea638278962690cf515023f33ed00",
    }
    assert _glb_native.error_code_name(_glb_native.NativeErrorCode.UNSUPPORTED) == "unsupported"


def test_native_document_discovers_and_builds_box_without_python_geometry_arrays():
    document = NativeStaticMeshDocument(_FIXTURES / "Box.glb")

    assert document.meshes == (
        type(document.meshes[0])(
            name="Mesh",
            primitive_count=1,
            vertex_count=24,
            index_count=36,
            skinned=False,
            primitives=(
                NativePrimitiveInfo(
                    first_index=0,
                    index_count=36,
                    material_index=0,
                    material_slot=0,
                ),
            ),
        ),
    )

    raw = document.build_mesh(0, "pytest-native-box-raw", convert_to_z_up=False)
    converted = document.build_mesh(0, "pytest-native-box-z-up", convert_to_z_up=True)

    assert raw.vertex_count == converted.vertex_count == 24
    assert raw.index_count == converted.index_count == 36
    assert raw.submesh_count == converted.submesh_count == 1
    assert raw.stride == converted.stride == 24
    assert raw.submeshes[0].name == "Mesh/Red"

    raw_vertices = np.asarray(raw.mesh.get_vertices_buffer()).reshape(24, 6)
    converted_vertices = np.asarray(converted.mesh.get_vertices_buffer()).reshape(24, 6)
    np.testing.assert_array_equal(converted_vertices[:, 0], raw_vertices[:, 0])
    np.testing.assert_array_equal(converted_vertices[:, 1], -raw_vertices[:, 2])
    np.testing.assert_array_equal(converted_vertices[:, 2], raw_vertices[:, 1])
    np.testing.assert_array_equal(converted_vertices[:, 3], raw_vertices[:, 3])
    np.testing.assert_array_equal(converted_vertices[:, 4], -raw_vertices[:, 5])
    np.testing.assert_array_equal(converted_vertices[:, 5], raw_vertices[:, 4])


def test_native_document_errors_include_source_path(tmp_path):
    source = _FIXTURES / "Box.glb"
    truncated = tmp_path / "truncated.glb"
    truncated.write_bytes(source.read_bytes()[:32])

    with pytest.raises(RuntimeError, match="truncated\\.glb"):
        NativeStaticMeshDocument(truncated)

    with pytest.raises(RuntimeError, match="binary GLB only"):
        NativeStaticMeshDocument(_FIXTURES / "TriangleWithoutIndices.gltf")


def test_native_document_repeated_mapping_lifetime():
    for _ in range(64):
        document = NativeStaticMeshDocument(_FIXTURES / "Box.glb")
        assert document.meshes[0].vertex_count == 24
        del document
    gc.collect()


@pytest.mark.parametrize("component_type", [5121, 5123, 5125, None])
def test_native_static_mesh_supports_index_widths_nonindexed_and_stride(tmp_path, component_type):
    # This position-only fixture is deliberately collinear: no direction
    # generation is requested, so geometric degeneracy remains accepted.
    path = _write_indexed_triangle_glb(tmp_path / f"triangle-{component_type}.glb", component_type)
    document = NativeStaticMeshDocument(path)
    mesh = document.build_mesh(
        0,
        f"pytest-native-index-{component_type}",
        convert_to_z_up=True,
    )

    assert (mesh.vertex_count, mesh.index_count, mesh.stride) == (3, 3, 12)
    np.testing.assert_array_equal(np.asarray(mesh.mesh.get_indices_buffer()), [0, 1, 2])
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 3)
    np.testing.assert_array_equal(
        vertices[:, :3],
        [[1.0, -3.0, 2.0], [4.0, -6.0, 5.0], [7.0, -9.0, 8.0]],
    )


def test_native_static_mesh_reads_sparse_position_accessor(tmp_path):
    document = NativeStaticMeshDocument(_write_sparse_triangle_glb(tmp_path / "sparse.glb"))
    mesh = document.build_mesh(0, "pytest-native-sparse", convert_to_z_up=False)

    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 3)
    np.testing.assert_array_equal(
        vertices[:, :3],
        [[1.0, 2.0, 3.0], [4.0, 5.0, 6.0], [7.0, 8.0, 9.0]],
    )


def _write_morph_glb(path, *, defaults=None, invalid=False):
    # Sparse values are packed even though the base vector stride is 16 bytes.
    binary = (
        struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
        + struct.pack("<9f", *([0, 0, 1] * 3))
        + struct.pack("<12f", *([1, 2, 3, 99] * 3))
        + struct.pack("<2B2x", 0, 2)
        + struct.pack("<6f", 4, 5, 6, 7, 8, float("nan") if invalid else 9)
    )
    base = {"POSITION": 0, "NORMAL": 1}
    mesh = {"primitives": [
        {"attributes": base, "targets": [{"POSITION": 2}, {"NORMAL": 2}]},
        {"attributes": base, "targets": [{"NORMAL": 2}, {"POSITION": 2}]},
    ]}
    if defaults is not None:
        mesh["weights"] = defaults
    vec3 = {"componentType": 5126, "count": 3, "type": "VEC3"}
    return _write_glb(path, {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [{"mesh": 0}, {"mesh": 0, "weights": [0.75, -0.5]}],
        "meshes": [mesh],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36},
            {"buffer": 0, "byteOffset": 36, "byteLength": 36},
            {"buffer": 0, "byteOffset": 72, "byteLength": 48, "byteStride": 16},
            {"buffer": 0, "byteOffset": 120, "byteLength": 2},
            {"buffer": 0, "byteOffset": 124, "byteLength": 24},
        ],
        "accessors": [
            {**vec3, "bufferView": 0}, {**vec3, "bufferView": 1},
            {**vec3, "bufferView": 2, "sparse": {
                "count": 2, "indices": {"bufferView": 3, "componentType": 5121},
                "values": {"bufferView": 4},
            }},
        ],
    }, binary)


@pytest.mark.parametrize("convert", [False, True])
@pytest.mark.parametrize("defaults", [None, [0.25, 0.5]])
def test_native_morph_target_ranges_axes_and_node_overrides(tmp_path, convert, defaults):
    path = _write_morph_glb(tmp_path / "morph.glb", defaults=defaults)
    document = NativeStaticMeshDocument(path)
    scene = NativeGLBSceneData(
        document, convert_to_z_up=convert, blender_z_up_fix=False, normalize_scale=False,
    )
    assert scene.nodes[0].weights is None
    assert scene.nodes[1].weights == [0.75, -0.5]
    mesh, diagnostics = document.build_mesh_with_diagnostics(0, str(uuid.uuid4()), convert_to_z_up=convert)
    assert diagnostics.payload_bytes == 6 * (mesh.stride + 4) + 2 * (6 * 2 * 12 + 4)
    raw = mesh.mesh
    assert raw.morph_target_count == 2
    np.testing.assert_array_equal(raw.morph_weights, defaults or [0, 0])
    delta = np.asarray([[4, 5, 6], [1, 2, 3], [7, 8, 9]])
    if convert:
        delta = delta[:, [0, 2, 1]] * [1, -1, 1]
    expected = np.zeros((2, 6, 3))
    expected[0, :3] = expected[1, 3:] = delta
    np.testing.assert_array_equal(raw.morph_positions, expected)
    np.testing.assert_array_equal(raw.morph_normals, expected[::-1])


def test_native_nonfinite_morph_preserves_previous_mesh(tmp_path):
    good = NativeStaticMeshDocument(_write_morph_glb(tmp_path / "good.glb"))
    bad = NativeStaticMeshDocument(_write_morph_glb(tmp_path / "bad.glb", invalid=True))
    mesh = good.build_mesh(0, str(uuid.uuid4()))
    version = mesh.version
    with pytest.raises(RuntimeError, match=r"bad\.glb.*POSITION.*non-finite"):
        bad.build_mesh(0, mesh.uuid)
    assert mesh.version == version
    assert mesh.mesh.morph_positions[0, 2, 1] == -9


def test_native_static_mesh_decodes_normalized_attributes_and_tangents(tmp_path):
    path = _write_normalized_tangent_glb(tmp_path / "normalized-tangent.glb")
    mesh = NativeStaticMeshDocument(path).build_mesh(
        0,
        "pytest-native-normalized-tangent",
        convert_to_z_up=False,
    )

    assert mesh.stride == 48
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 12)
    half = np.sqrt(0.5)
    np.testing.assert_allclose(vertices[:, 3:6], [[half, 0.0, -half]] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 6:8], [[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]])
    np.testing.assert_allclose(vertices[:, 8:11], [[1.0, 0.0, 0.0]] * 3)
    np.testing.assert_allclose(vertices[:, 11], [1.0, 1.0, -1.0])


@pytest.mark.parametrize("mirrored_uv", [False, True])
def test_native_static_mesh_generates_pbr_tangents_when_uvs_are_present(tmp_path, mirrored_uv):
    path = _write_normalized_tangent_glb(
        tmp_path / "generated-tangent.glb",
        include_tangent=False,
        mirrored_uv=mirrored_uv,
    )
    mesh = NativeStaticMeshDocument(path).build_mesh(
        0,
        "pytest-native-generated-tangent",
        convert_to_z_up=False,
    )

    assert mesh.stride == 48
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 12)
    half = np.sqrt(0.5)
    np.testing.assert_allclose(vertices[:, 3:6], [[half, 0.0, -half]] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 8:11], [[half, 0.0, half]] * 3, atol=1e-6)
    np.testing.assert_allclose(np.linalg.norm(vertices[:, 3:6], axis=1), 1.0, atol=1e-6)
    np.testing.assert_allclose(np.linalg.norm(vertices[:, 8:11], axis=1), 1.0, atol=1e-6)
    np.testing.assert_allclose(np.sum(vertices[:, 3:6] * vertices[:, 8:11], axis=1), 0.0, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 11], [1.0 if mirrored_uv else -1.0] * 3)


@pytest.mark.parametrize("skinned", [False, True])
@pytest.mark.parametrize(
    "normal,tangent",
    [
        ((0.0, 0.0, 1.0), (1.0, 0.0, 0.0, -1.0)),
        ((1.0, 0.0, -1.0), (8.0, 0.0, 0.0, 1.0)),
        ((1e38, 1e38, -1e38), (1e38, -1e38, 1e38, -1.0)),
    ],
    ids=["unit", "nonunit", "large-finite"],
)
def test_native_mesh_normalizes_authored_directions_for_static_and_skinned_ingress(
    tmp_path, skinned, normal, tangent
):
    path = _write_directional_triangle_glb(
        tmp_path / "authored-directions.glb", normals=(normal,) * 3,
        tangents=(tangent,) * 3, skinned=skinned,
    )
    mesh = NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)
    assert mesh.stride == (80 if skinned else 48)
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, mesh.stride // 4)
    expected_normal = np.asarray(normal, dtype=np.float64)
    expected_normal /= np.linalg.norm(expected_normal)
    expected_tangent = np.asarray(tangent[:3], dtype=np.float64)
    expected_tangent /= np.linalg.norm(expected_tangent)
    np.testing.assert_allclose(vertices[:, 3:6], [expected_normal] * 3, atol=1e-6)
    # Authored directions are normalized, preserving their orientation rather
    # than applying the generated-tangent Gram-Schmidt policy.
    np.testing.assert_allclose(vertices[:, 8:11], [expected_tangent] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 11], [tangent[3]] * 3)


@pytest.mark.parametrize("convert_to_z_up", [False, True])
def test_native_static_mesh_generates_unit_normals_and_tangents(tmp_path, convert_to_z_up):
    path = _write_directional_triangle_glb(
        tmp_path / "generated-directions.glb", normals=None,
        positions=((0.0, 0.0, 0.0), (8.0, 0.0, 0.0), (0.0, 3.0, 0.0)),
    )
    mesh = NativeStaticMeshDocument(path).build_mesh(
        0, str(uuid.uuid4()), convert_to_z_up=convert_to_z_up
    )
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 12)
    normal = (0.0, -1.0, 0.0) if convert_to_z_up else (0.0, 0.0, 1.0)
    np.testing.assert_allclose(vertices[:, 3:6], [normal] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 8:11], [[1.0, 0.0, 0.0]] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 11], 1.0)


def test_native_static_mesh_skips_zero_uv_triangle_when_valid_neighbors_cover_every_vertex(tmp_path):
    path = _write_directional_triangle_glb(
        tmp_path / "mixed-uv.glb",
        positions=((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0), (0.0, 1.0, 0.0)),
        normals=((0.0, 0.0, 1.0),) * 4,
        uvs=((0.0, 0.0), (1.0, 0.0), (2.0, 0.0), (0.0, 1.0)),
        indices=(0, 1, 2, 0, 1, 3, 0, 2, 3),
    )
    mesh = NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(4, 12)
    diagonal = np.sqrt(0.5)
    combined = (3 / np.sqrt(10), 1 / np.sqrt(10), 0.0)
    np.testing.assert_allclose(
        vertices[:, 8:11], [combined, (1.0, 0.0, 0.0), (diagonal, diagonal, 0.0), combined], atol=1e-6
    )
    np.testing.assert_allclose(vertices[:, 11], 1.0)


def test_native_static_mesh_keeps_uvs_but_omits_incomplete_optional_tangent_frame(tmp_path):
    triangle = ((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0))
    positions = triangle + tuple((x + 2.0, y, z) for x, y, z in triangle)
    uv_triangle = ((0.0, 0.0), (1.0, 0.0), (0.0, 1.0))
    incomplete_uvs = uv_triangle + ((0.0, 1.0),) * 3
    path = _write_directional_triangle_glb(
        tmp_path / "incomplete-frame.glb",
        positions=positions,
        normals=((0.0, 0.0, 1.0),) * 6,
        uvs=uv_triangle * 2,
        indices=tuple(range(6)),
        secondary_primitive_uvs=incomplete_uvs,
    )
    mesh = NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)

    assert (mesh.vertex_count, mesh.index_count, mesh.submesh_count, mesh.stride) == (12, 12, 2, 48)
    np.testing.assert_array_equal(np.asarray(mesh.mesh.get_indices_buffer()), np.arange(12))
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(12, 12)
    np.testing.assert_array_equal(vertices[:, :3], positions * 2)
    np.testing.assert_array_equal(vertices[:, 3:6], [(0.0, 0.0, 1.0)] * 12)
    np.testing.assert_array_equal(vertices[:, 6:8], uv_triangle * 2 + incomplete_uvs)
    np.testing.assert_array_equal(vertices[:6, 8:12], [(1.0, 0.0, 0.0, 1.0)] * 6)
    np.testing.assert_array_equal(vertices[6:, 8:12], np.zeros((6, 4)))


@pytest.mark.parametrize("skinned", [False, True])
@pytest.mark.parametrize("kind,rgba,denominator", [
    (5126, (0.25, 0.125, 0.75), 1.0),
    (5126, (0.25, 0.125, 0.75, 0.5), 1.0),
    (5121, (64, 32, 192), 255.0),
    (5121, (64, 32, 192, 128), 255.0),
    (5123, (65535, 32768, 0), 65535.0),
    (5123, (65535, 32768, 0, 16384), 65535.0),
])
def test_native_mesh_color_and_neutral_primitive(tmp_path, skinned, kind, rgba, denominator):
    path = _write_directional_triangle_glb(
        tmp_path / "color.glb", skinned=skinned, colors=(rgba,) * 3, color_type=kind,
        secondary_primitive_uvs=((0., 0.), (1., 0.), (0., 1.)),
    )
    mesh = NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)
    assert mesh.stride == (96 if skinned else 64)
    assert mesh.mesh.layout.find("color")["offset"] == mesh.stride - 16
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(6, -1)
    expected = np.ones((6, 4))
    expected[:3, :len(rgba)] = np.asarray(rgba) / denominator
    np.testing.assert_allclose(vertices[:, -4:], expected)


@pytest.mark.parametrize("skinned", [False, True])
@pytest.mark.parametrize("rgba", [(0., float("nan"), 1.), (1., 0.)])
def test_native_mesh_rejects_invalid_color(tmp_path, skinned, rgba):
    path = _write_directional_triangle_glb(
        tmp_path / "bad-color.glb", skinned=skinned, colors=(rgba,) * 3,
    )
    document = NativeStaticMeshDocument(path)
    with pytest.raises(RuntimeError, match="COLOR_0"):
        document.build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)


def test_native_untextured_color_does_not_create_uv_or_tangents(tmp_path):
    colors = ((.75, .5, .25), (1., .25, .75), (.5, .25, .125))
    path = _write_directional_triangle_glb(tmp_path / "solid.glb", uvs=None, colors=colors)
    mesh = NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)
    assert mesh.stride == 40
    assert mesh.mesh.layout.find("uv") is None
    assert mesh.mesh.layout.find("tangent") is None
    assert mesh.mesh.layout.find("color")["offset"] == 24
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 10)
    np.testing.assert_allclose(vertices[:, 6:9], colors)
    np.testing.assert_array_equal(vertices[:, 9], 1)


def test_native_material_with_missing_uv_rejected_even_with_textured_neighbour(tmp_path):
    path = _write_directional_triangle_glb(
        tmp_path / "missing-uv.glb", normal_map=True, uvs=None,
        secondary_primitive_uvs=((0., 0.), (1., 0.), (0., 1.)),
    )
    _assert_direction_build_rejected_without_publication(path, "TEXCOORD_0", "textured PBR")


@pytest.mark.parametrize("scene_script,timeout", [
    # Cold Slang and lavapipe compilation for textured and untextured variants
    # can take over three minutes when the CI workers compete for CPU.
    ("static_color_scene.py", 300),
    ("double_sided_scene.py", 180),
])
def test_static_pbr_color_depth_and_shadow_in_sdk(tmp_path, scene_script, timeout):
    import os
    import subprocess
    import sys

    try:
        result = subprocess.run(
            [sys.executable, "-I", Path(__file__).with_name(scene_script), tmp_path],
            capture_output=True, text=True, timeout=timeout, env={**os.environ, "XDG_CACHE_HOME": str(tmp_path)},
        )
    except subprocess.TimeoutExpired as exc:
        # TimeoutExpired carries bytes even in text mode. Keep the last render
        # diagnostics visible instead of losing them in pytest's traceback.
        output = (exc.stdout or b"") + (exc.stderr or b"")
        pytest.fail(f"{exc}\n{output.decode(errors='replace')}", pytrace=False)
    if result.returncode == 77:
        pytest.skip("Vulkan backend not compiled")
    assert result.returncode == 0, result.stdout + result.stderr
    for diagnostic in ("[ERROR]", "Validation Error:"):
        assert diagnostic not in result.stdout + result.stderr, result.stdout + result.stderr


def test_glb_material_slots_reopen_scene_and_prefab_in_fresh_processes(tmp_path):
    import os
    import subprocess
    import sys

    script = Path(__file__).with_name("material_slot_persistence.py")
    for mode in ("save", "scene", "package", "prefab"):
        result = subprocess.run(
            [sys.executable, "-I", script, tmp_path, mode],
            capture_output=True, text=True, timeout=90, env={**os.environ, "XDG_CACHE_HOME": str(tmp_path)},
        )
        log_output = result.stdout + result.stderr
        assert result.returncode == 0, log_output
        assert "[ERROR]" not in log_output and "Texture not found" not in log_output, log_output


def test_skinned_color_in_player(tmp_path):
    import os
    import subprocess
    import sys

    if sys.platform.startswith("linux") and not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        pytest.skip("Windowed GLB pixel test requires a desktop or xvfb-run")
    _write_animated_color_glb(tmp_path / "colors.glb")
    subprocess.run([sys.executable, Path(__file__).with_name("skinned_color_player.py"), tmp_path],
                   check=True, timeout=90)
    centers = []
    for index in range(2):
        rgb = np.load(tmp_path / f"frame{index}.npy")
        samples = []
        heights = []
        for strip in np.split(rgb, 3, axis=1):
            mask = strip.max(axis=2) > 0.05
            assert mask.sum() > 200
            heights.append(np.nonzero(mask)[0].mean())
            samples.append(np.median(strip[mask], axis=0))
        left, neutral, expected = samples
        np.testing.assert_allclose(left, expected, atol=.02)
        assert neutral[1] > neutral[0] * 1.25 and neutral[2] > .1
        assert left[0] > .05 and left[2] < .02
        centers.append(np.array(heights))
    assert np.all(np.abs(centers[1] - centers[0]) > 15)


@pytest.mark.parametrize("backend", ["cgltf", "python"])
def test_skinned_morphs_in_player(tmp_path, backend):
    import os
    import subprocess
    import sys

    if sys.platform.startswith("linux") and not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        pytest.skip("Windowed GLB pixel test requires a desktop or xvfb-run")
    _write_animated_color_glb(tmp_path / "colors.glb", morphs=True)
    result = subprocess.run(
        [sys.executable, Path(__file__).with_name("skinned_color_player.py"), tmp_path, backend],
        timeout=120, capture_output=True, text=True,
    )
    output = result.stdout + result.stderr
    assert result.returncode == 0 and "[ERROR]" not in output and "playback for path=" not in output, output
    frames = [np.load(tmp_path / f"frame{i}.npy") for i in range(5)]
    centers = []
    for frame in frames:
        pair = []
        for half in np.split(frame, 2, axis=1):
            y, x = np.nonzero(half.max(axis=2) > .05)
            assert len(x) > 200
            pair.append([x.mean(), y.mean()])
        centers.append(pair)
    centers = np.asarray(centers)
    # At .75 the left instance has moved .54 units right from x=-.96.
    # The right one remains at x=.96. Both follow the joint along Z.
    left, right = centers[:, 0], centers[:, 1]
    assert left[1, 0] - left[0, 0] > 30
    np.testing.assert_allclose(left[2, 0] - left[0, 0], (left[1, 0] - left[0, 0]) / 3, atol=1)
    np.testing.assert_allclose(right[:, 0], right[0, 0], atol=1)
    assert abs(left[1, 1] - left[0, 1]) > 25
    np.testing.assert_allclose(left[:, 1], right[:, 1], atol=1)
    np.testing.assert_allclose(frames[1], frames[3], atol=1.e-5)
    np.testing.assert_allclose(frames[0], frames[4], atol=1.e-5)


def test_native_skinned_mesh_keeps_missing_tangent_generation_policy(tmp_path):
    path = _write_directional_triangle_glb(tmp_path / "skinned-no-tangent.glb", skinned=True)
    mesh = NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)
    assert mesh.stride == 80
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(3, 20)
    np.testing.assert_array_equal(vertices[:, 8:12], np.zeros((3, 4)))


@pytest.mark.parametrize("skinned", [False, True])
@pytest.mark.parametrize(
    "field,semantic,bad_value",
    [
        ("positions", "POSITION", (float("nan"), 0.0, 0.0)),
        ("positions", "POSITION", (float("inf"), 0.0, 0.0)),
        ("normals", "NORMAL", (0.0, 0.0, 0.0)),
        ("normals", "NORMAL", (float("nan"), 0.0, 1.0)),
        ("normals", "NORMAL", (float("inf"), 0.0, 1.0)),
        ("uvs", "TEXCOORD_0", (float("nan"), 0.0)),
        ("uvs", "TEXCOORD_0", (0.0, float("inf"))),
        ("tangents", "TANGENT", (0.0, 0.0, 0.0, 1.0)),
        ("tangents", "TANGENT", (float("nan"), 0.0, 0.0, 1.0)),
        ("tangents", "TANGENT", (float("inf"), 0.0, 0.0, 1.0)),
        ("tangents", "TANGENT", (1.0, 0.0, 0.0, 0.0)),
        ("tangents", "TANGENT", (1.0, 0.0, 0.0, float("nan"))),
        ("tangents", "TANGENT", (1.0, 0.0, 0.0, float("inf"))),
    ],
)
def test_native_mesh_rejects_invalid_authored_attributes_without_partial_publication(
    tmp_path, skinned, field, semantic, bad_value
):
    attributes = {
        "positions": [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)],
        "normals": [(0.0, 0.0, 1.0)] * 3,
        "uvs": [(0.0, 0.0), (1.0, 0.0), (0.0, 1.0)],
        "tangents": [(1.0, 0.0, 0.0, 1.0)] * 3,
    }
    attributes[field][2] = bad_value
    path = _write_directional_triangle_glb(tmp_path / "invalid-authored.glb", skinned=skinned, **attributes)
    _assert_direction_build_rejected_without_publication(path, semantic, "vertex[2]")


@pytest.mark.parametrize("skinned", [False, True])
@pytest.mark.parametrize(
    "field,semantic,bad_shape",
    [
        ("normals", "NORMAL", (0.0, 0.0, 1.0, 1.0)),
        ("uvs", "TEXCOORD_0", (0.0, 0.0, 0.0)),
        ("tangents", "TANGENT", (1.0, 0.0, 0.0)),
    ],
)
def test_native_mesh_rejects_malformed_direction_accessors_with_context(
    tmp_path, skinned, field, semantic, bad_shape
):
    path = _write_directional_triangle_glb(
        tmp_path / "malformed-direction.glb", skinned=skinned, **{field: (bad_shape,) * 3}
    )
    _assert_direction_build_rejected_without_publication(path, semantic, "accessor")


@pytest.mark.parametrize(
    "settings,semantic,location",
    [
        ({"normals": None, "positions": ((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (2.0, 0.0, 0.0))}, "generated NORMAL", "vertex["),
        ({"normals": None, "positions": ((0.0, 0.0, 0.0), (1e20, 0.0, 0.0), (0.0, 1e20, 0.0))}, "generated NORMAL", "triangle["),
        ({"positions": ((-3e38, 0.0, 0.0), (3e38, 0.0, 0.0), (0.0, 1.0, 0.0))}, "generated TANGENT", "triangle["),
        ({"uvs": ((0.0, 0.0), (3e38, 0.0), (0.0, 3e38))}, "generated TANGENT", "triangle["),
        ({"uvs": ((-3e38, 0.0), (3e38, 0.0), (-3e38, 1.0))}, "generated TANGENT", "triangle["),
        ({"positions": ((0.0, 0.0, 0.0), (3e38, 0.0, 0.0), (0.0, 1.0, 0.0)), "indices": (0, 1, 2, 0, 1, 2)}, "generated TANGENT", "triangle["),
        ({"positions": ((0.0, 0.0, 0.0), (3e38, 3e38, 0.0), (0.0, 0.0, 1.0)), "normals": ((1.0, 1.0, 1.0),) * 3}, "generated TANGENT", "vertex["),
        ({"normals": ((1.0, 0.0, 0.0),) * 3, "normal_map": True}, "generated TANGENT", "vertex["),
        ({"normals": ((0.0, 1.0, 0.0),) * 3, "normal_map": True}, "generated TANGENT", "vertex["),
        ({"uvs": ((0.0, 0.0),) * 3, "normal_map": True}, "generated TANGENT", "vertex["),
    ],
    ids=["zero-normal", "cross-overflow", "edge-overflow", "uv-determinant-overflow", "uv-edge-overflow", "accumulation-overflow", "projection-overflow", "parallel-tangent", "degenerate-handedness", "unsupported-uv"],
)
def test_native_static_mesh_rejects_invalid_generated_directions_transactionally(
    tmp_path, settings, semantic, location
):
    path = _write_directional_triangle_glb(tmp_path / "invalid-generated.glb", **settings)
    _assert_direction_build_rejected_without_publication(path, semantic, location)


def test_native_static_mesh_preserves_primitive_sections_and_material_slots(tmp_path):
    path = _write_multi_primitive_glb(tmp_path / "multi.glb")
    document = NativeStaticMeshDocument(path)
    assert document.meshes[0].primitive_count == 2
    assert [primitive.material_index for primitive in document.meshes[0].primitives] == [0, 1]
    assert [primitive.material_slot for primitive in document.meshes[0].primitives] == [0, 1]
    assert [primitive.first_index for primitive in document.meshes[0].primitives] == [0, 3]
    mesh = document.build_mesh(0, "pytest-native-multi", convert_to_z_up=False)

    assert (mesh.vertex_count, mesh.index_count, mesh.submesh_count) == (6, 6, 2)
    np.testing.assert_array_equal(np.asarray(mesh.mesh.get_indices_buffer()), [0, 1, 2, 3, 4, 5])
    assert [section.material_slot for section in mesh.submeshes] == [0, 1]
    assert [section.name for section in mesh.submeshes] == ["Multi/First", "Multi/Second"]


def test_native_static_mesh_reports_context_for_out_of_range_index(tmp_path):
    path = _write_indexed_triangle_glb(
        tmp_path / "invalid-index.glb",
        5121,
        indices=(0, 1, 9),
    )
    with pytest.raises(
        RuntimeError,
        match=r"invalid-index\.glb: mesh\[0\] primitive\[0\] INDICES accessor index\[2\]=9",
    ):
        NativeStaticMeshDocument(path)


@pytest.mark.parametrize("suffix, mime", [("jpg", "image/jpeg"), ("png", "image/png")])
def test_native_local_image_resolves_relative_to_glb_and_survives_import(tmp_path, monkeypatch, suffix, mime):
    from termin.glb_adapters.instantiator import _build_texture_lookup, external_texture_sources
    from termin.image import encode_png_rgba8

    directory = tmp_path / "Models"
    directory.mkdir()
    image = tmp_path / f"Краска 1.{suffix}"
    if suffix == "jpg":
        image.write_bytes((_FIXTURES.parents[2] / "libjpeg-turbo/testimages/testorig.jpg").read_bytes())
    else:
        image.write_bytes(encode_png_rgba8(np.array([[[255, 0, 0, 255]]], dtype=np.uint8)))
    uri = f"../Краска%201.{suffix}"
    path = _write_directional_triangle_glb(directory / "Ship.glb", image_uri=uri)
    monkeypatch.chdir(directory)
    document = NativeStaticMeshDocument("Ship.glb")
    monkeypatch.chdir(tmp_path)
    assert not document.images[0].embedded
    assert document.images[0].source_path.resolve() == image
    assert document.image_payload(0) == image.read_bytes()
    manager, loader = _glb_project()
    asset = _register_model(manager, loader, path)
    assert asset.get_mesh_assets()["Directions"].data.vertex_count == 3
    scene = asset.scene_data
    assert scene.materials[0].base_color_texture == 0
    assert scene.textures[0].mime_type == mime
    assert scene.textures[0].source_path.resolve() == image
    lookup = _build_texture_lookup(manager, scene)
    albedo = lookup[(0, "srgb")]
    assert albedo.is_valid and albedo.width > 0
    [(texture_uuid, source, settings)] = external_texture_sources(scene)
    assert texture_uuid == albedo.uuid
    assert source.resolve() == image and settings["encoding"] == "srgb"


def test_native_local_image_missing_diagnostic_and_retry(tmp_path):
    path = _write_directional_triangle_glb(tmp_path / "Ship.glb", image_uri="Paint.jpg")
    document = NativeStaticMeshDocument(path)
    with pytest.raises(RuntimeError, match=r"Ship.glb.*image\[0\].*Paint.jpg"):
        document.image_payload(0)
    (tmp_path / "Paint.jpg").write_bytes(b"encoded image")
    assert document.image_payload(0) == b"encoded image"


@pytest.mark.parametrize("uri", ["https://example.org/a.png", "file:///a.png", "/a.png", "C:/a.png", "a%00.png"])
def test_native_image_rejects_non_local_or_invalid_uris(tmp_path, uri):
    document = NativeStaticMeshDocument(_write_directional_triangle_glb(tmp_path / "Ship.glb", image_uri=uri))
    with pytest.raises(RuntimeError, match="local relative URI"):
        document.image_payload(0)


def test_native_material_texture_discovery_selects_webp_and_preserves_sampler(tmp_path):
    path = _write_material_texture_glb(tmp_path / "materials.glb")
    document = NativeStaticMeshDocument(path)

    assert [image.encoded_size for image in document.images] == [12, 13]
    assert document.image_payload(0) == b"PNG-fallback"
    assert document.image_payload(1) == b"WEBP-selected"
    assert document.textures[0].image_index == 1
    assert document.textures[0].selected_webp
    assert (
        document.textures[0].mag_filter,
        document.textures[0].min_filter,
        document.textures[0].wrap_s,
        document.textures[0].wrap_t,
    ) == (9728, 9987, 33071, 33648)
    assert document.textures[1].sampler_index is None
    assert (
        document.textures[1].mag_filter,
        document.textures[1].min_filter,
        document.textures[1].wrap_s,
        document.textures[1].wrap_t,
    ) == (9729, 9729, 10497, 10497)

    material = document.materials[0]
    assert material.base_color_factor == pytest.approx((0.1, 0.2, 0.3, 0.4))
    assert (material.metallic_factor, material.roughness_factor) == pytest.approx((0.6, 0.7))
    assert material.base_color_texture.texture_index == 0
    assert material.normal_texture.scale == pytest.approx(0.8)
    assert material.occlusion_texture.scale == pytest.approx(0.9)
    assert material.alpha_mode == 1
    assert material.alpha_cutoff == pytest.approx(0.25)
    assert material.double_sided

    materials, textures = document.build_material_texture_data()
    assert textures[0].data == b"WEBP-selected"
    assert textures[0].name == "SelectedWebP"
    assert textures[0].image_index == 1
    assert textures[0].sampler == {
        "magFilter": 9728,
        "minFilter": 9987,
        "wrapS": 33071,
        "wrapT": 33648,
    }
    assert materials[0].base_color_texture == 0
    assert materials[0].occlusion_strength == pytest.approx(0.9)


def test_native_material_bridge_rejects_texture_transform(tmp_path):
    path = _write_material_texture_glb(tmp_path / "texture-transform.glb", texture_transform=True)
    document = NativeStaticMeshDocument(path)

    assert document.materials[0].base_color_texture.has_transform
    with pytest.raises(RuntimeError, match="KHR_texture_transform"):
        document.build_material_texture_data()


def test_native_document_rejects_unknown_required_extension(tmp_path):
    path = tmp_path / "required-extension.glb"
    positions = struct.pack(
        "<12f",
        1.0,
        2.0,
        3.0,
        99.0,
        4.0,
        5.0,
        6.0,
        99.0,
        7.0,
        8.0,
        9.0,
        99.0,
    )
    _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "extensionsRequired": ["VENDOR_not_supported"],
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(positions), "byteStride": 16}
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}
            ],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "mode": 4}]}],
        },
        positions,
    )
    with pytest.raises(RuntimeError, match="VENDOR_not_supported"):
        NativeStaticMeshDocument(path)


def test_native_document_rejects_required_basisu_without_ktx2_decoder(tmp_path):
    path = tmp_path / "required-basisu.glb"
    _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_texture_basisu"],
            "extensionsRequired": ["KHR_texture_basisu"],
        },
        b"",
    )

    with pytest.raises(RuntimeError, match="KHR_texture_basisu"):
        NativeStaticMeshDocument(path)


def test_native_document_ignores_optional_basisu_and_uses_core_fallback(tmp_path):
    path = tmp_path / "optional-basisu.glb"
    fallback = b"PNG-fallback"
    basisu = b"KTX2-unsupported"
    _write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_texture_basisu"],
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(fallback)},
                {
                    "buffer": 0,
                    "byteOffset": len(fallback),
                    "byteLength": len(basisu),
                },
            ],
            "images": [
                {"name": "Fallback", "mimeType": "image/png", "bufferView": 0},
                {"name": "BasisU", "mimeType": "image/ktx2", "bufferView": 1},
            ],
            "textures": [
                {
                    "source": 0,
                    "extensions": {"KHR_texture_basisu": {"source": 1}},
                }
            ],
        },
        fallback + basisu,
    )

    document = NativeStaticMeshDocument(path)

    assert document.textures[0].image_index == 0
    assert not document.textures[0].selected_basisu
    assert document.image_payload(document.textures[0].image_index) == fallback


def test_native_animation_bridge_preserves_step_vec3_scale_and_node_index(tmp_path):
    path = _write_bulk_animation_glb(tmp_path / "bulk-animation.glb")
    document = NativeStaticMeshDocument(path)

    clip = document.build_animation_clip(
        0,
        "pytest-native-glb-bulk-animation",
        convert_to_z_up=True,
    )

    assert clip.name == "ExactTracks"
    assert clip.track_count == 2
    assert clip.tracks[0]["target_node_index"] == 0
    assert clip.tracks[0]["interpolation"] == "step"
    assert tuple(clip.sample_track(0, 0.5)) == pytest.approx([1.0, -3.0, 2.0])
    assert tuple(clip.sample_track(1, 0.5)) == pytest.approx([2.0, 6.0, 4.0])


def test_native_animation_loader_publishes_before_first_edit(tmp_path):
    from termin.animation._animation_native import TcAnimationClip, tc_animation_declare
    from termin.base import clear_resource_loader, set_resource_loader

    document = NativeStaticMeshDocument(_write_bulk_animation_glb(tmp_path / "lazy.glb"))
    uid = str(uuid.uuid4())
    clip = tc_animation_declare(uid, "Cold")
    other = TcAnimationClip.from_uuid(uid)
    calls = []

    def load(resource_uuid):
        calls.append(resource_uuid)
        assert calls == [uid]
        return document.build_animation_clip(0, resource_uuid).is_valid

    set_resource_loader(load)
    try:
        clip.set_tps(2.0)
        assert calls == [uid]
        assert other.name == "ExactTracks"
        assert other.track_count == 2
        assert other.loop is True
        assert other.tps == 2.0
        assert other.duration == pytest.approx(0.5)
        assert calls == [uid]
    finally:
        clear_resource_loader()


def test_native_skin_keeps_column_major_inverse_bind_storage(tmp_path):
    path = _write_column_major_skin_glb(tmp_path / "column-major-skin.glb")
    document = NativeStaticMeshDocument(path)

    rig = document.rig_data()
    raw_matrix = np.frombuffer(
        rig["skins"][0]["inverse_bind_matrices"], dtype=np.float32
    )
    assert raw_matrix[12:15] == pytest.approx((-2.0, -3.0, -4.0))

    skeleton = document.build_skeleton(
        0,
        "pytest-native-column-major-skeleton",
        convert_to_z_up=False,
    )
    inverse_bind_matrix = skeleton.bones[0]["inverse_bind_matrix"]
    assert isinstance(inverse_bind_matrix, Mat44)
    assert (
        inverse_bind_matrix[3, 0],
        inverse_bind_matrix[3, 1],
        inverse_bind_matrix[3, 2],
    ) == pytest.approx((-2.0, -3.0, -4.0))


def _write_node_rotation_glb(path, magnitude=1.0):
    directions = np.asarray([[1.0, 2.0, 3.0, 4.0], [-4.0, 3.0, -2.0, 1.0]])
    return _write_glb(path, {
        "asset": {"version": "2.0"},
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [
            {"name": "Root", "children": [1], "rotation": (directions[0] * magnitude).tolist()},
            {"name": "Joint", "rotation": (directions[1] * magnitude).tolist()},
        ],
        "skins": [{"joints": [1]}],
    }, b"")


@pytest.mark.parametrize("magnitude", [2.0 ** -149, 1.0e-30, 7.0, 2.5e37])
@pytest.mark.parametrize("convert_to_z_up,blender_z_up_fix", [
    (False, False), (True, False), (False, True), (True, True),
])
def test_native_authored_rotations_normalize_before_pose_corrections(
    tmp_path, magnitude, convert_to_z_up, blender_z_up_fix,
):
    flags = {"convert_to_z_up": convert_to_z_up, "blender_z_up_fix": blender_z_up_fix}
    actual = NativeStaticMeshDocument(
        _write_node_rotation_glb(tmp_path / "scaled.glb", magnitude),
    ).prepared_rig_data(**flags)
    expected = NativeStaticMeshDocument(
        _write_node_rotation_glb(tmp_path / "unit-direction.glb"),
    ).prepared_rig_data(**flags)

    for actual_node, expected_node in zip(actual["nodes"], expected["nodes"], strict=True):
        assert np.isfinite(actual_node["rotation"]).all()
        assert np.linalg.norm(actual_node["rotation"]) == pytest.approx(1.0, abs=1e-6)
        np.testing.assert_allclose(actual_node["rotation"], expected_node["rotation"], atol=1e-6)


@pytest.mark.parametrize("magnitude", [5.0e-324, 1.0e-300, 1.0e300, 2.5e307])
def test_native_python_rig_ingress_preserves_finite_double_extremes(tmp_path, monkeypatch, magnitude):
    document = NativeStaticMeshDocument(_write_node_rotation_glb(tmp_path / "double-ingress.glb"))
    rig = copy.deepcopy(document.rig_data())
    for node in rig["nodes"]:
        node["rotation"] = (np.asarray(node["rotation"]) * magnitude).tolist()
    monkeypatch.setattr(document, "rig_data", lambda: rig)

    prepared = document.prepared_rig_data(convert_to_z_up=False)

    directions = np.asarray([[1.0, 2.0, 3.0, 4.0], [-4.0, 3.0, -2.0, 1.0]])
    for node, direction in zip(prepared["nodes"], directions, strict=True):
        assert np.isfinite(node["rotation"]).all()
        np.testing.assert_allclose(node["rotation"], direction / np.linalg.norm(direction), atol=1e-12)


@pytest.mark.parametrize("rotation", [
    [0.0, 0.0, 0.0, 0.0], [float("nan"), 0.0, 0.0, 1.0],
    [0.0, float("inf"), 0.0, 1.0], [0.0, 0.0, -float("inf"), 1.0],
])
def test_native_invalid_later_rotation_preserves_raw_rig_and_prepared_cache(
    tmp_path, monkeypatch, rotation,
):
    path = _write_node_rotation_glb(tmp_path / "invalid-rotation.glb")
    document = NativeStaticMeshDocument(path)
    raw = document.rig_data()
    retained = document.prepared_rig_data(convert_to_z_up=False)
    retained_rotations = [node["rotation"].copy() for node in retained["nodes"]]
    raw_rotations = [tuple(node["rotation"]) for node in raw["nodes"]]
    keys_before = set(document._prepared_rigs)
    incoming = copy.deepcopy(raw)
    broken = copy.deepcopy(incoming["nodes"][1])
    broken.update(name="Broken", rotation=rotation, parent_index=None, default_scene_root=False)
    incoming["nodes"].append(broken)
    monkeypatch.setattr(document, "rig_data", lambda: incoming)
    messages = []
    monkeypatch.setattr(log, "error", lambda message, **_: messages.append(message))

    with pytest.raises(ValueError, match="node 2.*Broken"):
        document.prepared_rig_data(convert_to_z_up=True, blender_z_up_fix=True)

    assert set(document._prepared_rigs) == keys_before
    assert document.prepared_rig_data(convert_to_z_up=False) is retained
    assert [tuple(node["rotation"]) for node in raw["nodes"]] == raw_rotations
    for node, expected in zip(retained["nodes"], retained_rotations, strict=True):
        np.testing.assert_array_equal(node["rotation"], expected)
    assert any(str(path) in message and "node 2" in message and "Broken" in message for message in messages)

    incoming["nodes"][2]["rotation"] = [0.0, 0.0, 0.0, 2.0]
    recovered = document.prepared_rig_data(convert_to_z_up=True, blender_z_up_fix=True)
    assert len(recovered["nodes"]) == 3
    np.testing.assert_array_equal(recovered["nodes"][2]["rotation"], [0.0, 0.0, 0.0, 1.0])


@pytest.mark.parametrize("scale", [
    [-2.0, 3.0, 4.0],
    [0.0, 3.0, 4.0], [2.0, 0.0, 4.0], [2.0, 3.0, 0.0],
    [2.0, 0.0, 0.0], [0.0, 3.0, 0.0], [0.0, 0.0, 4.0],
    [0.0, 0.0, 0.0],
])
def test_native_matrix_rotation_reconstructs_reflection_and_every_deficient_rank(tmp_path, scale):
    rotation = np.asarray([
        [2.0 / 15.0, -2.0 / 3.0, 11.0 / 15.0],
        [14.0 / 15.0, 1.0 / 3.0, 2.0 / 15.0],
        [-1.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0],
    ])
    authored = np.eye(4)
    authored[:3, :3] = rotation @ np.diag(scale)
    authored[:3, 3] = [4.0, 5.0, 6.0]
    path = _write_glb(tmp_path / "matrix-rank.glb", {
        "asset": {"version": "2.0"},
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"matrix": authored.T.reshape(-1).tolist()}],
    }, b"")
    first = NativeStaticMeshDocument(path).prepared_rig_data(convert_to_z_up=False)["nodes"][0]
    second = NativeStaticMeshDocument(path).prepared_rig_data(convert_to_z_up=False)["nodes"][0]
    x, y, z, w = first["rotation"]
    restored_rotation = np.asarray([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
    ])

    assert np.linalg.norm(first["rotation"]) == pytest.approx(1.0, abs=1e-6)
    np.testing.assert_allclose(restored_rotation @ np.diag(first["scale"]), authored[:3, :3], atol=1e-5)
    np.testing.assert_allclose(first["translation"], authored[:3, 3])
    np.testing.assert_array_equal(first["rotation"], second["rotation"])
    np.testing.assert_array_equal(first["scale"], second["scale"])


def test_glb_asset_default_cgltf_backend_publishes_children_and_node_targets(
    tmp_path, monkeypatch
):
    import termin_assets

    class _Material:
        is_valid = True

    class _InstantiationResourceManager:
        def get_material(self, name):
            assert name == "CookTorrancePBR"
            return _Material()

        def list_runtime_asset_names(self, asset_type):
            assert asset_type == "texture"
            return []

    DefaultResourceManager._reset_for_testing()
    resource_manager = DefaultResourceManager.instance()
    path = _write_production_native_glb(tmp_path / "production-native.glb")
    asset = GLBAsset(name="production-native", source_path=path)
    asset.set_resource_manager(resource_manager)
    asset.parse_spec(
        {
            "uuid": "pytest-production-native-glb",
            "convert_to_z_up": False,
            "normalize_scale": True,
        }
    )

    assert asset.ensure_loaded()
    assert isinstance(asset.scene_data, NativeGLBSceneData)
    assert list(asset.get_mesh_assets()) == ["Body"]
    assert asset.get_mesh_assets()["Body"].data.is_valid
    assert asset.scene_data.meshes[0].submeshes[0].material_index == -1
    assert list(asset.get_animation_assets()) == ["Move"]
    clip = asset.get_animation_assets()["Move"].clip
    assert clip.track_count == 1
    assert clip.tracks[0]["target_node_index"] == 1
    assert clip.tracks[0]["interpolation"] == "step"
    assert tuple(clip.sample_track(0, 1.0)) == pytest.approx((4.0, 6.0, 8.0))

    monkeypatch.setattr(
        termin_assets,
        "get_resource_manager",
        lambda: _InstantiationResourceManager(),
    )
    result = instantiate_glb(asset, name="Model")

    imported_root = result.entity.transform.children[0].entity
    animated = imported_root.transform.children[0].entity
    assert imported_root.name == "Root"
    assert tuple(imported_root.transform.local_scale()) == pytest.approx((1.0, 1.0, 1.0))
    assert animated.name == "Animated"
    assert tuple(animated.transform.local_position()) == pytest.approx((2.0, 0.0, 0.0))
    assert result.animation_player is not None
    assert result.animation_player.node_targets[1].name == "Animated"
    assert result.animation_player.node_targets[2] is None


@pytest.mark.parametrize("ensure_ascii", [True, False])
def test_native_glb_mesh_names_reuse_canonical_uuid_and_load_legacy_alias(tmp_path, ensure_ascii):
    from termin.mesh import TcMesh, tc_mesh_declare, tc_mesh_is_loaded
    from termin_assets import read_spec_file

    DefaultResourceManager._reset_for_testing()
    manager = DefaultResourceManager.instance()
    name = "Hair • 🚧"
    legacy_key = json.dumps(name, ensure_ascii=True)[1:-1]
    canonical_uuid, old_uuid, asset_uuid = (str(uuid.uuid4()) for _ in range(3))
    path = _write_production_native_glb(tmp_path / "unicode.glb", mesh_name=name, ensure_ascii=ensure_ascii)
    asset = GLBAsset(name="unicode", source_path=path)
    asset.set_resource_manager(manager)
    asset.parse_spec({
        "uuid": asset_uuid,
        "resources": {"meshes": {name: canonical_uuid, legacy_key: old_uuid}},
    })
    child, = asset.get_mesh_assets().values()
    assert manager.get_runtime_asset_by_uuid("mesh", old_uuid) is child
    assert manager.get_asset_by_uuid(canonical_uuid) is child
    assert TcMesh.from_uuid(old_uuid).uuid == canonical_uuid
    assert tc_mesh_declare(old_uuid, "Old name").name == child.name

    assert asset.ensure_loaded()
    assert asset.scene_data.meshes[0].name == name
    assert asset.get_mesh_assets() == {name: child}
    old_handle = TcMesh.from_uuid(old_uuid)
    assert tc_mesh_is_loaded(old_handle) and old_handle.vertex_count == 3
    saved = read_spec_file(str(path))
    assert saved["resources"]["meshes"] == {name: canonical_uuid}
    assert saved["resources"]["mesh_aliases"] == {old_uuid: canonical_uuid}

    DefaultResourceManager._reset_for_testing()
    manager = DefaultResourceManager.instance()
    reopened = GLBAsset(name="unicode", source_path=path)
    reopened.set_resource_manager(manager)
    reopened.parse_spec(saved)
    assert reopened.ensure_loaded()
    assert manager.get_runtime_asset_by_uuid("mesh", old_uuid) is reopened.get_mesh_assets()[name]
    assert TcMesh.from_uuid(old_uuid).uuid == canonical_uuid


@pytest.mark.parametrize("backend", ["cgltf", "python"])
def test_mesh_provider_prepares_only_the_requested_glb_child(tmp_path, backend, monkeypatch):
    from concurrent.futures import ThreadPoolExecutor
    from threading import Event
    from termin.mesh import MeshLoadRequest, MeshLoadStatus
    from termin_assets import set_resource_manager_factory

    positions = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
    keys = {name: str(uuid.uuid4()) for name in ("Shell", "Light")}
    path = _write_glb(tmp_path / "tower.glb", {
        "asset": {"version": "2.0"},
        "bufferViews": [{"buffer": 0, "byteLength": len(positions)}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                       "min": [0, 0, 0], "max": [1, 1, 0]}],
        "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0}}]} for name in keys],
        "nodes": [{"mesh": 0}, {"mesh": 1}],
        "scenes": [{"nodes": [0, 1]}], "scene": 0,
    }, positions)
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    parent = GLBAsset(name="tower", source_path=path)
    parent.set_resource_manager(manager)
    parent.parse_spec({"import_backend": backend, "resources": {"meshes": keys}})
    shell, light = (parent.get_mesh_assets()[key] for key in keys)
    entered, release = Event(), Event()
    parsing, allow_parse, joining = Event(), Event(), Event()
    prepare_light = light.prepare_geometry
    prepare = shell.prepare_geometry
    opens = []
    parse = parent._parse_content

    def open_source(content):
        opens.append(True)
        parsing.set()
        assert allow_parse.wait(10)
        return parse(content)

    def joining_light(context):
        joining.set()
        return prepare_light(context)

    def blocked(context):
        geometry = prepare(context)
        entered.set()
        assert release.wait(10)
        return geometry

    def fail_parse(content):
        raise ValueError("injected container failure")

    def fail_after_prepare(context):
        prepare(context)
        raise ValueError("injected child failure")

    try:
        with monkeypatch.context() as changes:
            changes.setattr(parent, "_parse_content", fail_parse)
            assert MeshLoadRequest(shell.cached_data).status == MeshLoadStatus.FAILED
            assert not parent.is_loaded and not shell.is_loaded and not light.is_loaded
        monkeypatch.setattr(parent, "_parse_content", open_source)
        monkeypatch.setattr(shell, "prepare_geometry", blocked)
        monkeypatch.setattr(light, "prepare_geometry", joining_light)
        with ThreadPoolExecutor(2) as pool:
            worker = pool.submit(MeshLoadRequest, shell.cached_data)
            try:
                assert parsing.wait(5)
                sibling = pool.submit(MeshLoadRequest, light.cached_data)
                assert joining.wait(5)
                assert not parent.is_loaded and not shell.is_loaded and not light.is_loaded
                assert MeshLoadRequest(light.cached_data, deferred=True).status == MeshLoadStatus.PENDING
                allow_parse.set()
                assert entered.wait(5)
                assert sibling.result(timeout=5).status == MeshLoadStatus.LOADED
                assert light.ensure_loaded() and light.cached_data.mesh.vertex_count == 3
                assert not shell.is_loaded and not parent.is_loaded
                assert MeshLoadRequest(shell.cached_data).status == MeshLoadStatus.PENDING
            finally:
                allow_parse.set()
                release.set()
            assert worker.result().status == MeshLoadStatus.LOADED
        assert shell.is_loaded and shell.cached_data.version == light.cached_data.version == 1
        assert len(opens) == 1
        monkeypatch.setattr(shell, "prepare_geometry", fail_after_prepare)
        assert MeshLoadRequest(shell.cached_data, reload=True).status == MeshLoadStatus.FAILED
        assert shell.cached_data.version == light.cached_data.version == 1
        monkeypatch.setattr(shell, "prepare_geometry", prepare)
        assert MeshLoadRequest(shell.cached_data, reload=True).status == MeshLoadStatus.LOADED
        assert shell.cached_data.version == 2 and light.cached_data.version == 1
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def _glb_project():
    from termin.glb_adapters.asset_plugin import GLBImportPlugin, GLBRuntimePlugin
    from termin_assets import PluginPreLoader

    manager = DefaultResourceManager()
    manager.asset_type_plugins.register_runtime(GLBRuntimePlugin())
    return manager, PluginPreLoader(GLBImportPlugin(), manager)


def _register_model(manager, loader, path):
    result = loader.preload(str(path))
    registration = manager.register_file(result)
    assert registration is not None
    asset = manager.get_asset_by_uuid(registration.uuid)
    assert asset.ensure_loaded()
    return asset


def _model_children(asset):
    return (asset.get_mesh_assets()["Body"], asset.get_skeleton_assets()["skeleton"],
            asset.get_animation_assets()["Move"])


@pytest.mark.parametrize("backend", ["cgltf", "python"])
def test_scene_rig_preparation_preserves_records_and_matches_full_import(tmp_path, backend):
    from concurrent.futures import ThreadPoolExecutor
    from types import SimpleNamespace

    from termin.glb_adapters.scene_rigs import plan_scene_rigs
    from termin_assets import set_resource_manager_factory

    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    try:
        path = _write_production_native_glb(tmp_path / "pose.glb", with_skin=True)
        parent = GLBAsset(name="pose", source_path=path)
        parent.set_resource_manager(manager)
        parent.parse_spec({"import_backend": backend, "resources": {
            "meshes": {"Body": str(uuid.uuid4())},
            "animations": {"Move": str(uuid.uuid4())},
            "skeletons": {"skeleton": str(uuid.uuid4())},
        }})
        mesh, rig, clip = _model_children(parent)
        skeleton, animation = rig.cached_data, clip.cached_data
        components = {
            "AnimationPlayer": [SimpleNamespace(clips=[animation, animation])],
            "SkeletonController": [SimpleNamespace(skeleton=skeleton)],
        }
        scene = SimpleNamespace(get_components_of_type=components.__getitem__)
        work = plan_scene_rigs(scene, manager)
        assert work(lambda: True) is None
        with ThreadPoolExecutor(1) as pool:
            publish = pool.submit(work, lambda: False).result()
        assert not clip.is_loaded and not rig.is_loaded
        set_resource_manager_factory(None)
        with pytest.raises(RuntimeError, match="catalog changed"):
            publish()
        assert not clip.is_loaded and not rig.is_loaded
        set_resource_manager_factory(lambda: manager)
        # A reimport can retire a record and reuse its UUID without changing
        # the logical parent, catalog or key while preparation is in flight.
        from termin.skeleton._skeleton_native import tc_skeleton_declare

        assert skeleton._unpublish()
        skeleton = tc_skeleton_declare(rig.uuid, "replacement")
        rig.set_runtime_data(skeleton, loaded=False)
        with pytest.raises(RuntimeError, match="no longer published"):
            publish()
        assert not clip.is_loaded and not rig.is_loaded
        components["SkeletonController"][0].skeleton = skeleton
        with ThreadPoolExecutor(1) as pool:
            publish = pool.submit(plan_scene_rigs(scene, manager), lambda: False).result()
        publish()
        assert clip.is_loaded and rig.is_loaded
        assert not mesh.is_loaded and not parent.is_loaded
        assert animation._same_record(clip.cached_data) and skeleton._same_record(rig.cached_data)
        assert plan_scene_rigs(scene, manager) is None
        assert skeleton.bone_count == 1
        poses = [tuple(animation.sample_track(0, t)) for t in (0., .5, 1.)]
        assert parent.ensure_loaded()
        for t, pose in zip((0., .5, 1.), poses, strict=True):
            assert tuple(clip.data.sample_track(0, t)) == pytest.approx(pose)
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def _mesh_width(asset):
    return np.asarray(asset.data.mesh.get_vertices_buffer()).reshape(3, -1)[1, 0]


def test_same_named_models_keep_distinct_children_across_reload_and_reopen(tmp_path):
    from termin_assets import read_spec_file

    paths = [tmp_path / folder / "Model.glb" for folder in ("A", "B")]
    for path, width in zip(paths, (1., 3.), strict=True):
        path.parent.mkdir()
        _write_production_native_glb(path, width=width, with_skin=True)
    manager, loader = _glb_project()
    first, second = [_register_model(manager, loader, p) for p in paths]
    children = [_model_children(asset) for asset in (first, second)]
    assert len({child.uuid for group in children for child in group}) == 6
    for path, parent, group in zip(paths, (first, second), children, strict=True):
        resources = read_spec_file(str(path))["resources"]
        assert resources == {"meshes": {"Body": group[0].uuid}, "skeletons": {"skeleton": group[1].uuid},
                             "animations": {"Move": group[2].uuid}}
        for child in group:
            assert child.embedded_parent is parent
            assert manager.get_asset_by_uuid(child.uuid) is child
            assert type(child.data).from_uuid(child.uuid).uuid == child.uuid
    assert [_mesh_width(group[0]) for group in children] == [1., 3.]
    retained = children[1][0].data.mesh
    _write_production_native_glb(paths[1], width=5., with_skin=True)
    assert manager.reload_file(loader.preload(str(paths[1])))
    assert [_mesh_width(group[0]) for group in children] == [1., 5.]
    current = children[1][0].data.mesh
    assert current.version_key[:2] == retained.version_key[:2]
    assert current.version == retained.version + 1
    assert retained.vertices[1, 0] == 3.
    assert current.vertices[1, 0] == 5.
    reopened, reader = _glb_project()
    for path, group in zip(reversed(paths), reversed(children), strict=True):
        restored = _model_children(_register_model(reopened, reader, path))
        assert [c.uuid for c in restored] == [c.uuid for c in group]


def test_conflicting_glb_sidecar_cannot_take_another_models_mesh(tmp_path):
    from termin_assets import write_spec_file

    manager, loader = _glb_project()
    first = _register_model(manager, loader, _write_production_native_glb(tmp_path / "One.glb"))
    mesh = first.get_mesh_assets()["Body"]
    path = _write_production_native_glb(tmp_path / "Two.glb", width=5.)
    assert write_spec_file(str(path), {"uuid": str(uuid.uuid4()), "resources": {"meshes": {"Body": mesh.uuid}}})
    with pytest.raises(ValueError, match=mesh.uuid):
        manager.register_file(loader.preload(str(path)))
    assert mesh.embedded_parent is first
    assert mesh.name == "One_Body"
    assert _mesh_width(mesh) == 1.


def test_glb_retired_children_leave_lookups_but_scene_handles_survive(tmp_path):
    from termin_assets import read_spec_file, write_spec_file

    manager, loader = _glb_project()
    path = _write_production_native_glb(tmp_path / "Ship.glb", with_skin=True)
    alias, canonical = str(uuid.uuid4()), str(uuid.uuid4())
    assert write_spec_file(str(path), {
        "uuid": str(uuid.uuid4()),
        "resources": {"meshes": {"Body": canonical}, "mesh_aliases": {alias: canonical}},
    })
    asset = _register_model(manager, loader, path)
    children = _model_children(asset)
    held = [type(child.data).from_uuid(child.uuid) for child in children]
    assert tc_mesh_get(alias).uuid == canonical
    before = read_spec_file(str(path))
    _write_indexed_triangle_glb(path, 5123)
    assert manager.reload_file(loader.preload(str(path)))
    assert list(asset.get_mesh_assets()) == ["StridedTriangle"]
    assert not asset.get_skeleton_assets() and not asset.get_animation_assets()
    replacement = asset.get_mesh_assets()["StridedTriangle"]
    assert read_spec_file(str(path))["resources"] == {"meshes": {"StridedTriangle": replacement.uuid}}
    assert manager.get_asset_by_uuid(alias) is None and tc_mesh_get(alias) is None
    for child, handle in zip(children, held, strict=True):
        assert manager.get_asset_by_uuid(child.uuid) is None
        assert child.embedded_parent is None and child.data is None
        assert handle.is_valid and not type(handle).from_uuid(child.uuid).is_valid
    assert held[0].vertex_count == 3 and held[1].bone_count == 1
    assert held[2].duration > 0

    # Restore a prior export while the old scene still retains its handles.
    assert manager.unregister_file(loader.preload(str(path)))
    assert manager.get_asset_by_uuid(replacement.uuid) is None
    assert write_spec_file(str(path), before)
    _write_production_native_glb(path, width=7., with_skin=True)
    new_children = _model_children(_register_model(manager, loader, path))
    assert _mesh_width(new_children[0]) == 7.
    assert np.asarray(held[0].mesh.get_vertices_buffer()).reshape(3, -1)[1, 0] == 1.
    del handle, held
    gc.collect()
    for child in new_children:
        assert type(child.data).from_uuid(child.uuid).is_valid
    assert tc_mesh_get(alias).uuid == canonical


def test_glb_file_removal_and_reopen_retains_sidecar_identity(tmp_path):
    from termin_assets import read_spec_file

    manager, loader = _glb_project()
    path = _write_production_native_glb(tmp_path / "Model.glb", with_skin=True)
    assert loader.on_file_added(str(path))
    parent = manager.get_asset_by_uuid(read_spec_file(str(path))["uuid"])
    assert parent.ensure_loaded()
    children = _model_children(parent)
    held = [child.data for child in children]
    path.unlink()
    loader.on_file_removed(str(path))
    assert not parent.is_loaded and not parent.get_mesh_assets()
    assert manager.get_asset_by_uuid(parent.uuid) is None
    for child, handle in zip(children, held, strict=True):
        assert manager.get_asset_by_uuid(child.uuid) is None
        assert not type(handle).from_uuid(child.uuid).is_valid and handle.is_valid
    _write_production_native_glb(path, with_skin=True)
    reopened, reader = _glb_project()
    restored = _model_children(_register_model(reopened, reader, path))
    assert [child.uuid for child in children] == [child.uuid for child in restored]


def test_native_prepared_mesh_rejects_stale_publication(tmp_path):
    path = _write_production_native_glb(tmp_path / "Prepared.glb", width=2.)
    doc = NativeStaticMeshDocument(path)
    key = str(uuid.uuid4())
    owner = doc.build_mesh(0, key)
    held = owner.mesh
    stale = doc.prepare_mesh(0, key, existing=owner)
    fresh = doc.prepare_mesh(0, key, existing=owner)
    current = fresh.publish()
    assert current.version == held.version + 1
    with pytest.raises(RuntimeError, match="could not publish prepared GLB mesh"):
        stale.publish()
    assert owner.mesh.version_key == current.mesh.version_key
    assert owner.version == held.version + 1
    assert owner._unpublish()
    del stale, fresh, owner, current
    gc.collect()
    assert held.ref_count == 0
    assert held.vertices[1, 0] == 2.


@pytest.mark.parametrize("backend", ["cgltf", "python"])
def test_glb_reimport_rejects_all_meshes_on_second_version_conflict(tmp_path, monkeypatch, backend):
    from termin.glb.native import NativeGLBDocument
    from termin.glb_adapters import instantiator
    from termin_assets import read_spec_file, write_spec_file

    manager, loader = _glb_project()
    path = _write_production_native_glb(tmp_path / "Ship.glb", with_skin=True, extra_meshes=("Tail",))
    alias, canonical = str(uuid.uuid4()), str(uuid.uuid4())
    assert write_spec_file(str(path), {
        "uuid": str(uuid.uuid4()), "import_backend": backend,
        "resources": {"meshes": {"Body": canonical}, "mesh_aliases": {alias: canonical}},
    })
    asset = _register_model(manager, loader, path)
    spec = read_spec_file(str(path))
    body, rig, clip = _model_children(asset)
    tail = asset.get_mesh_assets()["Tail"]
    held = [body.data.mesh, tail.data.mesh]
    refs = [mesh.ref_count for mesh in held]
    _write_production_native_glb(path, width=7., extra_meshes=("Tail", "Wing"))

    def competing_writer():
        existing = tail.cached_data
        existing._replace_content(existing, existing.version)

    with monkeypatch.context() as patch:
        if backend == "cgltf":
            prepare = NativeGLBDocument.prepare_mesh

            def prepare_mesh(document, index, *args, **kwargs):
                prepared = prepare(document, index, *args, **kwargs)
                if index == 1:
                    competing_writer()
                return prepared

            patch.setattr(NativeGLBDocument, "prepare_mesh", prepare_mesh)
        else:
            geometry = instantiator._glb_mesh_geometry

            def prepare_geometry(mesh):
                result = geometry(mesh)
                if mesh.name == "Tail":
                    competing_writer()
                return result

            patch.setattr(instantiator, "_glb_mesh_geometry", prepare_geometry)
        assert not manager.reload_file(loader.preload(str(path)))

    gc.collect()
    assert [mesh.ref_count for mesh in held] == refs
    assert body.data.version == held[0].version
    assert tail.data.version == held[1].version + 1
    assert [_mesh_width(body), _mesh_width(tail)] == [1., 1.]
    assert asset.get_mesh_assets() == {"Body": body, "Tail": tail}
    assert _model_children(asset) == (body, rig, clip)
    assert read_spec_file(str(path)) == spec
    assert manager.get_asset_by_uuid(alias) is body and tc_mesh_get(alias).uuid == canonical

    assert manager.reload_file(loader.preload(str(path)))
    assert [_mesh_width(body), _mesh_width(tail), _mesh_width(asset.get_mesh_assets()["Wing"])] == [7., 7., 7.]
    assert body.data.version == held[0].version + 1
    assert tail.data.version == held[1].version + 2
    assert [mesh.vertices[1, 0] for mesh in held] == [1., 1.]
    assert manager.get_asset_by_uuid(rig.uuid) is None
    assert manager.get_asset_by_uuid(alias) is body and tc_mesh_get(alias).uuid == canonical


def test_failed_glb_reimport_keeps_previous_children_and_payloads(tmp_path, monkeypatch):
    from termin.glb.native import NativeGLBDocument
    from termin_assets import read_spec_file

    manager, loader = _glb_project()
    path = _write_production_native_glb(tmp_path / "Ship.glb", with_skin=True)
    asset = _register_model(manager, loader, path)
    children = _model_children(asset)
    previous = _mesh_snapshot(children[0].data)
    spec = read_spec_file(str(path))
    _write_production_native_glb(path, width=7.)
    with monkeypatch.context() as patch:
        def fail_clip(*args, **kwargs):
            raise ValueError("invalid animation after building the mesh")
        patch.setattr(NativeGLBDocument, "build_animation_clip", fail_clip)
        assert not manager.reload_file(loader.preload(str(path)))
    assert _model_children(asset) == children
    assert _mesh_snapshot(children[0].data) == previous
    assert read_spec_file(str(path)) == spec
    assert manager.reload_file(loader.preload(str(path)))
    assert _mesh_width(children[0]) == 7.
    assert manager.get_asset_by_uuid(children[1].uuid) is None


def test_glb_asset_cgltf_backend_rejects_duplicate_animation_names(tmp_path):
    path = _write_production_native_glb(
        tmp_path / "duplicate-animation.glb", duplicate_animation_name=True
    )
    document = NativeStaticMeshDocument(path)

    with pytest.raises(
        RuntimeError,
        match=r"duplicate-animation\.glb: duplicate animation names.*'Move'",
    ):
        NativeGLBSceneData(
            document,
            convert_to_z_up=False,
            blender_z_up_fix=False,
            normalize_scale=False,
        )


def test_glb_asset_default_cgltf_failure_never_falls_back_to_python(
    tmp_path, monkeypatch
):
    import termin.glb.loader as legacy_loader

    path = tmp_path / "malformed.glb"
    path.write_bytes(b"not a GLB")
    legacy_called = False

    def fail_if_called(*_args, **_kwargs):
        nonlocal legacy_called
        legacy_called = True
        raise AssertionError("legacy GLB loader must not be called")

    monkeypatch.setattr(legacy_loader, "load_glb_file_from_buffer", fail_if_called)
    monkeypatch.setattr(legacy_loader, "load_glb_file_normalized", fail_if_called)
    asset = GLBAsset(name="malformed", source_path=path)

    assert not asset.ensure_loaded()
    assert not legacy_called
