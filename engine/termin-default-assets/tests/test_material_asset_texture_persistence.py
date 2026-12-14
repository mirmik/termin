import json
from unittest.mock import patch
from uuid import uuid4

import numpy as np
import pytest

from termin.geombase import LinearColor, SrgbColor, Vec4
from termin.image import write_png_rgba8_file
from termin.materials import SurfaceContractRegistry
from termin.default_assets.render.material_asset import (
    _texture_defaults,
    _parse_material_content,
    _save_material_file,
)
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.default_assets.render.shader_asset import ShaderAsset
from termin.default_assets.render.texture_asset import TextureAsset
from termin.stdlib import stdlib_root
from termin.graphics import TcTexture, TextureEncoding


def _register_stdlib_shader(rm: DefaultResourceManager, name: str) -> None:
    assert SurfaceContractRegistry.register_builtins()
    shader_path = stdlib_root() / "shaders" / f"{name}.shader"
    shader_asset = ShaderAsset.from_file(shader_path, name=name)
    assert shader_asset.program is not None
    rm.register_shader_asset(name, shader_asset, source_path=str(shader_path))


def test_scene_material_reference_can_precede_the_project_catalog(tmp_path) -> None:
    from threading import Event, get_ident

    from termin.bootstrap import bootstrap_player
    from termin.default_assets.render.material_plugin import MaterialImportPlugin
    from termin.default_assets.render.resource_loading import LoadStatus, request
    from termin.materials import TcMaterial
    from termin.render_components import MeshRenderer
    from termin.scene import TcScene

    bootstrap_player()
    DefaultResourceManager._reset_for_testing()
    manager = DefaultResourceManager.instance()
    uuid = str(uuid4())
    ref = {"type": "uuid", "kind": "tc_material", "uuid": uuid, "name": "scene hint"}
    scene = TcScene.create("material authoring")
    try:
        scene.load_from_data({"entities": [{
            "name": "Model", "uuid": str(uuid4()),
            "components": [{"type": "MeshRenderer", "data": {
                "material": ref, "materials": [ref], "_override_material": True,
            }}],
        }]})
        material = TcMaterial.from_uuid(uuid)
        assert material.is_valid and not material.is_loaded
        renderer = scene.find_entity_by_name("Model").get_component(MeshRenderer)
        components = scene.serialize()["entities"][0]["components"]
        data = next(c["data"] for c in components if c["type"] == "MeshRenderer")
        assert data["material"] == ref
        assert data["materials"] == [ref]
        assert not material.is_loaded

        _register_stdlib_shader(manager, "CookTorrancePBR")
        path = tmp_path / "Ground.material"
        path.write_text(json.dumps({"uuid": uuid, "shader": "CookTorrancePBR"}), encoding="utf-8")
        manager.register_file(MaterialImportPlugin().preload(str(path)))
        asset = manager.get_material_asset_by_uuid(uuid)
        assert manager.get_material("Ground").uuid == uuid
        assert manager.get_material_by_uuid(uuid).name == "Ground"
        assert not asset.is_loaded and not material.is_loaded
        entered, release = Event(), Event()
        prepare_load = asset.prepare_load
        workers = []

        def prepare(context, catalog):
            workers.append(get_ident())
            entered.set()
            assert release.wait(10)
            return prepare_load(context, catalog)

        with patch.object(asset, "prepare_load", side_effect=prepare) as load:
            try:
                _ = renderer.phase_mask
                assert entered.wait(5)
                pending = request(asset)
                assert pending.status == LoadStatus.PENDING
                _ = renderer.phase_mask
                assert not asset.is_loaded and not material.is_loaded
                assert workers[0] != get_ident()
            finally:
                release.set()
            assert pending.wait() == LoadStatus.LOADED
            load.assert_called_once()
        assert renderer.phase_mask
        assert material.phase_count > 0
        assert material.shader_name == "CookTorrancePBR"

        phase = material.default_phase()
        mark = phase.phase_mark
        extra = [TcMaterial.declare(str(uuid4()), "other") for _ in range(128)]
        assert phase.phase_mark == mark
        assert all(not other.is_loaded for other in extra)
    finally:
        scene.destroy()
        DefaultResourceManager._reset_for_testing()


