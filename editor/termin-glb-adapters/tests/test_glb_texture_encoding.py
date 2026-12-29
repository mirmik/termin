import json
from unittest.mock import Mock

import numpy as np
import pytest

from termin.glb_adapters.instantiator import (
    _build_texture_lookup,
    _configure_import_material,
    _plan_texture_imports,
    _stable_glb_texture_uuid,
)
from termin.glb.loader import GLBMaterialData, GLBSceneData, GLBTcTexture
from termin.default_assets.render.material_asset import _parse_material_content
from termin.default_assets.render.shader_asset import ShaderAsset
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.image import encode_png_rgba8
from termin.stdlib import stdlib_root
from termin.graphics import TextureAddress, TextureEncoding, TextureFilter


_PNG_1X1 = encode_png_rgba8(np.array([[[255, 64, 32, 255]]], dtype=np.uint8))


def _texture(index=0, **options):
    return GLBTcTexture(index, "SharedImage", _PNG_1X1, "image/png", image_index=0, **options)


def _scene(*materials, textures=None):
    scene = GLBSceneData()
    scene.textures = [_texture()] if textures is None else textures
    scene.materials = list(materials)
    return scene


@pytest.mark.parametrize("usage, encoding", [
    ({"base_color_texture": 0}, "srgb"),
    ({"normal_texture": 0}, "linear"),
    ({"extension_texture_usages": [(0, "linear")]}, "linear"),
], ids=["base-color", "normal", "extension"])
def test_single_usage_needs_no_encoding_variant(usage, encoding):
    plan, = _plan_texture_imports(_scene(GLBMaterialData("Single", **usage)))

    assert plan.encoding == encoding
    assert plan.texture_indices == (0,)
    assert not plan.collision


def test_extension_texture_usage_rejects_unknown_encoding():
    with pytest.raises(ValueError, match="unsupported encoding contract"):
        GLBMaterialData("UnknownExtension", extension_texture_usages=[(0, "by-filename")])


def test_shared_image_groups_indices_by_encoding_regardless_of_material_order():
    scene = _scene(
        GLBMaterialData("Color", base_color_texture=0),
        GLBMaterialData("Data", occlusion_texture=1),
        GLBMaterialData("Collision", normal_texture=0),
        textures=[_texture(0), _texture(1)],
    )

    plan = _plan_texture_imports(scene)
    assert [(item.encoding, item.texture_indices, item.collision) for item in plan] == [
        ("linear", (0, 1), True),
        ("srgb", (0,), True),
    ]
    scene.materials.reverse()
    assert _plan_texture_imports(scene) == plan


def test_wrap_alone_distinguishes_samplers_without_an_encoding_collision():
    scene = _scene(
        GLBMaterialData("Base", base_color_texture=0, emissive_texture=1),
        textures=[_texture(0), _texture(1, sampler={"wrapS": 33071})],
    )
    first, second = _plan_texture_imports(scene)
    assert first.resource_key != second.resource_key
    assert {first.texture_indices, second.texture_indices} == {(0,), (1,)}
    assert all(item.encoding == "srgb" and not item.collision for item in (first, second))


def test_embedded_image_reuses_one_asset_without_scanning_project_names(monkeypatch):
    rm = DefaultResourceManager()
    scene = _scene(
        GLBMaterialData("Base", base_color_texture=0),
        GLBMaterialData("Emission", emissive_texture=1),
        textures=[_texture(0), _texture(1)],
    )
    scan = Mock(return_value=[])
    monkeypatch.setattr(rm, "list_runtime_asset_names", scan)

    lookup = _build_texture_lookup(rm, scene)

    scan.assert_not_called()
    asset, = rm.iter_runtime_assets("texture")
    assert asset.name == "SharedImage"
    assert asset.uuid == _stable_glb_texture_uuid(scene.textures[0])
    assert lookup[(0, "srgb")].uuid == lookup[(1, "srgb")].uuid == asset.uuid
    assert lookup[(0, "srgb")].is_valid


