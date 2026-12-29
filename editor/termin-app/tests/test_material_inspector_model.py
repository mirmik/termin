import json
from unittest.mock import Mock, patch
from uuid import uuid4

import numpy as np
import pytest

from termin.default_assets.render.material_asset import MaterialAsset
from termin.default_assets.render.shader_plugin import ShaderImportPlugin
from termin.default_assets.render.texture_asset import TextureAsset
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.material_inspector_model import (
    MaterialInspectorController,
    MaterialTextureValue,
    material_vector,
)
from termin.editor_core.material_texture_sources import MaterialTextureSourceCatalog
from termin.geombase import LinearColor, SrgbColor, Vec4
from termin.materials import create_material_from_parsed, parse_shader_text
from termin.render import RenderTargetConfig, scene_render_mount


_STAGES = """@stage vertex
[shader("vertex")] float4 main(float3 pos : POSITION) : SV_Position { return float4(pos, 1); }
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 {
    return material.enabled && material.visible
        ? albedo.Sample(float2(0,0)) * material.roughness : float4(material.count, 0, 0, 1);
}
@endstage
@endphase
"""
_SHADER = f"""@program Probe
@language slang
@property Bool enabled = true
@property Bool visible = true
@property Float roughness = 0.25 range(0.0, 1.0)
@property Int count = 1
@property Vec3 direction = Vec3(1.0, 2.0, 3.0)
@property SrgbColor tint = SrgbColor(0.5, 0.25, 0.75, 0.75)
@property LinearColor radiance = LinearColor(0.0, 0.0, 0.0, 1.0)
@property Vec4 raw = Vec4(0.1, 0.2, 0.3, 0.4)
@property Texture2D albedo = "white" encoding(srgb)
@property Texture2D mask = "white"
@phase opaque
{_STAGES}
@phase transparent
{_STAGES}
"""


@pytest.fixture
def sample(tmp_path):
    shader = tmp_path / "Probe.shader"
    shader.write_text(_SHADER, encoding="utf-8")
    shader_uuid = str(uuid4())
    shader.with_suffix(".shader.meta").write_text(json.dumps({"uuid": shader_uuid}), encoding="utf-8")
    path = tmp_path / "Sample.material"
    path.write_text(json.dumps({
        "uuid": str(uuid4()), "shader": "Probe", "shader_uuid": shader_uuid,
        "uniforms": {"enabled": 0, "count": 1, "radiance": [4.0, 0.5, -2.0, 0.75]},
    }), encoding="utf-8")

    DefaultResourceManager._reset_for_testing()
    manager = DefaultResourceManager.instance()
    try:
        manager.register_file(ShaderImportPlugin().preload(str(shader)))
        asset = MaterialAsset.from_file(path)
        manager.register_material_asset("Sample", asset)
        yield manager, asset
    finally:
        DefaultResourceManager._reset_for_testing()


def test_inspector_applies_typed_edits_to_both_phases(sample):
    manager, asset = sample
    changed = Mock()
    controller = MaterialInspectorController(manager, changed=changed)
    material = asset.material
    snapshot = controller.set_target(material.serialize())
    assert snapshot.has_material and snapshot.uuid == material.uuid
    assert controller.material._same_record(material)
    assert snapshot.name == "Sample" and snapshot.phase_count == 2
    assert snapshot.shader_choices == ("Probe",)
    properties = {p.name: p for p in snapshot.properties}
    roughness = properties["roughness"]
    assert (roughness.minimum, roughness.maximum) == (0.0, 1.0)
    assert isinstance(properties["tint"].value, SrgbColor)
    assert tuple(properties["tint"].value) == pytest.approx((0.5, 0.25, 0.75, 0.75))

    controller.set_property("roughness", 0.75)
    controller.set_property("count", 4.9)
    controller.set_property("direction", (4.0, 5.0, 6.0))
    controller.set_property("tint", SrgbColor(0.1, 0.2, 0.3, 1.0))
    assert changed.call_count == 4
    for phase in material.phases:
        uniforms = phase.uniforms
        assert uniforms["roughness"] == pytest.approx(0.75)
        assert uniforms["count"] == 4
        assert tuple(uniforms["direction"]) == pytest.approx((4.0, 5.0, 6.0))
        assert isinstance(uniforms["tint"], SrgbColor)
        assert tuple(uniforms["tint"]) == pytest.approx((0.1, 0.2, 0.3, 1.0))