def test_unconstrained_texture_default_keeps_its_native_encoding() -> None:
    slots, textures = _texture_defaults(
        [
            {
                "name": "u_input",
                "property_type": "Texture",
                "default": "white",
                "expected_encoding": None,
            }
        ],
    )

    assert slots == {"u_input": None}
    assert textures["u_input"].encoding == TextureEncoding.LINEAR


def test_material_save_matches_texture_asset_by_uuid_without_loaded_asset_data(tmp_path) -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")

    texture_uuid = "texture-save-uuid"
    texture = TcTexture.from_data(
        data=np.full((1, 1, 4), 255, dtype=np.uint8),
        width=1,
        height=1,
        channels=4,
        name="SavedTexture",
        uuid=texture_uuid,
        encoding=TextureEncoding.SRGB,
    )
    texture_asset = TextureAsset(texture_data=None, name="SavedTexture", uuid=texture_uuid)
    rm.register_texture_asset("SavedTexture", texture_asset, uuid=texture_uuid)
    duplicate_asset = TextureAsset(
        texture_data=None,
        name="SavedTexture",
        uuid="texture-save-duplicate-uuid",
    )
    rm.register_texture_asset("SavedTexture", duplicate_asset)

    material, _uuid = _parse_material_content(
        (stdlib_root() / "materials" / "CookTorrancePBR.material").read_text(encoding="utf-8"),
        name="CookTorrancePBR",
        source_path=str(stdlib_root() / "materials" / "CookTorrancePBR.material"),
    )
    material = material.copy("")
    assert material.set_texture("u_albedo_texture", texture) > 0

    material_path = tmp_path / "saved.material"
    _save_material_file(material, material_path, uuid="material-save-uuid")

    data = json.loads(material_path.read_text(encoding="utf-8"))
    assert data["textures"]["u_albedo_texture"] == texture_uuid


def test_material_typed_colors_save_and_reload_without_losing_semantics(tmp_path) -> None:
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    shader_path = tmp_path / "TypedPersistence.shader"
    shader_path.write_text(
        """@program TypedPersistence
@language slang
@property SrgbColor u_authored = SrgbColor(1.0, 1.0, 1.0, 1.0)
@property LinearColor u_radiance = LinearColor(1.0, 1.0, 1.0, 1.0)
@property Vec4 u_numeric = Vec4(0.0, 0.0, 0.0, 0.0)
@phase opaque
@stage vertex
[shader(\"vertex\")] float4 main(float3 position : POSITION) : SV_Position { return float4(position, 1.0); }
@endstage
@stage fragment
[shader(\"fragment\")] float4 main() : SV_Target0 { return float4(1.0, 1.0, 1.0, 1.0); }
@endstage
@endphase
""",
        encoding="utf-8",
    )
    shader_path.with_suffix(".shader.meta").write_text('{"uuid": "typed-persistence-shader"}\n', encoding="utf-8")
    shader_asset = ShaderImportPlugin().preload(str(shader_path))
    assert shader_asset is not None
    rm.register_file(shader_asset)

    with pytest.raises(ValueError, match="u_authored.*exactly four numeric components"):
        _parse_material_content(
            json.dumps(
                {
                    "uuid": "typed-persistence-invalid",
                    "shader": "TypedPersistence",
                    "shader_uuid": "typed-persistence-shader",
                    "uniforms": {"u_authored": [0.5, 0.5, 0.5]},
                }
            ),
            name="TypedPersistenceInvalid",
        )

    authored = SrgbColor(128.0 / 255.0, 128.0 / 255.0, 128.0 / 255.0, 0.5)
    radiance = LinearColor(4.0, 2.0, -1.0, 0.75)
    numeric = Vec4(0.25, 0.5, 0.75, 1.0)
    material = _parse_material_content(
        json.dumps(
            {
                "uuid": "typed-persistence-material",
                "shader": "TypedPersistence",
                "shader_uuid": "typed-persistence-shader",
                "uniforms": {
                    "u_authored": [authored.r, authored.g, authored.b, authored.a],
                    "u_radiance": [radiance.r, radiance.g, radiance.b, radiance.a],
                    "u_numeric": [numeric.x, numeric.y, numeric.z, numeric.w],
                },
            }
        ),
        name="TypedPersistence",
    )[0]
    assert isinstance(material.uniforms["u_authored"], SrgbColor)
    assert isinstance(material.uniforms["u_radiance"], LinearColor)
    assert isinstance(material.uniforms["u_numeric"], Vec4)

    material_path = tmp_path / "typed-persistence.material"
    _save_material_file(material, material_path, uuid="typed-persistence-material")
    saved = json.loads(material_path.read_text(encoding="utf-8"))
    assert saved["uniforms"]["u_authored"] == pytest.approx([128.0 / 255.0] * 3 + [0.5])
    assert saved["uniforms"]["u_radiance"] == [4.0, 2.0, -1.0, 0.75]
    assert saved["uniforms"]["u_numeric"] == [0.25, 0.5, 0.75, 1.0]

    reload_data = dict(saved)
    reloaded = _parse_material_content(json.dumps(reload_data), name="TypedPersistence")[0]
    assert reloaded.uuid == material.uuid
    assert isinstance(reloaded.uniforms["u_authored"], SrgbColor)
    assert isinstance(reloaded.uniforms["u_radiance"], LinearColor)
    assert isinstance(reloaded.uniforms["u_numeric"], Vec4)
    assert tuple(reloaded.uniforms["u_authored"]) == pytest.approx(tuple(authored))
    assert tuple(reloaded.uniforms["u_radiance"]) == pytest.approx(tuple(radiance))
    assert tuple(reloaded.uniforms["u_numeric"]) == pytest.approx(tuple(numeric))