def test_collision_lookup_reuses_two_native_encodings():
    rm = DefaultResourceManager()
    scene = _scene(GLBMaterialData("Conflicting", base_color_texture=0, normal_texture=0))

    first = _build_texture_lookup(rm, scene)
    second = _build_texture_lookup(rm, scene)

    assert set(rm.list_runtime_asset_names("texture")) == {"SharedImage_linear", "SharedImage_srgb"}
    assert len(rm.iter_runtime_assets("texture")) == 2
    assert set(first) == {(0, "srgb"), (0, "linear")}
    assert first[(0, "srgb")].uuid != first[(0, "linear")].uuid
    for encoding, native in [("srgb", TextureEncoding.SRGB), ("linear", TextureEncoding.LINEAR)]:
        texture = first[(0, encoding)]
        assert texture.uuid == _stable_glb_texture_uuid(scene.textures[0], encoding)
        assert texture.encoding == native
        assert second[(0, encoding)]._same_record(texture)


@pytest.fixture
def pbr_manager():
    from termin.materials import SurfaceContractRegistry

    assert SurfaceContractRegistry.register_builtins()
    DefaultResourceManager._reset_for_testing()
    try:
        yield DefaultResourceManager.instance()
    finally:
        DefaultResourceManager._reset_for_testing()


def test_collision_lookup_binds_each_pbr_slot_in_one_material_revision(pbr_manager):
    shader_path = stdlib_root() / "shaders" / "CookTorrancePBR.shader"
    shader = ShaderAsset.from_file(shader_path, name="CookTorrancePBR")
    assert shader.program is not None
    pbr_manager.register_shader_asset("CookTorrancePBR", shader, source_path=str(shader_path))
    path = stdlib_root() / "materials" / "CookTorrancePBR.material"
    material, _ = _parse_material_content(
        path.read_text(encoding="utf-8"), name="CookTorrancePBR", source_path=str(path),
    )
    source = GLBMaterialData(
        "Conflicting", base_color_texture=0, emissive_texture=0,
        metallic_roughness_texture=0, normal_texture=0, occlusion_texture=0,
    )
    lookup = _build_texture_lookup(pbr_manager, _scene(source))
    previous = material.read()

    _configure_import_material(material, source, lookup)

    assert material.version == previous.version + 1
    assert previous.textures["u_albedo_texture"].uuid != material.textures["u_albedo_texture"].uuid
    for slot in ("u_albedo_texture", "u_emissive_texture"):
        assert material.textures[slot].uuid == lookup[(0, "srgb")].uuid, slot
        assert material.textures[slot].encoding == TextureEncoding.SRGB, slot
    for slot in ("u_metallic_roughness_texture", "u_normal_texture", "u_occlusion_texture"):
        assert material.textures[slot].uuid == lookup[(0, "linear")].uuid, slot
        assert material.textures[slot].encoding == TextureEncoding.LINEAR, slot


def test_material_configuration_rejects_unsupported_texcoord_set():
    material = Mock(version=1)
    source = GLBMaterialData("SecondUVSet", base_color_texture=0, base_color_texcoord=1)

    with pytest.raises(ValueError, match="TEXCOORD_1"):
        _configure_import_material(material, source, {(0, "srgb"): object()})
    material.set_params.assert_not_called()


def test_glb_rebuild_republishes_all_sampler_axes_in_one_revision():
    scene = _scene(GLBMaterialData("Base", base_color_texture=0))
    rm = DefaultResourceManager()
    first = _build_texture_lookup(rm, scene)[(0, "srgb")]
    assert first.set_wraps(*(TextureAddress.CLAMP_TO_EDGE,) * 3)
    held = first.pinned()

    rebuilt = _build_texture_lookup(rm, scene)[(0, "srgb")]
    assert rebuilt._same_record(first)
    assert rebuilt.revision == held.revision + 1
    assert (rebuilt.address_u, rebuilt.address_v, rebuilt.address_w) == (TextureAddress.REPEAT,) * 3
    assert held.clamp


