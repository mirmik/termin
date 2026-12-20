"""Exercise saved assets without retaining any records from the importing process."""

import json
from pathlib import Path
import sys

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from glb_mesh_fixtures import make_panels
from termin.engine import SceneKey, SceneRole
from termin.glb_adapters.instantiator import instantiate_glb
from termin.graphics import TextureEncoding, tc_texture_ensure_loaded
from termin.player.project_authoring import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.prefab.persistence import PrefabPersistence
from termin.render import RENDER_PHASE_TRANSPARENT
from termin_assets import PluginPreLoader

STRIPE = np.array([[[255, 0, 0, 255], [0, 255, 0, 255]]], dtype=np.uint8)


def slots(scene):
    return scene.find_entity_by_name("Node2").get_tc_component("MeshRenderer").to_python()


def save(app, path, glb, prefab):
    rm = app.resource_manager
    make_panels(glb, pixels=STRIPE)
    plugin = rm.asset_type_plugins.get_import("glb")
    entry = rm.register_file(PluginPreLoader(plugin, rm).preload(str(glb)))
    asset = rm.get_asset_by_uuid(entry.uuid)
    assert asset.ensure_loaded()
    builder = SceneBuilder(app, path, scene_uuid="sheets")
    try:
        model = instantiate_glb(asset, scene=builder.scene)
        renderer = slots(builder.scene)
        sheet = renderer.materials[0]
        sheet.get_phase(1).set_phase_mark("transparent")
        sheet.set_params({"u_roughness": .75})
        # A regular .material reference and a hole can coexist with local copies.
        renderer.set_material_slot(3, rm.get_material("SolidPBR"))
        PrefabPersistence().save(model.entity, prefab)
        builder.save(overwrite=True)
    finally:
        app.scene_manager.close_scene(builder.key)


def check(app, scene, meta):
    renderer = slots(scene)
    source = app.resource_manager.get_material("CookTorrancePBR")
    solid = app.resource_manager.get_material("SolidPBR")
    # Resaving before resolving a lazy source must keep the original overrides.
    saved = renderer.serialize_data()["materials"]
    assert [ref.get("uuid") for ref in saved] == [source.uuid, source.uuid, None, solid.uuid]
    assert ["instance" in ref for ref in saved] == [True, True, False, False]

    # Resolve the geometry and shared source via the opaque submesh. The
    # nonblocking frame query must still resolve the other, transparent slot.
    opaque = renderer.get_material_for_submesh(1)
    assert renderer.phase_mask & RENDER_PHASE_TRANSPARENT
    sheet, default, gap, shared = renderer.materials
    assert not gap.is_valid and shared.uuid == solid.uuid
    assert len({sheet.uuid, default.uuid, source.uuid}) == 3
    assert sheet.name == "CookTorrancePBR_gltf_Sheet"
    assert default.name == "CookTorrancePBR_gltf_Default"
    assert renderer.get_material_for_slot(0).uuid == sheet.uuid
    assert opaque.uuid == default.uuid
    assert [(p.phase_mark, bool(p.state.cull)) for p in sheet.read_phases()] == [
        ("shadow", False), ("transparent", False),
    ]
    assert [(p.phase_mark, bool(p.state.cull)) for p in default.read_phases()] == [
        ("shadow", True), ("opaque", True),
    ]
    assert sheet.uniforms["u_roughness"] == .75
    assert default.uniforms["u_roughness"] == .25
    assert default.uniforms["u_metallic"] == .5
    variants = meta["resources"]["textures"]
    for uniform, encoding in (("u_albedo_texture", TextureEncoding.SRGB),
                              ("u_metallic_roughness_texture", TextureEncoding.LINEAR)):
        texture = default.textures[uniform]
        key = "0:srgb" if encoding == TextureEncoding.SRGB else "0:linear"
        assert texture.uuid == variants[key]
        assert tc_texture_ensure_loaded(texture)
        assert texture.encoding == encoding
        np.testing.assert_array_equal(texture.data, STRIPE)
    assert renderer.serialize_data()["materials"] == saved
    sheet.set_params({"u_roughness": .125}, cull=True)
    assert renderer.materials[0].uniforms["u_roughness"] == .125
    assert default.uniforms["u_roughness"] == .25
    assert source.get_phase(1).phase_mark == "opaque"
    assert all(p.state.cull for p in source.read_phases())


def check_package(root, path, glb):
    from termin.project_build.runtime_package.glb import collect_glb_sources
    from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
    from termin.project_build.runtime_package.textures import write_textures

    refs = collect_runtime_refs(json.loads(path.read_text(encoding="utf-8")))
    meta = json.loads(Path(f"{glb}.meta").read_text(encoding="utf-8"))
    variants = meta["resources"]["textures"]
    assert set(refs.textures) == set(variants.values())
    diagnostics, resources = [], []
    sources = collect_glb_sources(root, refs, diagnostics)
    package = root / "dist"
    write_textures(root, package, refs.textures, resources, diagnostics, sources.textures)
    assert not diagnostics
    assert len(resources) == 2
    for item in resources:
        spec = json.loads((package / item["path"]).read_text(encoding="utf-8"))
        assert item["uuid"] == variants["0:" + spec["import_settings"]["encoding"]]
        assert (package / spec["source_path"]).read_bytes() == sources.textures[item["uuid"]].data


def run(root, mode):
    project = root / "Sheets.terminproj"
    path = root / "Sheets.scene"
    glb = root / "panels.glb"
    prefab = root / "Panels.prefab"
    if mode == "package":
        check_package(root, path, glb)
        return
    if mode == "save":
        project.write_text('{"name": "Sheets", "version": 1}', encoding="utf-8")
    with open_authoring_project(project) as app:
        if mode == "save":
            save(app, path, glb, prefab)
            return
        meta = json.loads(Path(f"{glb}.meta").read_text(encoding="utf-8"))
        asset = app.resource_manager.get_asset_by_uuid(meta["uuid"])
        assert not asset.is_loaded
        if mode == "prefab":
            builder = SceneBuilder(app, path, scene_uuid="prefab-test")
            scene, key = builder.scene, builder.key
            PrefabPersistence().load(prefab, scene)
        else:
            key = SceneKey(str(path), SceneRole.AUTHORING)
            scene = app.scene_manager.load_scene(key, str(path))
        try:
            check(app, scene, meta)
            assert not asset.is_loaded
            if mode == "prefab":
                texture = slots(scene).materials[1].textures["u_albedo_texture"]
                changed = STRIPE[:, ::-1].copy()
                make_panels(glb, pixels=changed)
                assert asset.reload_with_spec(meta)
                np.testing.assert_array_equal(texture.data, changed)
        finally:
            app.scene_manager.close_scene(key)


if __name__ == "__main__":
    run(Path(sys.argv[1]), sys.argv[2])