def test_material_load_resolves_texture_uuid_with_lazy_loaded_texture_asset(tmp_path) -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")

    texture_uuid = "texture-load-uuid"
    texture_path = tmp_path / "albedo.png"
    write_png_rgba8_file(texture_path, np.full((1, 1, 4), 255, dtype=np.uint8))

    texture_asset = TextureAsset(
        texture_data=None,
        name="Albedo",
        source_path=texture_path,
        uuid=texture_uuid,
    )
    rm.register_texture_asset("Albedo", texture_asset, source_path=str(texture_path), uuid=texture_uuid)

    material_data = {
        "uuid": "material-load-uuid",
        "shader": "CookTorrancePBR",
        "textures": {"u_albedo_texture": texture_uuid},
    }

    material, _uuid = _parse_material_content(
        json.dumps(material_data),
        name="LoadedMaterial",
        source_path=str(tmp_path / "loaded.material"),
    )

    texture = material.textures["u_albedo_texture"]
    assert texture.is_valid
    assert texture.uuid == texture_uuid


def test_material_texture_assignment_binds_encoding_mismatch() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")

    material, _uuid = _parse_material_content(
        (stdlib_root() / "materials" / "CookTorrancePBR.material").read_text(
            encoding="utf-8"
        ),
        name="CookTorrancePBR",
    )
    linear = TcTexture.from_data(
        data=np.full((1, 1, 4), 255, dtype=np.uint8),
        width=1,
        height=1,
        channels=4,
        name="LinearData",
        encoding=TextureEncoding.LINEAR,
    )

    assert material.set_texture("u_albedo_texture", linear) > 0
    assert material.textures["u_albedo_texture"].uuid == linear.uuid


def test_material_load_binds_texture_encoding_mismatch() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")

    texture_uuid = "linear-albedo-uuid"
    linear = TcTexture.from_data(
        data=np.full((1, 1, 4), 255, dtype=np.uint8),
        width=1,
        height=1,
        channels=4,
        name="LinearAlbedo",
        uuid=texture_uuid,
        encoding=TextureEncoding.LINEAR,
    )
    rm.register_texture_asset(
        "LinearAlbedo",
        TextureAsset(
            texture_data=linear,
            name="LinearAlbedo",
            uuid=texture_uuid,
            encoding="linear",
        ),
        uuid=texture_uuid,
    )

    material, _uuid = _parse_material_content(
        json.dumps(
            {
                "uuid": "material-mismatch",
                "shader": "CookTorrancePBR",
                "textures": {"u_albedo_texture": texture_uuid},
            }
        ),
        name="Mismatch",
    )

    assert material.textures["u_albedo_texture"].uuid == texture_uuid


