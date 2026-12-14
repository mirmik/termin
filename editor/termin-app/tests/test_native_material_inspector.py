from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy
from dataclasses import dataclass

import numpy as np
import pytest

from termin.editor_core.inspector_fields_model import InspectorFieldsController
from termin.editor_core.inspector_resources import InspectorResourceCatalog
from termin.editor_core.material_inspector_model import MaterialInspectorController
from termin.editor_native.inspector_fields import build_native_inspector_fields
from termin.editor_native.material_inspector import (
    NativeMaterialInspector,
    build_native_material_inspector,
)
from termin.geombase import SrgbColor
from termin.inspect import InspectField


@dataclass
class _Property:
    name: str
    label: str
    property_type: str
    default: object
    range_min: float | None = None
    range_max: float | None = None


class _Phase:
    def __init__(self) -> None:
        self.params = {}

    def set_param(self, name, value) -> None:
        self.params[name] = value


class _Texture:
    is_valid = True
    is_builtin = False
    uuid = "texture-uuid"

    def __init__(self) -> None:
        from termin.graphics import TextureEncoding

        self.encoding = TextureEncoding.SRGB
        self._image_data = np.array([[[32, 64, 128, 255]]], dtype=np.uint8)
        self.data = self._image_data

    def pinned(self):
        return self

    def _same_record(self, other):
        return self.uuid == other.uuid


class _Material:
    def __init__(self) -> None:
        self.name = "Inline"
        self.uuid = "inline-uuid"
        self.shader_name = "lit"
        self.phases = [_Phase()]
        self.uniforms = {
            "enabled": True,
            "roughness": 0.25,
            "direction": (1.0, 2.0, 3.0),
            "tint": SrgbColor(1.0, 0.5, 0.25, 1.0),
        }
        self.textures = {"albedo": _Texture()}
        self.texture_sources = {}
        self.assigned_texture = None

    def read(self):
        return self

    @property
    def phase_count(self):
        return len(self.phases)

    def set_params(self, params):
        for phase in self.phases:
            for name, value in params.items():
                phase.set_param(name, value)

    def set_texture(self, name, texture, *, render_target="", channel="color") -> int:
        self.texture_sources.pop(name, None)
        if render_target:
            self.set_texture_source(name, "render_target", render_target, channel)
        self.assigned_texture = (name, texture)
        return 1

    def set_texture_source(self, name, kind, source_name, channel) -> None:
        self.texture_sources[name] = {
            "kind": kind,
            "target": source_name,
            "channel": channel,
        }


class _Program:
    def pinned(self):
        return self

    phases = [object()]
    properties = [
        {"name": "enabled", "label": "Enabled", "property_type": "Bool", "default": False, "range_min": None, "range_max": None},
        {"name": "roughness", "label": "Roughness", "property_type": "Float", "default": 0.5, "range_min": 0.0, "range_max": 1.0},
        {"name": "direction", "label": "Direction", "property_type": "Vec3", "default": (0.0, 0.0, 1.0), "range_min": None, "range_max": None},
        {"name": "tint", "label": "Tint", "property_type": "SrgbColor", "default": (1.0, 1.0, 1.0, 1.0), "range_min": None, "range_max": None},
        {"name": "albedo", "label": "Albedo", "property_type": "Texture", "default": "white", "expected_encoding": "srgb", "range_min": None, "range_max": None},
    ]


class _Accessors:
    allow_none = True
    create_item = None

    def list_items(self):
        return [("brick", "texture-uuid")]


class _Resources:
    def __init__(self) -> None:
        self.texture = _Texture()
        self.texture_asset = type(
            "Asset",
            (),
            {
                "name": "brick",
                "uuid": "texture-uuid",
                "encoding": "srgb",
                "texture_data": self.texture,
                "cached_data": self.texture,
            },
        )()

    def list_shader_names(self):
        return ["lit"]

    def get_shader(self, name):
        return _Program() if name == "lit" else None

    def iter_runtime_assets(self, type_id):
        return (self.texture_asset,) if type_id == "texture" else ()

    def get_texture_asset_by_uuid(self, uuid):
        return self.texture_asset if uuid == "texture-uuid" else None

    def get_handle_by_uuid(self, kind, uuid):
        return self.texture if kind == "texture" and uuid == "texture-uuid" else None

    def find_material_name(self, _material):
        return None

    def get_material_asset_by_uuid(self, _uuid):
        return None

    def get_handle_accessors(self, kind):
        return _Accessors() if kind == "tc_texture" else None


def test_native_material_inspector_projects_and_edits_shared_snapshot():
    document = tc_ui_document_create()
    material = _Material()
    resources = _Resources()
    catalog = InspectorResourceCatalog(resources)
    inspector = build_native_material_inspector(
        document,
        MaterialInspectorController(resources),
        request_render=lambda: None,
        resource_catalog=catalog,
    )

    inspector.set_target(material)

    # Texture rows are taller than ordinary fields, so the enclosing inline
    # inspector must advertise their real extent to the parent scroll area.
    assert inspector.root.preferred_size.height == pytest.approx(292.0)

    assert inspector.controls["name"].text == "Inline"
    assert inspector.controls["shader"].selected_index == 0
    assert inspector.controls["roughness"].value == pytest.approx(0.25)
    inspector.controls["roughness"].value = 0.75
    assert material.phases[0].params["roughness"] == pytest.approx(0.75)

    texture_combo = inspector.controls["albedo"]
    assert texture_combo.selected_text == "brick"
    texture_combo.selected_index = 0
    assert material.assigned_texture is not None
    assert material.assigned_texture[0] == "albedo"
    inspector.controls.clear()
    assert document.destroy_widget_recursive(inspector.root.handle)
    tc_ui_document_destroy(document)