def test_renamed_material_saves_bool_by_uuid_and_reloads(sample):
    manager, asset = sample
    material = asset.material
    controller = MaterialInspectorController(manager)
    controller.set_target(material)
    assert material.uniforms["enabled"] is False
    assert material.uniforms["visible"] is True
    with (
        patch.object(manager, "find_material_name", side_effect=AssertionError("use UUID")),
        patch.object(asset, "save_to_file", wraps=asset.save_to_file) as save,
    ):
        controller.set_name(" Renamed ")
        assert material.name == "Renamed"
        save.assert_called_once_with(render_targets=())

    for value in (True, False):
        snapshot = controller.set_property("enabled", value)
        assert next(p.value for p in snapshot.properties if p.name == "enabled") is value
        assert material.uniforms["enabled"] is value
        saved = json.loads(asset.source_path.read_text(encoding="utf-8"))["uniforms"]
        assert saved["enabled"] is value
        assert type(saved["count"]) is int
        assert asset.reload()
        assert material.uniforms["enabled"] is value


def test_inspector_preserves_distinct_color_and_vector_kinds(sample):
    manager, asset = sample
    controller = MaterialInspectorController(manager)
    snapshot = controller.set_target(asset.material)
    values = {prop.name: prop.value for prop in snapshot.properties}
    assert isinstance(values["radiance"], LinearColor)
    assert tuple(values["radiance"]) == pytest.approx((4.0, 0.5, -2.0, 0.75))
    assert isinstance(values["raw"], Vec4)
    color = SrgbColor(1.0, 0.0, 0.0, 1.0)
    for name, kind in (("radiance", "LinearColor"), ("raw", "Vec4")):
        with pytest.raises(ValueError, match=f"expects {kind}"):
            controller.set_property(name, color)

    # A material retained across a shader schema change can hold the old color type.
    old_program = parse_shader_text(_SHADER.replace("LinearColor", "SrgbColor"))
    old = create_material_from_parsed(old_program, uniforms={"radiance": color})
    with pytest.raises(ValueError, match="expects LinearColor"):
        controller.set_target(old)


def test_file_texture_edits_with_and_without_an_encoding_contract(sample):
    manager, asset = sample
    brick = TextureAsset.from_data(np.ones((1, 1, 4), dtype=np.uint8), name="brick", encoding="srgb")
    manager.register_texture_asset("brick", brick)
    controller = MaterialInspectorController(manager)
    controller.set_target(asset.material)
    for name, encoding in (("albedo", "srgb"), ("mask", "")):
        snapshot = controller.set_texture(name, "file", brick.uuid)
        texture = next(p.texture for p in snapshot.properties if p.name == name)
        assert texture == MaterialTextureValue("file", brick.uuid, "white", encoding)
        assert asset.material.textures[name]._same_record(brick.texture_data)
    saved = json.loads(asset.source_path.read_text(encoding="utf-8"))
    assert saved["textures"] == {"albedo": brick.uuid, "mask": brick.uuid}


def test_inspector_keeps_render_target_reference_after_target_removal(scene, sample):
    manager, asset = sample
    mount = scene_render_mount(scene)
    config = RenderTargetConfig()
    config.name = "Panel"
    mount.add_render_target_config(config)
    sources = MaterialTextureSourceCatalog(manager, scene_getter=lambda: scene)
    controller = MaterialInspectorController(manager, texture_sources=sources)
    controller.set_target(asset.material)

    for channel in ("color", "depth"):
        tag = f"rt_{channel}"
        snapshot = controller.set_texture("albedo", tag, "Panel")
        texture = next(p.texture for p in snapshot.properties if p.name == "albedo")
        assert texture == MaterialTextureValue(tag, "Panel", "white", "srgb")
        assert asset.material.textures["albedo"].is_builtin
        saved = json.loads(asset.source_path.read_text(encoding="utf-8"))
        assert saved["texture_refs"]["albedo"] == {
            "kind": "render_target", "target": "Panel", "channel": channel,
        }
    mount.clear_render_target_configs()
    with pytest.raises(ValueError, match="unknown render target"):
        controller.set_texture("albedo", "rt_color", "Panel")
    assert asset.material.texture_sources["albedo"]["channel"] == "depth"


def test_material_vector_padding_and_validation():
    assert material_vector(None, 3) == (0.0, 0.0, 0.0)
    assert material_vector((0.25, 0.5, 0.75), 4, color=True) == (0.25, 0.5, 0.75, 1.0)
    with pytest.raises(ValueError, match="not iterable"):
        material_vector(object(), 3)
