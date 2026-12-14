import json
from dataclasses import dataclass
from uuid import uuid4

import pytest

from termin.editor_core.material_inspector_model import (
    MaterialInspectorController,
    MaterialTextureValue,
    material_vector,
)
from termin.geombase import LinearColor, SrgbColor, Vec4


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

    def __init__(self, uuid: str = "brick-uuid") -> None:
        self.uuid = uuid

    def _same_record(self, other):
        return self.uuid == other.uuid


class _Material:
    def __init__(self) -> None:
        self.name = "Probe"
        self.uuid = "material-uuid"
        self.shader_name = "lit"
        self.phases = [_Phase(), _Phase()]
        self.uniforms = {
            "enabled": True,
            "roughness": 0.25,
            "count": 2,
            "direction": (1.0, 2.0, 3.0),
            "tint": SrgbColor(0.5, 0.25, 0.75, 0.75),
        }
        self.textures = {"albedo": _Texture()}
        self.texture_sources = {}
        self.texture_assignments = []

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
        self.texture_assignments.append((name, texture))
        return len(self.phases)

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
        {"name": "count", "label": "Count", "property_type": "Int", "default": 1, "range_min": 0.0, "range_max": 8.0},
        {"name": "direction", "label": "Direction", "property_type": "Vec3", "default": (0.0, 0.0, 1.0), "range_min": None, "range_max": None},
        {"name": "tint", "label": "Tint", "property_type": "SrgbColor", "default": (1.0, 1.0, 1.0, 1.0), "range_min": None, "range_max": None},
        {"name": "albedo", "label": "Albedo", "property_type": "Texture", "default": "white", "expected_encoding": "srgb", "range_min": None, "range_max": None},
    ]


class _Resources:
    def __init__(self) -> None:
        self.texture = _Texture()

    def list_shader_names(self):
        return ["lit", "unlit"]

    def get_shader(self, name):
        return _Program() if name == "lit" else None

    def get_texture_asset_by_uuid(self, uuid):
        if uuid != "brick-uuid":
            return None
        return type("Asset", (), {"name": "brick", "uuid": "brick-uuid", "cached_data": self.texture})()

    def get_handle_by_uuid(self, kind, uuid):
        return self.texture if kind == "texture" and uuid == "brick-uuid" else None

    def find_material_name(self, _material):
        return None

    def get_material_asset_by_uuid(self, _uuid):
        return None


def test_material_inspector_snapshot_and_property_edits_share_one_controller():
    material = _Material()
    changes = []
    controller = MaterialInspectorController(_Resources(), changed=lambda: changes.append(True))

    snapshot = controller.set_target(material)

    assert snapshot.name == "Probe"
    assert snapshot.shader_choices == ("lit", "unlit")
    assert snapshot.phase_count == 2
    assert snapshot.properties[1].minimum == 0.0
    assert snapshot.properties[1].maximum == 1.0
    assert isinstance(snapshot.properties[4].value, SrgbColor)
    assert tuple(snapshot.properties[4].value) == pytest.approx((0.5, 0.25, 0.75, 0.75))
    assert snapshot.properties[5].texture == MaterialTextureValue(
        "file", "brick-uuid", "white", "srgb"
    )

    controller.set_property("roughness", 0.75)
    controller.set_property("count", 4.9)
    controller.set_property("direction", (4.0, 5.0, 6.0))
    controller.set_property("tint", SrgbColor(0.1, 0.2, 0.3, 1.0))

    for phase in material.phases:
        assert phase.params["roughness"] == pytest.approx(0.75)
        assert phase.params["count"] == 4
        assert tuple(phase.params["direction"]) == pytest.approx((4.0, 5.0, 6.0))
        assert isinstance(phase.params["tint"], SrgbColor)
        assert tuple(phase.params["tint"]) == pytest.approx((0.1, 0.2, 0.3, 1.0))
    assert len(changes) == 4


def test_inspector_toggles_and_saves_bool_from_material_file(tmp_path):
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager

    shader_path = tmp_path / "Switch.shader"
    shader_path.write_text(
        """@program Switch
@language slang
@property Bool enabled = true
@property Bool visible = true
@property Int count = 1
@phase opaque
@stage vertex
[shader("vertex")] float4 main(float3 position : POSITION) : SV_Position { return float4(position, 1.0); }
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 {
    return float4(material.enabled && material.visible ? material.count : 0);
}
@endstage
@endphase
""",
        encoding="utf-8",
    )
    shader_uuid = str(uuid4())
    shader_path.with_suffix(".shader.meta").write_text(json.dumps({"uuid": shader_uuid}), encoding="utf-8")
    path = tmp_path / "Sample.material"
    path.write_text(json.dumps({
        "uuid": str(uuid4()), "shader": "Switch", "shader_uuid": shader_uuid,
        "uniforms": {"enabled": 0, "count": 1},
    }), encoding="utf-8")

    DefaultResourceManager._reset_for_testing()
    manager = DefaultResourceManager.instance()
    try:
        manager.register_file(ShaderImportPlugin().preload(str(shader_path)))
        asset = MaterialAsset.from_file(path)
        manager.register_material_asset("Sample", asset)
        material = asset.material
        assert material.uniforms["enabled"] is False
        assert material.uniforms["visible"] is True
        controller = MaterialInspectorController(manager)
        controller.set_target(material)
        for value in (True, False):
            snapshot = controller.set_property("enabled", value)
            assert next(p.value for p in snapshot.properties if p.name == "enabled") is value
            assert material.uniforms["enabled"] is value
            saved = json.loads(path.read_text(encoding="utf-8"))["uniforms"]
            assert saved["enabled"] is value
            assert type(saved["count"]) is int
            assert asset.reload()
            assert material.uniforms["enabled"] is value
    finally:
        DefaultResourceManager._reset_for_testing()


