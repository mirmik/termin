from collections import Counter
import os
from pathlib import Path
import shutil
import struct

import numpy as np
import pytest

from termin.geombase import Mat44, Quat, Vec3
from termin.glb import (
    GLBSceneData,
    NativeGLBSceneData,
    NativeStaticMeshDocument,
)
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.glb_adapters.asset import GLBAsset
from termin.glb_adapters.instantiator import _plan_texture_imports
from termin.image import decode_rgba8


_GEOMETRY_ONLY = Path(
    os.environ.get(
        "TERMIN_GLB_GEOMETRY_REFERENCE",
        "/home/mirmik/project/Hunyuan3D-Omni-test/"
        "pixal3d_shape_stages_experiment/front_seed42_1536/shape_1536.glb",
    )
)
_TEXTURED = Path(
    os.environ.get(
        "TERMIN_GLB_TEXTURED_REFERENCE",
        "/home/mirmik/project/Hunyuan3D-Omni-test/"
        "pixal3d_full_1536_experiment/character_full_1536.glb",
    )
)
_ARTHUR = Path(
    os.environ.get(
        "TERMIN_GLB_ARTHUR_REFERENCE",
        "/home/mirmik/project/chronosquad-termin/Models/Arthur/ArthurDecimated.glb",
    )
)
_FNV_OFFSET = 14695981039346656037
_FNV_PRIME = 1099511628211
_MISSING_INDEX = 0xFFFFFFFFFFFFFFFF


def _fnv1a(data: bytes, value: int = _FNV_OFFSET) -> int:
    for byte in data:
        value ^= byte
        value = value * _FNV_PRIME & 0xFFFFFFFFFFFFFFFF
    return value


def _texture_index(view) -> int:
    return _MISSING_INDEX if view is None else view.texture_index


def _require_reference(path: Path) -> None:
    if not path.is_file():
        pytest.skip(f"local GLB reference fixture is unavailable: {path}")