def test_native_material_inspector_keeps_linear_color_out_of_sdr_picker():
    class LinearProgram(_Program):
        phases = _Program.phases
        properties = [
            *_Program.properties,
            {
                "name": "radiance",
                "label": "Radiance",
                "property_type": "LinearColor",
                "default": (4.0, 2.0, -1.0, 0.75),
                "range_min": None,
                "range_max": None,
            },
            {
                "name": "numeric",
                "label": "Numeric",
                "property_type": "Vec4",
                "default": (0.25, 0.5, 0.75, 1.0),
                "range_min": None,
                "range_max": None,
            },
        ]

    class LinearResources(_Resources):
        def get_shader(self, name):
            return LinearProgram() if name == "lit" else None

    document = tc_ui_document_create()
    inspector = build_native_material_inspector(
        document,
        MaterialInspectorController(LinearResources()),
        request_render=lambda: None,
        resource_catalog=InspectorResourceCatalog(LinearResources()),
    )
    inspector.set_target(_Material())

    # LinearColor is HDR-capable and must use numeric controls; only SrgbColor
    # is eligible for the SDR color-dialog/picker control.
    assert isinstance(inspector.controls["radiance"], tuple)
    assert isinstance(inspector.controls["numeric"], tuple)
    assert len(inspector.controls["radiance"]) == 4
    assert len(inspector.controls["numeric"]) == 4
    inspector.controls.clear()
    assert document.destroy_widget_recursive(inspector.root.handle)
    tc_ui_document_destroy(document)


def test_native_material_inspector_registers_and_releases_texture_previews():
    document = tc_ui_document_create()
    material = _Material()
    resources = _Resources()
    registered = []
    released = []

    def register(image, pixels):
        registered.append((image, pixels))
        return lambda: released.append(image)

    inspector = build_native_material_inspector(
        document,
        MaterialInspectorController(resources),
        request_render=lambda: None,
        resource_catalog=InspectorResourceCatalog(resources),
        show_texture_preview=register,
    )
    inspector.set_target(material)
    assert len(registered) == 1
    assert registered[0][1].shape == (1, 1, 4)
    inspector.controls["albedo"].selected_index = 0
    assert released == [registered[0][0]]
    assert len(registered) == 2
    inspector._release_previews()
    assert released == [registered[0][0], registered[1][0]]
    inspector.controls.clear()
    assert document.destroy_widget_recursive(inspector.root.handle)
    tc_ui_document_destroy(document)


def test_native_material_inspector_preserves_out_of_scope_target_without_default_preview():
    document = tc_ui_document_create()
    material = _Material()
    material.set_texture_source("albedo", "render_target", "Panel", "depth")
    resources = _Resources()
    inspector = build_native_material_inspector(
        document,
        MaterialInspectorController(resources),
        request_render=lambda: None,
        resource_catalog=InspectorResourceCatalog(resources),
        show_texture_preview=lambda *_: pytest.fail("unavailable target has no preview"),
    )
    try:
        inspector.set_target(material)
        assert inspector.controls["albedo"].selected_index == 2  # after Default and brick
        assert material.texture_sources["albedo"]["target"] == "Panel"
        assert material.assigned_texture is None
    finally:
        inspector.controls.clear()
        assert document.destroy_widget_recursive(inspector.root.handle)
        tc_ui_document_destroy(document)


def test_inline_material_metadata_uses_native_material_projection():
    @dataclass
    class Target:
        material: object

    target = Target(_Material())
    resources = _Resources()
    controller = InspectorFieldsController(
        field_collector=lambda _target: {
            "material": InspectField(
                path="material",
                label="Material",
                kind="tc_material",
                getter=lambda item: item.material,
            )
        },
        metadata_collector=lambda _target: {"fields": {"material": {"widget": "inline_material"}}},
    )
    document = tc_ui_document_create()
    registered = []
    released = []

    def register(image, pixels):
        registered.append((image, pixels))
        return lambda: released.append(image)

    panel = build_native_inspector_fields(
        document,
        controller,
        request_render=lambda: None,
        resource_catalog=InspectorResourceCatalog(resources),
        show_texture_preview=register,
    )

    panel.set_targets([target])

    inline = panel.field_widgets["material"]
    assert isinstance(inline, NativeMaterialInspector)
    assert inline.controller.material is target.material
    assert inline.controls["roughness"].value == pytest.approx(0.25)
    assert len(registered) == 1

    panel.set_targets([target])

    assert released == [registered[0][0]]
    panel._destroy_rows()
    assert released == [registered[0][0], registered[1][0]]
    assert document.destroy_widget_recursive(panel.root.handle)
    tc_ui_document_destroy(document)