def test_material_inspector_resolves_native_inspect_projection():
    from termin.materials import TcMaterial

    material = TcMaterial.create("InspectProjection", str(uuid4()))
    controller = MaterialInspectorController(_Resources())

    snapshot = controller.set_target(material.serialize())

    assert controller.material.is_valid
    assert controller.material.uuid == material.uuid
    assert snapshot.has_material
    assert snapshot.name == "InspectProjection"


def test_material_inspector_file_texture_and_name_edits():
    material = _Material()
    resources = _Resources()
    controller = MaterialInspectorController(resources)
    controller.set_target(material)

    controller.set_name(" Renamed ")
    controller.set_texture("albedo", "file", "brick-uuid")

    assert material.name == "Renamed"
    assert material.texture_assignments == [("albedo", resources.texture)]


def test_material_inspector_saves_asset_by_uuid_without_name_lookup():
    class SavingAsset:
        name = "Probe"

        def __init__(self) -> None:
            self.save_count = 0

        def save_to_file(self, *, render_targets) -> bool:
            assert render_targets == ()
            self.save_count += 1
            return True

    class SavingResources(_Resources):
        def __init__(self) -> None:
            super().__init__()
            self.material_asset = SavingAsset()

        def get_material_asset_by_uuid(self, uuid):
            return self.material_asset if uuid == "material-uuid" else None

        def find_material_name(self, _material):
            raise AssertionError("material persistence must not resolve by name")

    material = _Material()
    resources = SavingResources()
    controller = MaterialInspectorController(resources)
    controller.set_target(material)

    controller.set_name("Saved Probe")

    assert resources.material_asset.save_count == 1


def test_material_inspector_edits_unconstrained_texture_property():
    material = _Material()
    resources = _Resources()
    program = _Program()
    program.properties = [
        {
            **property_data,
            "expected_encoding": None,
        }
        if property_data["name"] == "albedo"
        else property_data
        for property_data in _Program.properties
    ]
    resources.get_shader = lambda name: program if name == "lit" else None
    controller = MaterialInspectorController(resources)
    controller.set_target(material)

    controller.set_texture("albedo", "file", "brick-uuid")

    assert material.texture_assignments == [("albedo", resources.texture)]


def test_material_inspector_retains_render_target_source_symbolically(monkeypatch):
    from types import SimpleNamespace
    from termin.editor_core.material_texture_sources import MaterialTextureSourceCatalog

    material = _Material()
    scene = SimpleNamespace(
        is_alive=lambda: True,
        render_target_configs=[SimpleNamespace(kind="texture_2d", name="Panel")],
    )
    monkeypatch.setattr("termin.render.scene_render_mount", lambda s: s)
    resources = _Resources()
    controller = MaterialInspectorController(
        resources,
        texture_sources=MaterialTextureSourceCatalog(resources, scene_getter=lambda: scene),
    )
    controller.set_target(material)

    snapshot = controller.set_texture("albedo", "rt_color", "Panel")

    assert material.texture_sources["albedo"] == {
        "kind": "render_target",
        "target": "Panel",
        "channel": "color",
    }
    assert snapshot.properties[-1].texture == MaterialTextureValue(
        "rt_color", "Panel", "white", "srgb"
    )
    assert material.texture_assignments[-1][1].is_builtin
    controller.set_texture("albedo", "rt_depth", "Panel")
    assert material.texture_sources["albedo"]["channel"] == "depth"
    scene.render_target_configs.clear()
    with pytest.raises(ValueError, match="unknown render target"):
        controller.set_texture("albedo", "rt_color", "Panel")
    assert material.texture_sources["albedo"]["channel"] == "depth"


def test_material_vector_padding_and_validation():
    assert material_vector(None, 3) == (0.0, 0.0, 0.0)
    assert material_vector((0.25, 0.5, 0.75), 4, color=True) == (
        0.25,
        0.5,
        0.75,
        1.0,
    )
    with pytest.raises(ValueError, match="not iterable"):
        material_vector(object(), 3)


def test_material_inspector_keeps_linear_color_hdr_and_vec4_distinct():
    material = _Material()
    material.uniforms["radiance"] = LinearColor(4.0, 0.5, -2.0, 0.75)
    material.uniforms["raw"] = Vec4(0.1, 0.2, 0.3, 0.4)
    program = _Program()
    program.properties = [
        {
            "name": "radiance",
            "label": "Radiance",
            "property_type": "LinearColor",
            "default": LinearColor(0.0, 0.0, 0.0, 1.0),
            "range_min": None,
            "range_max": None,
        },
        {
            "name": "raw",
            "label": "Raw",
            "property_type": "Vec4",
            "default": Vec4(0.0, 0.0, 0.0, 1.0),
            "range_min": None,
            "range_max": None,
        },
    ]
    resources = _Resources()
    resources.get_shader = lambda name: program if name == "lit" else None
    controller = MaterialInspectorController(resources)
    snapshot = controller.set_target(material)

    assert isinstance(snapshot.properties[0].value, LinearColor)
    assert tuple(snapshot.properties[0].value) == pytest.approx((4.0, 0.5, -2.0, 0.75))
    assert isinstance(snapshot.properties[1].value, Vec4)
    with pytest.raises(ValueError, match="expects LinearColor"):
        controller.set_property("radiance", SrgbColor(1.0, 0.0, 0.0, 1.0))
    with pytest.raises(ValueError, match="expects Vec4"):
        controller.set_property("raw", SrgbColor(1.0, 0.0, 0.0, 1.0))

    material.uniforms["radiance"] = SrgbColor(1.0, 0.0, 0.0, 1.0)
    with pytest.raises(ValueError, match="expects LinearColor"):
        controller.set_target(material)
