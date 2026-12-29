from types import SimpleNamespace
from unittest.mock import Mock

import numpy as np
import pytest

from termin.default_assets.render.texture_asset import TextureAsset
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.inspector_fields_model import InspectorFieldsController
from termin.editor_core.inspector_resources import InspectorResourceCatalog
from termin.editor_core.material_inspector_model import MaterialInspectorController
from termin.editor_native.inspector_fields import build_native_inspector_fields
from termin.editor_native.material_inspector import (
    NativeMaterialInspector,
    build_native_material_inspector,
)
from termin.geombase import LinearColor, SrgbColor, Vec4
from termin.gui_native import Rect
from termin.inspect import InspectField
from termin.materials import create_material_from_parsed, parse_shader_text


_SHADER = """@program Lit
@language slang
@property Float roughness = 0.5
@property SrgbColor tint = SrgbColor(1.0, 0.5, 0.25, 1.0)
@property LinearColor radiance = LinearColor(4.0, 2.0, -1.0, 0.75)
@property Vec4 numeric = Vec4(0.25, 0.5, 0.75, 1.0)
@property Texture2D albedo = "white" encoding(srgb)
@phase opaque
@stage vertex
[shader("vertex")] float4 main(float3 position : POSITION) : SV_Position { return float4(position, 1.0); }
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 { return albedo.Sample(float2(0,0)) * material.roughness; }
@endstage
@endphase
"""
_PIXELS = np.array([[[32, 64, 128, 255]]], dtype=np.uint8)


@pytest.fixture
def resources():
    manager = DefaultResourceManager()
    try:
        program = parse_shader_text(_SHADER)
        manager.register_shader("Lit", program)
        asset = TextureAsset.from_data(_PIXELS, encoding="srgb", name="brick")
        manager.register_texture_asset("brick", asset)
        material = create_material_from_parsed(
            program, name="Inline", textures={"albedo": asset.texture_data}, uniforms={"roughness": 0.25},
        )
        yield manager, material
    finally:
        manager.clear_runtime_state()


@pytest.fixture
def inspector(resources, text_document):
    manager, _ = resources
    panel = build_native_material_inspector(
        text_document, MaterialInspectorController(manager),
        request_render=lambda: None,
        resource_catalog=InspectorResourceCatalog(manager),
    )
    yield panel
    panel.close()
    assert text_document.destroy_widget_recursive(panel.root.handle)


def test_native_material_inspector_projects_and_edits_shared_snapshot(resources, inspector, click_widget):
    _, material = resources
    inspector.set_target(material)
    controls = inspector.controls
    assert controls["name"].text == "Inline"
    assert controls["shader"].selected_text == "Lit"
    assert controls["roughness"].value == pytest.approx(0.25)
    controls["roughness"].value = 0.75
    assert material.uniforms["roughness"] == pytest.approx(0.75)

    inspector.show_color_dialog = Mock()
    inspector.root.layout(Rect(0, 0, 360, inspector.root.preferred_size.height))
    click_widget(controls["tint"].widget)
    inspector.show_color_dialog.assert_called_once()
    initial, apply = inspector.show_color_dialog.call_args.args
    assert initial == pytest.approx((1.0, 0.5, 0.25, 1.0))
    apply((0.5, 0.25, 0.125, 1.0))
    assert isinstance(material.uniforms["tint"], SrgbColor)
    assert tuple(material.uniforms["tint"]) == pytest.approx((0.5, 0.25, 0.125, 1.0))

    # Linear color allows negative and HDR values. Both numerical editors
    # must preserve the declared type on their way back into the material.
    for key, kind, expected in (
        ("radiance", LinearColor, (4.0, 2.0, -1.0, 0.75)),
        ("numeric", Vec4, (0.25, 0.5, 0.75, 1.0)),
    ):
        assert tuple(box.value for box in controls[key]) == pytest.approx(expected)
        controls[key][0].value = 8.0
        value = material.uniforms[key]
        assert isinstance(value, kind)
        assert tuple(value) == pytest.approx((8.0, *expected[1:]))


def test_native_material_inspector_registers_and_releases_texture_previews(resources, inspector):
    _, material = resources
    release_file, release_default = Mock(), Mock()
    preview = Mock(side_effect=[release_file, release_default])
    inspector.show_texture_preview = preview
    inspector.set_target(material)
    preview.assert_called_once()
    np.testing.assert_array_equal(preview.call_args.args[1], _PIXELS)
    release_file.assert_not_called()
    combo = inspector.controls["albedo"]
    assert combo.selected_text == "brick"
    combo.selected_index = 0
    assert material.textures["albedo"].is_builtin
    assert inspector.controls["albedo"].selected_text == "Default (white)"
    release_file.assert_called_once_with()
    assert preview.call_count == 2
    release_default.assert_not_called()
    inspector.close()
    release_default.assert_called_once_with()


def test_native_material_inspector_preserves_out_of_scope_target_without_default_preview(resources, inspector):
    _, material = resources
    material.set_texture_source("albedo", "render_target", "Panel", "depth")
    before = material.version
    inspector.show_texture_preview = Mock()
    inspector.set_target(material)
    assert inspector.controls["albedo"].selected_text == "Panel (Depth, unavailable)"
    assert material.version == before
    assert material.texture_sources["albedo"]["target"] == "Panel"
    inspector.show_texture_preview.assert_not_called()


def test_inline_material_metadata_uses_native_material_projection(resources, text_document):
    manager, material = resources
    target = SimpleNamespace(material=material)
    controller = InspectorFieldsController(
        field_collector=lambda _: {
            "material": InspectField(
                path="material", label="Material", kind="tc_material", getter=lambda item: item.material,
            )
        },
        metadata_collector=lambda _: {"fields": {"material": {"widget": "inline_material"}}},
    )
    first, second = Mock(), Mock()
    preview = Mock(side_effect=[first, second])
    panel = build_native_inspector_fields(
        text_document, controller,
        request_render=lambda: None,
        resource_catalog=InspectorResourceCatalog(manager),
        show_texture_preview=preview,
    )
    panel.set_targets([target])
    inline = panel.field_widgets["material"]
    assert isinstance(inline, NativeMaterialInspector)
    assert inline.controller.material is material
    assert inline.controls["roughness"].value == pytest.approx(0.25)
    preview.assert_called_once()

    # The scroll area must include the last row with its taller texture preview.
    height = inline.root.preferred_size.height
    inline.root.layout(Rect(0, 0, 360, height))
    last = inline.root.children[-1].bounds
    assert last.height > inline.root.children[0].bounds.height
    assert last.y + last.height == pytest.approx(height)

    panel.set_targets([target])
    first.assert_called_once_with()
    second.assert_not_called()
    panel.set_targets([])
    second.assert_called_once_with()
    assert not panel.field_widgets
    assert text_document.destroy_widget_recursive(panel.root.handle)