@pytest.mark.parametrize("channel", ["color", "depth"])
def test_direct_attachment_save_requires_a_unique_target_in_the_owners_scope(tmp_path, channel) -> None:
    from termin.render_framework import render_target_new

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    material_uuid = str(uuid4())
    material, _ = _parse_material_content(
        json.dumps({"uuid": material_uuid, "shader": "CookTorrancePBR"}),
        name="DirectAttachment",
    )
    outside = render_target_new("Panel")
    selected = render_target_new("Panel")
    try:
        selected.ensure_textures()
        texture = selected.depth_texture if channel == "depth" else selected.color_texture
        assert material.set_texture("u_albedo_texture", texture) > 0
        assert not material.texture_sources
        path = tmp_path / "attachment.material"
        path.write_text("unchanged", encoding="utf-8")
        for targets in ((), (outside,), (outside, selected)):
            with pytest.raises(ValueError, match="unambiguous scene render target"):
                _save_material_file(material, path, material_uuid, render_targets=targets)
            assert path.read_text(encoding="utf-8") == "unchanged"
        _save_material_file(material, path, material_uuid, render_targets=(selected,))
        saved = json.loads(path.read_text(encoding="utf-8"))
        assert saved["texture_refs"]["u_albedo_texture"] == {
            "kind": "render_target", "target": "Panel", "channel": channel,
        }
        assert outside.color_texture is None and outside.depth_texture is None
    finally:
        selected.free()
        outside.free()


def test_material_render_target_reference_stays_symbolic_and_round_trips(tmp_path) -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")

    material, _uuid = _parse_material_content(
        json.dumps(
            {
                "uuid": "symbolic-render-target-material",
                "shader": "CookTorrancePBR",
                "texture_refs": {
                    "u_albedo_texture": {
                        "kind": "render_target",
                        "target": "Panel Texture",
                        "channel": "color",
                    }
                },
            }
        ),
        name="SymbolicRenderTarget",
    )

    assert material.texture_sources["u_albedo_texture"] == {
        "kind": "render_target",
        "target": "Panel Texture",
        "channel": "color",
    }
    # No live render target is required to load or save the material.
    material_path = tmp_path / "symbolic.material"
    _save_material_file(material, material_path, uuid="symbolic-render-target-material")
    saved = json.loads(material_path.read_text(encoding="utf-8"))
    assert saved["texture_refs"]["u_albedo_texture"] == {
        "kind": "render_target",
        "target": "Panel Texture",
        "channel": "color",
    }


def test_builtin_registration_does_not_shadow_stdlib_materials() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()

    rm.register_builtin_materials()

    stdlib_materials = {
        path.stem
        for path in (stdlib_root() / "materials").glob("*.material")
    }
    assert stdlib_materials.isdisjoint(rm.list_material_names())


def test_builtin_registration_does_not_shadow_stdlib_shaders() -> None:
    from termin.default_assets.builtin_resources import register_builtin_shaders

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()

    register_builtin_shaders(rm)

    stdlib_shaders = {
        path.stem
        for path in (stdlib_root() / "shaders").glob("*.shader")
    }
    assert stdlib_shaders.isdisjoint(rm.list_shader_names())
    assert "DefaultShader" not in rm.list_shader_names()
    assert "SkinnedShader" not in rm.list_shader_names()


def test_stdlib_cook_torrance_pbr_exposes_the_standard_surface_to_bake_and_render_passes() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    path = stdlib_root() / "materials" / "CookTorrancePBR.material"
    material, uuid = _parse_material_content(path.read_text(encoding="utf-8"), name=path.stem, source_path=str(path))

    assert uuid == "00000000-0001-0000-0001-000000000001"
    assert material.shader_name == "CookTorrancePBR"
    opaque = next(phase for phase in material.phases if phase.phase_mark == "opaque")
    producer = opaque.shader.surface_producer
    assert producer["contract_id"] == "termin.surface.standard-pbr"
    assert producer["contract_version"] == 1
    assert producer["evaluator_entry"] == "evaluate_standard_surface"
    assert "u_diffuse_mul" not in opaque.uniforms