@pytest.mark.parametrize("external", [False, True], ids=["embedded", "external"])
def test_shared_image_uses_distinct_native_samplers(tmp_path, external):
    source_path = tmp_path / "shared.png" if external else None
    if source_path is not None:
        source_path.write_bytes(_PNG_1X1)
    scene = _scene(
        GLBMaterialData("Base", base_color_texture=0, emissive_texture=1),
        textures=[
            _texture(0, source_path=source_path),
            _texture(1, source_path=source_path, sampler={
                "minFilter": 9985, "magFilter": 9728, "wrapS": 33648, "wrapT": 33071,
            }),
        ],
    )
    rm = DefaultResourceManager()

    lookup = _build_texture_lookup(rm, scene)
    ordinary, custom = lookup[(0, "srgb")], lookup[(1, "srgb")]

    assert ordinary.uuid != custom.uuid
    assert (ordinary.min_filter, ordinary.mag_filter) == (TextureFilter.LINEAR, TextureFilter.LINEAR)
    assert not ordinary.mipmap
    assert (ordinary.address_u, ordinary.address_v) == (TextureAddress.REPEAT, TextureAddress.REPEAT)
    assert (custom.min_filter, custom.mag_filter, custom.mip_filter) == (
        TextureFilter.LINEAR, TextureFilter.NEAREST, TextureFilter.NEAREST,
    )
    assert custom.mipmap
    assert (custom.address_u, custom.address_v) == (
        TextureAddress.MIRRORED_REPEAT, TextureAddress.CLAMP_TO_EDGE,
    )


def test_external_encoding_mismatch_keeps_project_metadata_intact(tmp_path):
    source_path = tmp_path / "normal.png"
    source_path.write_bytes(_PNG_1X1)
    metadata_path = tmp_path / "normal.png.meta"
    metadata = {"uuid": "project-srgb", "encoding": "srgb", "wrap": "repeat"}
    metadata_path.write_text(json.dumps(metadata), encoding="utf-8")
    texture = _texture(source_path=source_path)
    scene = _scene(GLBMaterialData("Normal", normal_texture=0), textures=[texture])
    rm = DefaultResourceManager()

    lookup = _build_texture_lookup(rm, scene)

    assert lookup[(0, "linear")].encoding == TextureEncoding.LINEAR
    assert lookup[(0, "linear")].uuid != metadata["uuid"]
    assert lookup[(0, "linear")].uuid == _stable_glb_texture_uuid(texture)
    assert len(rm.iter_runtime_assets("texture")) == 1
    assert json.loads(metadata_path.read_text(encoding="utf-8")) == metadata


def test_gltf_linear_factors_use_typed_srgb_material_uniforms():
    from termin.geombase import SrgbColor, srgb_to_linear

    material = Mock(version=1)
    base = np.array([0.18, 0.5, 0.8, 0.7], dtype=np.float32)
    emission = np.array([0.03, 0.2, 0.6], dtype=np.float32)
    source = GLBMaterialData("Colored", base_color=base, emissive_factor=emission)

    _configure_import_material(material, source, {})

    material.set_params.assert_called_once()
    call = material.set_params.call_args
    assert call.kwargs["expected_version"] == material.version
    assert call.kwargs["cull"] is None
    color = call.args[0]["u_color"]
    glow = call.args[0]["u_emission_color"]
    assert isinstance(color, SrgbColor)
    assert isinstance(glow, SrgbColor)
    assert color.r == pytest.approx(0.461356, abs=1e-5)
    assert srgb_to_linear(color).tolist() == pytest.approx(base.tolist(), abs=1e-6)
    assert srgb_to_linear(glow).tolist() == pytest.approx([*emission.tolist(), 1.0], abs=1e-6)