def _vertices_with_unit_normals(mesh, count: int, stride: int):
    assert mesh.stride == stride
    vertices = np.asarray(mesh.mesh.get_vertices_buffer()).reshape(count, stride // 4)
    normals = vertices[:, 3:6].astype(np.float64)
    np.testing.assert_allclose(np.linalg.norm(normals, axis=1), 1.0, rtol=0, atol=2e-7)
    return vertices


def test_native_geometry_only_pixal3d_reference():
    _require_reference(_GEOMETRY_ONLY)
    document = NativeStaticMeshDocument(_GEOMETRY_ONLY)
    info, = document.meshes
    assert (info.vertex_count, info.index_count) == (2_823_922, 17_280_924)

    mesh, diagnostics = document.build_mesh_with_diagnostics(
        0, "reference-pixal3d-geometry-only", convert_to_z_up=False,
    )
    assert mesh.stride == 12
    assert diagnostics.payload_bytes == 103_010_760
    assert diagnostics.payload_hash == 5_462_061_671_071_880_564


def test_native_textured_pixal3d_geometry_reference():
    _require_reference(_TEXTURED)
    document = NativeStaticMeshDocument(_TEXTURED)
    info, = document.meshes
    material, = document.materials
    assert (info.vertex_count, info.index_count) == (753_518, 2_901_741)
    assert material.normal_texture is None

    mesh, diagnostics = document.build_mesh_with_diagnostics(
        0, "reference-pixal3d-textured-0", name=info.name, convert_to_z_up=False,
    )
    vertices = _vertices_with_unit_normals(mesh, info.vertex_count, 48)
    # 26,712 vertices have no usable UV triangle. Without a normal map the
    # importer clears the optional tangent frame for the entire primitive.
    assert np.count_nonzero(vertices[:, 8:12]) == 0
    assert diagnostics.payload_bytes == 47_775_828
    geometry_hash = diagnostics.payload_hash ^ (_FNV_OFFSET * _FNV_PRIME & 0xFFFFFFFFFFFFFFFF)
    assert geometry_hash == 11_627_345_589_794_649_961

    image_hash = _FNV_OFFSET
    image_bytes = 0
    for image_info in document.images:
        payload = document.image_payload(image_info.index)
        image_hash = _fnv1a(payload, image_hash)
        image_bytes += len(payload)
    assert image_bytes == 3_604_320
    assert image_hash == 6_822_446_291_040_907_706

    # Keep the reference field order and widths, independent of Python's object layout.
    material_bytes = struct.pack(
        "<6f5Q3f3I6f",
        *material.base_color_factor, material.metallic_factor, material.roughness_factor,
        _texture_index(material.base_color_texture),
        _texture_index(material.metallic_roughness_texture),
        _texture_index(material.normal_texture),
        _texture_index(material.occlusion_texture),
        _texture_index(material.emissive_texture),
        *material.emissive_factor,
        material.alpha_mode, int(material.double_sided), int(material.unlit),
        material.alpha_cutoff, material.ior, material.specular_factor, *material.specular_color_factor,
    )
    assert _fnv1a(material_bytes) == 765_218_557_742_926_444
    texture_hash = _FNV_OFFSET
    for texture in document.textures:
        sampler = _MISSING_INDEX if texture.sampler_index is None else texture.sampler_index
        texture_hash = _fnv1a(struct.pack("<2Q", texture.image_index, sampler), texture_hash)
    assert texture_hash == 3_171_725_606_409_677_908

    materials, textures = document.build_material_texture_data()
    scene = GLBSceneData()
    scene.materials = list(materials)
    scene.textures = list(textures)
    imports = _plan_texture_imports(scene)
    assert [(item.encoding, item.texture_indices) for item in imports] == [
        ("srgb", (0,)),
        ("linear", (1,)),
    ]
    assert [texture.mime_type for texture in textures] == ["image/webp", "image/webp"]
    for texture in textures:
        decoded = decode_rgba8(texture.data, texture.name)
        assert (decoded.width, decoded.height, decoded.channels) == (4096, 4096, 4), texture.name


def test_native_arthur_skinned_geometry_and_bulk_rig_reference():
    _require_reference(_ARTHUR)
    document = NativeStaticMeshDocument(_ARTHUR)

    assert len(document.meshes) == 20
    assert all(mesh.skinned for mesh in document.meshes)
    assert sum(mesh.vertex_count for mesh in document.meshes) == 118_693
    assert sum(mesh.index_count for mesh in document.meshes) == 573_963

    geometry_hash = _FNV_OFFSET
    payload_bytes = 0
    for mesh_index, mesh_info in enumerate(document.meshes):
        mesh, diagnostics = document.build_mesh_with_diagnostics(
            mesh_index, f"reference-arthur-{mesh_index}", name=mesh_info.name, convert_to_z_up=False,
        )
        _vertices_with_unit_normals(mesh, mesh_info.vertex_count, 80)
        payload_bytes += diagnostics.payload_bytes
        geometry_hash = diagnostics.payload_hash ^ (geometry_hash * _FNV_PRIME & 0xFFFFFFFFFFFFFFFF)

    assert payload_bytes == 11_791_292
    # Verified against the real Arthur source after checked normal normalization.
    assert geometry_hash == 1_968_936_344_556_097_057

    rig = document.rig_data()
    assert len(rig["nodes"]) == 101
    assert [index for index, node in enumerate(rig["nodes"]) if node["default_scene_root"]] == [100]
    assert len(rig["skins"]) == 1
    assert len(rig["skins"][0]["joints"]) == 80
    assert rig["skins"][0]["skeleton_node_index"] is None
    assert len(rig["animations"]) == 53
    assert rig["sampler_count"] == 12_702
    assert rig["channel_count"] == 12_702
    assert rig["rig_hash"] == 11_954_369_855_452_468_884
    _check_arthur_tracks(document, rig)
    _check_arthur_skeleton(document)


def _check_arthur_tracks(document, rig):
    samplers = [s for animation in rig["animations"] for s in animation["samplers"]]
    assert Counter(s["interpolation"] for s in samplers) == {0: 8_910, 1: 3_792}
    assert sum(s["time_count"] for s in samplers) == 162_247
    assert sum(s["value_count"] for s in samplers) == 628_924

    values = np.frombuffer(rig["values"], dtype=np.float32)
    path_counts = Counter()
    nonuniform_scales = 0
    for index, animation in enumerate(rig["animations"]):
        clip = document.build_animation_clip(index, f"reference-arthur-animation-{index}", convert_to_z_up=False)
        channels = animation["channels"]
        assert clip.track_count == len(channels)
        for track_index, (channel, track) in enumerate(zip(channels, clip.tracks, strict=True)):
            sampler = animation["samplers"][channel["sampler_index"]]
            assert track["interpolation"] == ("linear", "step")[sampler["interpolation"]], (index, track_index)
            path = channel["target_path"]
            path_counts[path] += 1
            if path != 3:  # cgltf_animation_path_type_scale
                continue
            start = sampler["value_first"]
            scales = values[start : start + sampler["value_count"]].reshape(-1, 3)
            keys = np.flatnonzero(np.any(np.abs(scales - scales[:, :1]) > 1e-6, axis=1))
            if keys.size:
                key = int(keys[0])
                assert tuple(clip.sample_track(track_index, track["times"][key])) == pytest.approx(scales[key])
                nonuniform_scales += keys.size

    assert path_counts == {1: 4_234, 2: 4_234, 3: 4_234}
    assert nonuniform_scales == 683


def _check_arthur_skeleton(document):
    raw = document.prepared_rig_data(convert_to_z_up=False)
    converted = document.prepared_rig_data(convert_to_z_up=True)
    conversion = np.array([[1, 0, 0, 0], [0, 0, -1, 0], [0, 1, 0, 0], [0, 0, 0, 1]], dtype=np.float64)
    assert converted["root_nodes"] == (100,)
    inverse_bind = converted["skins"][0]["inverse_bind_matrices"]
    assert np.allclose(inverse_bind, conversion @ raw["skins"][0]["inverse_bind_matrices"] @ conversion.T)

    skeleton = document.build_skeleton(0, "reference-arthur-skeleton", convert_to_z_up=True)
    bones = skeleton.bones
    assert skeleton.bone_count == len(bones) == 80
    assert skeleton.root_count >= 1
    joints = converted["skins"][0]["joints"]
    joint_to_bone = {node_index: index for index, node_index in enumerate(joints)}
    for bone, node_index in zip(bones, joints, strict=True):
        node = converted["nodes"][node_index]
        ancestor = node["parent_index"]
        while ancestor is not None and ancestor not in joint_to_bone:
            ancestor = converted["nodes"][ancestor]["parent_index"]
        assert bone["parent_index"] == joint_to_bone.get(ancestor, -1)
        assert isinstance(bone["inverse_bind_matrix"], Mat44)
        assert isinstance(bone["bind_translation"], Vec3)
        assert isinstance(bone["bind_rotation"], Quat)
        assert isinstance(bone["bind_scale"], Vec3)
        assert tuple(bone["bind_scale"]) == pytest.approx(node["scale"])

    blender = document.prepared_rig_data(convert_to_z_up=True, blender_z_up_fix=True)
    assert np.allclose(blender["skins"][0]["inverse_bind_matrices"], inverse_bind)
    joint = joints[0]
    rotation = conversion[:3, :3]
    assert blender["nodes"][joint]["translation"] == pytest.approx(rotation @ converted["nodes"][joint]["translation"])

    # Arthur's first animation has translation, rotation and scale on the root joint.
    def root_tracks(fix):
        clip = document.build_animation_clip(
            0, f"reference-arthur-root-joint-{fix}", convert_to_z_up=True, blender_z_up_fix=fix,
        )
        return {
            track["path"]: np.asarray(track["values"]).reshape(-1, track["components"])
            for track in clip.tracks if track["target_node_index"] == joint
        }

    ordinary, fixed = root_tracks(False), root_tracks(True)
    assert fixed["translation"] == pytest.approx(ordinary["translation"] @ rotation.T)
    assert fixed["scale"] == pytest.approx(ordinary["scale"] @ np.abs(rotation.T))
    x, y, z, w = ordinary["rotation"].T
    # Left multiplication by a quarter turn about X.
    assert fixed["rotation"] == pytest.approx(np.column_stack((x + w, y - z, z + y, w - x)) / np.sqrt(2))


def test_glb_asset_cgltf_backend_publishes_arthur_child_resources(tmp_path):
    _require_reference(_ARTHUR)
    source = tmp_path / "ArthurDecimated.glb"
    shutil.copyfile(_ARTHUR, source)
    DefaultResourceManager._reset_for_testing()
    asset = GLBAsset(name="ArthurNative", source_path=source)
    asset.set_resource_manager(DefaultResourceManager.instance())
    asset.parse_spec({"uuid": "reference-arthur-production-native", "convert_to_z_up": False})

    assert asset.ensure_loaded()
    assert isinstance(asset.scene_data, NativeGLBSceneData)
    meshes = asset.get_mesh_assets()
    assert len(meshes) == 20
    assert all(child.data.is_valid for child in meshes.values())
    skeletons = asset.get_skeleton_assets()
    assert list(skeletons) == ["skeleton"]
    assert skeletons["skeleton"].skeleton_data.bone_count == 80
    animations = asset.get_animation_assets()
    assert len(animations) == 53
    assert sum(child.clip.track_count for child in animations.values()) == 12_702