def test_stdlib_normalized_pbr_applies_material_uniform_override() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBRSubsurface")
    path = stdlib_root() / "materials" / "NormalizedPBR.material"
    material, uuid = _parse_material_content(path.read_text(encoding="utf-8"), name=path.stem, source_path=str(path))

    assert uuid == "00000000-0001-0000-0001-000000000003"
    assert material.shader_name == "CookTorrancePBRSubsurface"
    opaque = next(phase for phase in material.phases if phase.phase_mark == "opaque")
    assert opaque.shader.surface_producer is None
    assert opaque.uniforms["u_diffuse_mul"] == pytest.approx(3.14)


def test_material_asset_reload_replaces_live_material_in_place(tmp_path) -> None:
    from termin.default_assets.render.material_asset import MaterialAsset

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    material_path = tmp_path / "reload.material"
    payload = {
        "uuid": "material-live-reload-regression",
        "shader": "CookTorrancePBR",
        "uniforms": {"u_color": [0.65, 0.65, 0.65, 1.0], "u_removed": 3.0},
        "texture_refs": {
            "u_albedo_texture": {"kind": "render_target", "target": "OldTarget", "channel": "color"},
        },
    }
    material_path.write_text(json.dumps(payload), encoding="utf-8")
    asset = MaterialAsset.from_file(material_path)
    live_material = asset.material
    assert live_material is not None
    phase_count = live_material.phase_count
    assert phase_count > 0
    saved_phase = live_material.get_phase(0)
    assert "u_removed" in saved_phase.uniforms
    assert "u_removed" in live_material.uniforms
    original_version = live_material.version
    retained = live_material.read()

    payload["uniforms"] = {"u_color": [0.826, 0.8, 0.7, 1.0]}
    payload.pop("texture_refs")
    material_path.write_text(json.dumps(payload), encoding="utf-8")
    for _ in range(3):
        assert asset.reload()
        assert asset.material.uuid == live_material.uuid
        assert live_material.phase_count == phase_count
        assert tuple(live_material.uniforms["u_color"]) == pytest.approx([0.826, 0.8, 0.7, 1.0])
        assert tuple(saved_phase.uniforms["u_color"]) == pytest.approx([0.826, 0.8, 0.7, 1.0])
        assert "u_removed" not in saved_phase.uniforms
        assert "u_removed" not in live_material.uniforms
        assert "u_albedo_texture" not in live_material.texture_sources
        assert live_material.version == original_version + 1
        assert retained.get_phase(0).uniforms["u_removed"] == 3.0
        assert retained.texture_sources["u_albedo_texture"]["target"] == "OldTarget"
        original_version = live_material.version

    # A parse failure must preserve the last successfully published content.
    payload["uniforms"] = {"u_color": [0.1, 0.2, 0.3]}
    material_path.write_text(json.dumps(payload), encoding="utf-8")
    assert not asset.reload()
    assert live_material.version == original_version
    assert live_material.phase_count == phase_count
    assert tuple(live_material.uniforms["u_color"]) == pytest.approx([0.826, 0.8, 0.7, 1.0])
    assert saved_phase == live_material.get_phase(0)
    assert tuple(saved_phase.uniforms["u_color"]) == pytest.approx([0.826, 0.8, 0.7, 1.0])


def test_material_reload_keeps_a_concurrent_publication_during_dependency_resolution() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    payload = {"uuid": str(uuid4()), "shader": "CookTorrancePBR"}
    material, _ = _parse_material_content(json.dumps(payload), name="Original")
    expected = material.version
    shader = rm.get_shader_asset("CookTorrancePBR")

    def get_shader_with_interleaved_edit(_name):
        material.set_params({"u_concurrent": 42})
        return shader

    with patch.object(rm, "get_shader_asset", side_effect=get_shader_with_interleaved_edit):
        with pytest.raises(RuntimeError, match="stale or invalid destination"):
            _parse_material_content(json.dumps(payload), name="Stale")
    assert material.version == expected + 1
    assert material.name == "Original"
    assert material.uniforms["u_concurrent"] == 42


