import copy
import gc
import json
from pathlib import Path
import uuid

import numpy as np
import pytest

from glb_mesh_fixtures import (
    GlbBuffer,
    write_directional_triangle_glb,
    write_glb,
    write_indexed_triangle_glb,
    write_morph_glb,
    write_normalized_tangent_glb,
    write_sparse_triangle_glb,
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
    buf = GlbBuffer()
    times = buf.add([0, 1])
    translations = buf.add([(1, 2, 3), (7, 8, 9)])
    scales = buf.add([(1, 2, 3), (3, 6, 9)])
    return buf.write(path, {
        "nodes": [{"name": "Animated"}],
        "animations": [{
            "name": "ExactTracks",
            "samplers": [
                {"input": times, "output": translations, "interpolation": "STEP"},
                {"input": times, "output": scales, "interpolation": "LINEAR"},
            ],
            "channels": [
                {"sampler": 0, "target": {"node": 0, "path": "translation"}},
                {"sampler": 1, "target": {"node": 0, "path": "scale"}},
            ],
        }],
    })


def _write_column_major_skin_glb(path: Path) -> Path:
    buf = GlbBuffer()
    inverse_bind = buf.add([[
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        -2, -3, -4, 1,
    ]])
    return buf.write(path, {
        "nodes": [{"name": "Joint"}],
        "skins": [{"name": "Skin", "joints": [0], "inverseBindMatrices": inverse_bind}],
    })


def _write_production_native_glb(
    path: Path, *, duplicate_animation_name: bool = False, mesh_name: str = "Body", ensure_ascii: bool = True,
    width: float = 1.0, with_skin: bool = False, extra_meshes: tuple[str, ...] = (),
) -> Path:
    buf = GlbBuffer()
    primitive = {
        "attributes": {"POSITION": buf.add([(0, 0, 0), (width, 0, 0), (0, 1, 0)])},
        "indices": buf.add([0, 1, 2], 5123),
    }
    animation = {
        "name": "Move",
        "samplers": [{
            "input": buf.add([0, 1]), "output": buf.add([(0, 0, 0), (2, 3, 4)]), "interpolation": "STEP",
        }],
        "channels": [{"sampler": 0, "target": {"node": 1, "path": "translation"}}],
    }
    return buf.write(path, {
        "scene": 0, "scenes": [{"nodes": [0]}],
        "meshes": [{"name": name, "primitives": [primitive]} for name in (mesh_name, *extra_meshes)],
        "nodes": [
            {"name": "Root", "scale": [2.0, 2.0, 2.0], "children": [1]},
            {"name": "Animated", "translation": [1.0, 0.0, 0.0]},
            {"name": "MeshResource", "mesh": 0},
            *({"name": name, "mesh": i} for i, name in enumerate(extra_meshes, 1)),
        ],
        "animations": [animation, animation] if duplicate_animation_name else [animation],
        "skins": [{"name": "Skin", "joints": [1]}] if with_skin else [],
    }, ensure_ascii=ensure_ascii)


def _build_mesh(path, *, convert_to_z_up=False):
    return NativeStaticMeshDocument(path).build_mesh(0, str(uuid.uuid4()), convert_to_z_up=convert_to_z_up)


def _vertices(mesh):
    return np.asarray(mesh.mesh.get_vertices_buffer()).reshape(mesh.vertex_count, mesh.stride // 4)


def _mesh_snapshot(mesh):
    return (
        mesh.uuid, mesh.name, mesh.version, mesh.stride,
        mesh.vertex_count, mesh.index_count, mesh.submesh_count,
        np.asarray(mesh.mesh.get_vertices_buffer()).tobytes(),
        np.asarray(mesh.mesh.get_indices_buffer()).tobytes(),
        tuple((section.name, section.material_slot) for section in mesh.submeshes),
    )


def _assert_direction_build_rejected_without_publication(path: Path, semantic: str, location: str):
    document = NativeStaticMeshDocument(path)
    sentinel = _build_mesh(write_indexed_triangle_glb(path.parent / "sentinel.glb", 5123))
    before = _mesh_snapshot(sentinel)
    fresh_uuid = str(uuid.uuid4())
    log.capture_start(128)
    try:
        for target_uuid in (sentinel.uuid, fresh_uuid):
            with pytest.raises(RuntimeError, match="^invalid_format:") as failure:
                document.build_mesh(0, target_uuid, name="replacement", convert_to_z_up=False)
            message = str(failure.value).removeprefix("invalid_format: ")
            for detail in (path.name, "mesh[0]", "primitive[0]", semantic, location):
                assert detail in message
            records, dropped = log.capture_drain(128)
            assert dropped == 0
            assert any(level == log.Level.ERROR and message in record for level, record in records)
    finally:
        log.capture_stop()
    assert _mesh_snapshot(sentinel) == before
    assert _mesh_snapshot(tc_mesh_get(sentinel.uuid)) == before
    assert tc_mesh_get(fresh_uuid) is None


def _write_multi_primitive_glb(path: Path) -> Path:
    buf = GlbBuffer()
    primitives = []
    for material, x in enumerate((0, 2)):
        positions = buf.add([(x, 0, 0), (x + 1, 0, 0), (x, 1, 0)])
        primitives.append({"attributes": {"POSITION": positions}, "material": material})
    return buf.write(path, {
        "materials": [{"name": "First"}, {"name": "Second"}],
        "meshes": [{"name": "Multi", "primitives": primitives}],
    })


def _write_material_texture_glb(path: Path, *, texture_transform: bool = False) -> Path:
    buf = GlbBuffer()
    positions = buf.add([(0, 0, 0), (1, 0, 0), (0, 1, 0)])
    base_color_view = {"index": 0, "texCoord": 0}
    if texture_transform:
        base_color_view["extensions"] = {"KHR_texture_transform": {"offset": [0.25, 0.5]}}
    return buf.write(path, {
        "extensionsUsed": ["EXT_texture_webp"],
        "extensionsRequired": ["EXT_texture_webp"],
        "images": [
            {"name": "Fallback", "mimeType": "image/png", "bufferView": buf.view(b"PNG-fallback")},
            {"name": "SelectedWebP", "mimeType": "image/webp", "bufferView": buf.view(b"WEBP-selected")},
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
        "meshes": [{
            "name": "MaterialTriangle",
            "primitives": [{"attributes": {"POSITION": positions}, "material": 0}],
        }],
    })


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
    info, = document.meshes
    assert (info.name, info.primitive_count, info.skinned) == ("Mesh", 1, False)
    assert (info.vertex_count, info.index_count) == (24, 36)
    assert info.primitives == (
        NativePrimitiveInfo(first_index=0, index_count=36, material_index=0, material_slot=0),
    )

    raw = document.build_mesh(0, "pytest-native-box-raw", convert_to_z_up=False)
    converted = document.build_mesh(0, "pytest-native-box-z-up", convert_to_z_up=True)
    del document  # Both published meshes must outlive the mapped source.

    assert raw.vertex_count == converted.vertex_count == 24
    assert raw.index_count == converted.index_count == 36
    assert raw.submesh_count == converted.submesh_count == 1
    assert raw.stride == converted.stride == 24
    assert raw.submeshes[0].name == "Mesh/Red"

    # Both position and normal transform as (x, -z, y).
    vectors = _vertices(raw).reshape(-1, 3)
    np.testing.assert_array_equal(_vertices(converted).reshape(-1, 3), vectors[:, [0, 2, 1]] * [1, -1, 1])


def test_native_document_errors_include_source_path(tmp_path):
    source = _FIXTURES / "Box.glb"
    truncated = tmp_path / "truncated.glb"
    truncated.write_bytes(source.read_bytes()[:32])

    with pytest.raises(RuntimeError, match="truncated\\.glb"):
        NativeStaticMeshDocument(truncated)

    with pytest.raises(RuntimeError, match="binary GLB only"):
        NativeStaticMeshDocument(_FIXTURES / "TriangleWithoutIndices.gltf")


@pytest.mark.parametrize("component_type", [5121, 5123, 5125, None])
def test_native_static_mesh_supports_index_widths_nonindexed_and_stride(tmp_path, component_type):
    # This position-only fixture is deliberately collinear: no direction
    # generation is requested, so geometric degeneracy remains accepted.
    path = write_indexed_triangle_glb(tmp_path / "triangle.glb", component_type, indices=(2, 0, 1))
    mesh = _build_mesh(path, convert_to_z_up=True)

    assert (mesh.vertex_count, mesh.index_count, mesh.stride) == (3, 3, 12)
    expected = [0, 1, 2] if component_type is None else [2, 0, 1]
    np.testing.assert_array_equal(mesh.mesh.get_indices_buffer(), expected)
    np.testing.assert_array_equal(_vertices(mesh), [[1, -3, 2], [4, -6, 5], [7, -9, 8]])


def test_native_static_mesh_reads_sparse_position_accessor(tmp_path):
    mesh = _build_mesh(write_sparse_triangle_glb(tmp_path / "sparse.glb"))
    np.testing.assert_array_equal(_vertices(mesh), [[1, 2, 3], [4, 5, 6], [7, 8, 9]])


@pytest.mark.parametrize("convert", [False, True])
@pytest.mark.parametrize("defaults", [None, [0.25, 0.5]])
def test_native_morph_target_ranges_axes_and_node_overrides(tmp_path, convert, defaults):
    path = write_morph_glb(tmp_path / "morph.glb", defaults=defaults)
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
    good = NativeStaticMeshDocument(write_morph_glb(tmp_path / "good.glb"))
    bad = NativeStaticMeshDocument(write_morph_glb(tmp_path / "bad.glb", invalid=True))
    mesh = good.build_mesh(0, str(uuid.uuid4()))
    version = mesh.version
    with pytest.raises(RuntimeError, match=r"bad\.glb.*POSITION.*non-finite"):
        bad.build_mesh(0, mesh.uuid)
    assert mesh.version == version
    assert mesh.mesh.morph_positions[0, 2, 1] == -9


@pytest.mark.parametrize("authored,mirrored_uv,signs", [
    pytest.param(True, False, [1, 1, -1], id="authored"),
    pytest.param(False, False, [-1, -1, -1], id="generated"),
    pytest.param(False, True, [1, 1, 1], id="mirrored"),
])
def test_native_normalized_attributes_and_tangent_frame(tmp_path, authored, mirrored_uv, signs):
    path = write_normalized_tangent_glb(
        tmp_path / "normalized.glb", include_tangent=authored, mirrored_uv=mirrored_uv,
    )
    mesh = _build_mesh(path)
    assert mesh.stride == 48
    vertices = _vertices(mesh)
    half = np.sqrt(0.5)
    uvs = [[0, 1], [1, 1], [0, 0]] if mirrored_uv else [[0, 0], [1, 0], [0, 1]]
    # Only generated tangents are projected onto the normal's tangent plane.
    tangent = [1, 0, 0] if authored else [half, 0, half]
    np.testing.assert_allclose(vertices[:, 3:6], [[half, 0, -half]] * 3, atol=1e-6)
    np.testing.assert_array_equal(vertices[:, 6:8], uvs)
    np.testing.assert_allclose(vertices[:, 8:11], [tangent] * 3, atol=1e-6)
    np.testing.assert_array_equal(vertices[:, 11], signs)


@pytest.mark.parametrize("skinned,normal,tangent", [
    pytest.param(False, (1, 0, -1), (8, 0, 0, 1), id="nonunit"),
    pytest.param(True, (1e38, 1e38, -1e38), (1e38, -1e38, 1e38, -1), id="skinned-large-finite"),
])
def test_native_mesh_normalizes_authored_directions_for_static_and_skinned_ingress(
    tmp_path, skinned, normal, tangent
):
    path = write_directional_triangle_glb(
        tmp_path / "authored-directions.glb", normals=(normal,) * 3,
        tangents=(tangent,) * 3, skinned=skinned,
    )
    mesh = _build_mesh(path)
    assert mesh.stride == (80 if skinned else 48)
    vertices = _vertices(mesh)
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
    path = write_directional_triangle_glb(
        tmp_path / "generated-directions.glb", normals=None,
        positions=((0.0, 0.0, 0.0), (8.0, 0.0, 0.0), (0.0, 3.0, 0.0)),
    )
    mesh = _build_mesh(path, convert_to_z_up=convert_to_z_up)
    assert mesh.stride == 48
    vertices = _vertices(mesh)
    normal = (0.0, -1.0, 0.0) if convert_to_z_up else (0.0, 0.0, 1.0)
    np.testing.assert_allclose(vertices[:, 3:6], [normal] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 8:11], [[1.0, 0.0, 0.0]] * 3, atol=1e-6)
    np.testing.assert_allclose(vertices[:, 11], 1.0)


def test_native_static_mesh_skips_zero_uv_triangle_when_valid_neighbors_cover_every_vertex(tmp_path):
    path = write_directional_triangle_glb(
        tmp_path / "mixed-uv.glb",
        positions=((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0), (0.0, 1.0, 0.0)),
        normals=((0.0, 0.0, 1.0),) * 4,
        uvs=((0.0, 0.0), (1.0, 0.0), (2.0, 0.0), (0.0, 1.0)),
        indices=(0, 1, 2, 0, 1, 3, 0, 2, 3),
    )
    mesh = _build_mesh(path)
    assert mesh.stride == 48
    vertices = _vertices(mesh)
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
    path = write_directional_triangle_glb(
        tmp_path / "incomplete-frame.glb",
        positions=positions,
        normals=((0.0, 0.0, 1.0),) * 6,
        uvs=uv_triangle * 2,
        indices=tuple(range(6)),
        secondary_primitive_uvs=incomplete_uvs,
    )
    mesh = _build_mesh(path)

    assert (mesh.vertex_count, mesh.index_count, mesh.submesh_count, mesh.stride) == (12, 12, 2, 48)
    np.testing.assert_array_equal(np.asarray(mesh.mesh.get_indices_buffer()), np.arange(12))
    vertices = _vertices(mesh)
    np.testing.assert_array_equal(vertices[:, :3], positions * 2)
    np.testing.assert_array_equal(vertices[:, 3:6], [(0.0, 0.0, 1.0)] * 12)
    np.testing.assert_array_equal(vertices[:, 6:8], uv_triangle * 2 + incomplete_uvs)
    np.testing.assert_array_equal(vertices[:6, 8:12], [(1.0, 0.0, 0.0, 1.0)] * 6)
    np.testing.assert_array_equal(vertices[6:, 8:12], np.zeros((6, 4)))


@pytest.mark.parametrize("skinned,kind,rgba,denominator", [
    (False, 5126, (0.25, 0.125, 0.75), 1.0),
    (True, 5126, (0.25, 0.125, 0.75, 0.5), 1.0),
    (True, 5121, (64, 32, 192), 255.0),
    (False, 5121, (64, 32, 192, 128), 255.0),
    (False, 5123, (65535, 32768, 0), 65535.0),
    (True, 5123, (65535, 32768, 0, 16384), 65535.0),
])
def test_native_mesh_color_and_neutral_primitive(tmp_path, skinned, kind, rgba, denominator):
    path = write_directional_triangle_glb(
        tmp_path / "color.glb", skinned=skinned, colors=(rgba,) * 3, color_type=kind,
        secondary_primitive_uvs=((0., 0.), (1., 0.), (0., 1.)),
    )
    mesh = _build_mesh(path)
    assert mesh.stride == (96 if skinned else 64)
    assert mesh.mesh.layout.find("color")["offset"] == mesh.stride - 16
    vertices = _vertices(mesh)
    expected = np.ones((6, 4))
    expected[:3, :len(rgba)] = np.asarray(rgba) / denominator
    np.testing.assert_allclose(vertices[:, -4:], expected)


@pytest.mark.parametrize("skinned,rgba", [(True, (0., float("nan"), 1.)), (False, (1., 0.))])
def test_native_mesh_rejects_invalid_color(tmp_path, skinned, rgba):
    path = write_directional_triangle_glb(
        tmp_path / "bad-color.glb", skinned=skinned, colors=(rgba,) * 3,
    )
    document = NativeStaticMeshDocument(path)
    with pytest.raises(RuntimeError, match="COLOR_0"):
        document.build_mesh(0, str(uuid.uuid4()), convert_to_z_up=False)


def test_native_untextured_color_does_not_create_uv_or_tangents(tmp_path):
    colors = ((.75, .5, .25), (1., .25, .75), (.5, .25, .125))
    path = write_directional_triangle_glb(tmp_path / "solid.glb", uvs=None, colors=colors)
    mesh = _build_mesh(path)
    assert mesh.stride == 40
    assert mesh.mesh.layout.find("uv") is None
    assert mesh.mesh.layout.find("tangent") is None
    assert mesh.mesh.layout.find("color")["offset"] == 24
    vertices = _vertices(mesh)
    np.testing.assert_allclose(vertices[:, 6:9], colors)
    np.testing.assert_array_equal(vertices[:, 9], 1)


def test_native_material_with_missing_uv_rejected_even_with_textured_neighbour(tmp_path):
    path = write_directional_triangle_glb(
        tmp_path / "missing-uv.glb", normal_map=True, uvs=None,
        secondary_primitive_uvs=((0., 0.), (1., 0.), (0., 1.)),
    )
    _assert_direction_build_rejected_without_publication(path, "TEXCOORD_0", "textured PBR")


def _run_scene_script(tmp_path, script, *args, timeout, vulkan=False):
    import os
    import subprocess
    import sys

    try:
        result = subprocess.run(
            [sys.executable, "-I", Path(__file__).with_name(script), tmp_path, *args],
            capture_output=True, text=True, timeout=timeout, env={**os.environ, "XDG_CACHE_HOME": str(tmp_path)},
        )
    except subprocess.TimeoutExpired as exc:
        # TimeoutExpired carries bytes even in text mode.
        output = (exc.stdout or b"") + (exc.stderr or b"")
        pytest.fail(f"{exc}\n{output.decode(errors='replace')}", pytrace=False)
    if vulkan and result.returncode == 77:
        pytest.skip("Vulkan backend not compiled")
    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    for diagnostic in ("[ERROR]", "Validation Error:", "Texture not found"):
        assert diagnostic not in output, output


@pytest.mark.parametrize("scene_script,timeout", [
    # Cold Slang and lavapipe compilation for textured and untextured variants
    # can take over three minutes when the CI workers compete for CPU.
    ("static_color_scene.py", 300),
    ("double_sided_scene.py", 180),
])
def test_static_pbr_color_depth_and_shadow_in_sdk(tmp_path, scene_script, timeout):
    _run_scene_script(tmp_path, scene_script, timeout=timeout, vulkan=True)


def test_glb_material_slots_reopen_scene_and_prefab_in_fresh_processes(tmp_path):
    for mode in ("save", "scene", "package", "prefab"):
        _run_scene_script(tmp_path, "material_slot_persistence.py", mode, timeout=90)


def test_native_skinned_mesh_keeps_missing_tangent_generation_policy(tmp_path):
    path = write_directional_triangle_glb(tmp_path / "skinned-no-tangent.glb", skinned=True)
    mesh = _build_mesh(path)
    assert mesh.stride == 80
    vertices = _vertices(mesh)
    np.testing.assert_array_equal(vertices[:, 8:12], np.zeros((3, 4)))


# The C API suite covers zero, NaN and infinity for each direction on both layouts.
# Exercise Python diagnostics and failed publication at the last vertex of each attribute.
@pytest.mark.parametrize("skinned,field,semantic,bad_value", [
    (False, "positions", "POSITION", (np.nan, 0, 0)),
    (True, "normals", "NORMAL", (0, 0, 0)),
    (True, "uvs", "TEXCOORD_0", (0, np.inf)),
    (False, "tangents", "TANGENT", (np.inf, 0, 0, 1)),
    (True, "tangents", "TANGENT", (1, 0, 0, 0.5)),
])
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
    path = write_directional_triangle_glb(tmp_path / "invalid-authored.glb", skinned=skinned, **attributes)
    _assert_direction_build_rejected_without_publication(path, semantic, "vertex[2]")


@pytest.mark.parametrize("field,semantic,bad_shape", [
    ("normals", "NORMAL", (0, 0, 1, 1)),
    ("uvs", "TEXCOORD_0", (0, 0, 0)),
    ("tangents", "TANGENT", (1, 0, 0)),
])
def test_native_mesh_rejects_malformed_direction_accessors_with_context(tmp_path, field, semantic, bad_shape):
    path = write_directional_triangle_glb(tmp_path / "malformed-direction.glb", **{field: (bad_shape,) * 3})
    _assert_direction_build_rejected_without_publication(path, semantic, "accessor")


@pytest.mark.parametrize("semantic,location,settings", [
    pytest.param("NORMAL", "vertex", {
        "normals": None, "positions": [(0, 0, 0), (1, 0, 0), (2, 0, 0)],
    }, id="zero-normal"),
    pytest.param("NORMAL", "triangle", {
        "normals": None, "positions": [(0, 0, 0), (1e20, 0, 0), (0, 1e20, 0)],
    }, id="cross-overflow"),
    pytest.param("TANGENT", "triangle", {
        "positions": [(-3e38, 0, 0), (3e38, 0, 0), (0, 1, 0)],
    }, id="edge-overflow"),
    pytest.param("TANGENT", "triangle", {"uvs": [(0, 0), (3e38, 0), (0, 3e38)]}, id="uv-determinant-overflow"),
    pytest.param("TANGENT", "triangle", {"uvs": [(-3e38, 0), (3e38, 0), (-3e38, 1)]}, id="uv-edge-overflow"),
    pytest.param("TANGENT", "triangle", {
        "positions": [(0, 0, 0), (3e38, 0, 0), (0, 1, 0)], "indices": [0, 1, 2] * 2,
    }, id="accumulation-overflow"),
    pytest.param("TANGENT", "vertex", {
        "positions": [(0, 0, 0), (3e38, 3e38, 0), (0, 0, 1)], "normals": [(1, 1, 1)] * 3,
    }, id="projection-overflow"),
    pytest.param("TANGENT", "vertex", {"normals": [(1, 0, 0)] * 3, "normal_map": True}, id="parallel-tangent"),
    pytest.param("TANGENT", "vertex", {"normals": [(0, 1, 0)] * 3, "normal_map": True}, id="degenerate-handedness"),
    pytest.param("TANGENT", "vertex", {"uvs": [(0, 0)] * 3, "normal_map": True}, id="unsupported-uv"),
])
def test_native_static_mesh_rejects_invalid_generated_directions_transactionally(
    tmp_path, semantic, location, settings
):
    path = write_directional_triangle_glb(tmp_path / "invalid-generated.glb", **settings)
    _assert_direction_build_rejected_without_publication(path, f"generated {semantic}", f"{location}[")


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
    path = write_indexed_triangle_glb(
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
    path = write_directional_triangle_glb(directory / "Ship.glb", image_uri=uri)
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
    path = write_directional_triangle_glb(tmp_path / "Ship.glb", image_uri="Paint.jpg")
    document = NativeStaticMeshDocument(path)
    with pytest.raises(RuntimeError, match=r"Ship.glb.*image\[0\].*Paint.jpg"):
        document.image_payload(0)
    (tmp_path / "Paint.jpg").write_bytes(b"encoded image")
    assert document.image_payload(0) == b"encoded image"


@pytest.mark.parametrize("uri", ["https://example.org/a.png", "file:///a.png", "/a.png", "C:/a.png", "a%00.png"])
def test_native_image_rejects_non_local_or_invalid_uris(tmp_path, uri):
    document = NativeStaticMeshDocument(write_directional_triangle_glb(tmp_path / "Ship.glb", image_uri=uri))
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


@pytest.mark.parametrize("extension", ["VENDOR_not_supported", "KHR_texture_basisu"])
def test_native_document_rejects_unsupported_required_extension(tmp_path, extension):
    path = write_glb(tmp_path / "required.glb", {
        "asset": {"version": "2.0"},
        "extensionsUsed": [extension],
        "extensionsRequired": [extension],
    }, b"")
    with pytest.raises(RuntimeError, match=extension):
        NativeStaticMeshDocument(path)


def test_native_document_ignores_optional_basisu_and_uses_core_fallback(tmp_path):
    buf = GlbBuffer()
    fallback = b"PNG-fallback"
    path = buf.write(tmp_path / "optional-basisu.glb", {
        "extensionsUsed": ["KHR_texture_basisu"],
        "images": [
            {"name": "Fallback", "mimeType": "image/png", "bufferView": buf.view(fallback)},
            {"name": "BasisU", "mimeType": "image/ktx2", "bufferView": buf.view(b"KTX2-unsupported")},
        ],
        "textures": [{"source": 0, "extensions": {"KHR_texture_basisu": {"source": 1}}}],
    })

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
    for time in (0.5, 0.99999):
        assert tuple(clip.sample_track(0, time)) == pytest.approx([1, -3, 2])
    assert tuple(clip.sample_track(0, 1.0)) == pytest.approx([7, -9, 8])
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
    return write_glb(path, {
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


@pytest.fixture
def manager():
    from termin_assets import set_resource_manager_factory

    resources = DefaultResourceManager()
    set_resource_manager_factory(lambda: resources)
    try:
        yield resources
    finally:
        set_resource_manager_factory(None)
        resources.clear_runtime_state()


def test_glb_asset_default_cgltf_backend_publishes_children_and_node_targets(tmp_path, manager):
    path = _write_production_native_glb(tmp_path / "production-native.glb")
    asset = GLBAsset(name="production-native", source_path=path)
    asset.set_resource_manager(manager)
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
def test_mesh_provider_prepares_only_the_requested_glb_child(tmp_path, backend, monkeypatch, manager):
    from concurrent.futures import ThreadPoolExecutor
    from threading import Event
    from termin.mesh import MeshLoadRequest, MeshLoadStatus

    buf = GlbBuffer()
    positions = buf.add([(0, 0, 0), (1, 0, 0), (0, 1, 0)])
    buf.accessors[positions].update(min=[0, 0, 0], max=[1, 1, 0])
    keys = {name: str(uuid.uuid4()) for name in ("Shell", "Light")}
    path = buf.write(tmp_path / "tower.glb", {
        "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": positions}}]} for name in keys],
        "nodes": [{"mesh": 0}, {"mesh": 1}],
        "scenes": [{"nodes": [0, 1]}], "scene": 0,
    })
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
def test_scene_rig_preparation_preserves_records_and_matches_full_import(tmp_path, backend, manager):
    from concurrent.futures import ThreadPoolExecutor
    from types import SimpleNamespace

    from termin.glb_adapters.scene_rigs import plan_scene_rigs
    from termin_assets import set_resource_manager_factory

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
    write_indexed_triangle_glb(path, 5123)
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


def test_glb_asset_default_cgltf_failure_never_falls_back_to_python(tmp_path, monkeypatch):
    from unittest.mock import Mock
    import termin.glb.loader as legacy_loader

    path = tmp_path / "malformed.glb"
    path.write_bytes(b"not a GLB")
    legacy = Mock(side_effect=AssertionError("legacy GLB loader must not be called"))
    monkeypatch.setattr(legacy_loader, "load_glb_file_from_buffer", legacy)
    monkeypatch.setattr(legacy_loader, "load_glb_file_normalized", legacy)

    assert not GLBAsset(name="malformed", source_path=path).ensure_loaded()
    legacy.assert_not_called()