def test_project_phase_name_round_trips_without_aliasing_longer_names(tmp_path) -> None:
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.materials import parse_shader_text
    from termin.render import configure_project_render_phases, find_render_phase

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    assert SurfaceContractRegistry.register_builtins()
    mark = "pier." + "a" * 26
    configure_project_render_phases([mark] + [""] * 47)
    try:
        source = (stdlib_root() / "shaders" / "CookTorrancePBR.shader").read_text(encoding="utf-8")
        shader = ShaderAsset.from_program(parse_shader_text(source.replace("transparent", mark)), uuid=str(uuid4()))
        rm.register_shader_asset("CookTorrancePBR", shader)
        path = tmp_path / "Pier.material"
        payload = {
            "uuid": str(uuid4()), "shader": "CookTorrancePBR", "shader_uuid": shader.uuid,
            "phase_marks": ["", mark],
        }
        path.write_text(json.dumps(payload), encoding="utf-8")
        asset = MaterialAsset.from_file(path)
        material = asset.material
        phase = material.get_phase(1)
        assert phase.phase_mark == mark and phase.phase == find_render_phase(mark)
        assert asset.save_to_file()
        assert json.loads(path.read_bytes())["phase_marks"] == ["", mark]
        phase.set_phase_mark("opaque")
        assert asset.reload()
        assert phase.phase_mark == mark and phase.phase == find_render_phase(mark)
        material.active_phase_mark = mark
        version = material.version
        for invalid in (mark + "b", mark + "c"):
            with pytest.raises(ValueError, match="31"):
                phase.set_phase_mark(invalid)
            with pytest.raises(ValueError, match="31"):
                material.add_phase(phase.shader, invalid)
            with pytest.raises(ValueError, match="31"):
                material.active_phase_mark = invalid
            path.write_text(json.dumps(dict(payload, phase_marks=["", invalid])), encoding="utf-8")
            assert not asset.reload()
            assert material.version == version
            assert material.active_phase_mark == phase.phase_mark == mark
            assert phase.phase == find_render_phase(mark)
    finally:
        configure_project_render_phases([""] * 48)
        DefaultResourceManager._reset_for_testing()


def test_material_reload_rejects_missing_dependencies_and_incomplete_phases() -> None:
    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    payload = {"uuid": str(uuid4()), "shader": "CookTorrancePBR"}
    material, _ = _parse_material_content(json.dumps(payload), name="Original")
    held = material.read()
    for invalid in (
        {"shader": "NoSuchShader"},
        {"textures": {"u_albedo_texture": "no-such-texture"}},
        {"phase_marks": ["not-registered"]},
    ):
        with pytest.raises(RuntimeError):
            _parse_material_content(json.dumps(payload | invalid), name="Broken")
        assert material.read().version_key == held.version_key
        assert material.name == "Original"
        assert material.default_phase().shader.uuid == held.get_phase(0).shader.uuid


def test_legacy_material_without_uuid_uses_one_identity_during_reload(tmp_path) -> None:
    from termin.default_assets.render.material_asset import MaterialAsset

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    path = tmp_path / "legacy.material"
    path.write_text('{"shader": "CookTorrancePBR"}', encoding="utf-8")
    asset = MaterialAsset.from_file(path)
    owner = asset.material
    assert asset.uuid == owner.uuid
    rm.register_material_asset("Legacy", asset)
    assert asset.reload()
    assert owner._same_record(asset.material)
    assert json.loads(path.read_text(encoding="utf-8"))["uuid"] == owner.uuid
    rm.clear_runtime_state()


def test_retired_catalog_entry_cannot_reload_into_a_reissued_uuid(tmp_path) -> None:
    from termin.default_assets.render.material_plugin import MaterialImportPlugin
    from termin.materials import TcMaterial

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    _register_stdlib_shader(rm, "CookTorrancePBR")
    uuid = str(uuid4())
    path = tmp_path / "retired.material"
    content = json.dumps({"uuid": uuid, "shader": "CookTorrancePBR"})
    path.write_text(content, encoding="utf-8")
    rm.register_file(MaterialImportPlugin().preload(str(path)))
    old = rm.get_material_by_uuid(uuid)
    assert not old.is_loaded
    removed = rm.unregister_runtime_asset_by_uuid("material", uuid)
    assert removed is not None
    replacement = TcMaterial.create("New", uuid)
    before = replacement.read()
    assert removed.material is None
    assert not removed.reload()
    assert not removed.load_from_content(content)
    assert replacement.read().version_key == before.version_key
    assert replacement.name == "New"
    assert not old.is_loaded
    rm.clear_runtime_state()
