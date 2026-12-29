import hashlib
import shutil
import struct
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest

from termin.image import encode_png_rgba8
from termin.project import make_default_scene
from termin.project_build.runtime_package_exporter import (
    ENGINE_TEXT3D_SHADER_UUID,
    _builtin_pipeline_names,
    _default_pipeline_engine_shaders,
    _material_textures_to_json,
)
from termin.project_build.runtime_package.glb import collect_glb_sources
from termin.project_build.runtime_package.models import RuntimeRefs, ShaderSpec
from termin.project_build.runtime_package.mesh_binary import read_mesh_header
from termin.project_build.runtime_package.materials import _shader_source_identity
from termin.project_build.runtime_package.shaders import (
    ENGINE_MULTIVIEW_TONEMAP_SHADER_UUID,
    EngineShaderArtifact,
    artifact_path_text,
    compile_shader_stage,
    copy_prebuilt_engine_shader_artifacts,
    normalize_shader_targets,
    write_shader,
)
from termin.project_build.runtime_package.scene_refs import collect_runtime_refs
from termin.project_build.runtime_package.sprites import write_sprite_animation_clips, write_sprites
from termin.project_build.runtime_package.tiles import write_tile_assets
from termin.project_build.runtime_package.ui_documents import (
    stage_ui_documents_for_scene_analysis,
    write_ui_documents,
)

from desktop_runtime_packager_test_support import (
    full_runtime_package_exporter,
    mesh_scene,
    read_json,
    write_glb,
    write_json,
    write_project,
)


def _mesh_ref(uid: str, name: str = "Triangle") -> dict:
    return {"type": "uuid", "kind": "tc_mesh", "uuid": uid, "name": name}


@pytest.fixture
def pixel_png() -> bytes:
    return encode_png_rgba8(np.array([[[255, 0, 0, 255]]], dtype=np.uint8))


def _write_textured_glb(path: Path, image: str | bytes, mesh_uuid: str) -> None:
    vertices = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
    normals = struct.pack("<9f", *([0, 0, 1] * 3))
    uvs = struct.pack("<6f", 0, 0, 1, 0, 0, 1)
    binary = vertices + normals + uvs
    data = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": offset, "byteLength": size}
            for offset, size in ((0, 36), (36, 36), (72, 24))
        ],
        "accessors": [
            {"bufferView": i, "count": 3, "componentType": 5126, "type": kind}
            for i, kind in enumerate(("VEC3", "VEC3", "VEC2"))
        ],
        "meshes": [{"name": "Body", "primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "material": 0,
        }]}],
        "images": [{"uri": image}], "textures": [{"source": 0}],
        "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
    }
    resources = {"meshes": {"Body": mesh_uuid}}
    if isinstance(image, bytes):
        data["bufferViews"].append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(image)})
        binary += image
        data["buffers"][0]["byteLength"] = len(binary)
        data["images"] = [{"bufferView": 3, "mimeType": "image/png"}, {"uri": "Unused.png"}]
        data["samplers"] = [{"magFilter": 9728, "minFilter": 9984, "wrapS": 33071, "wrapT": 33071}]
        data["textures"] = [{"source": 0, "sampler": 0}, {"source": 1}]
        data["materials"][0]["normalTexture"] = {"index": 0}
        resources["textures"] = {"0:srgb": "ship-paint", "0:linear": "ship-normal", "1:srgb": "unused"}
    write_glb(path, data, binary)
    write_json(Path(f"{path}.meta"), {"uuid": "ship-model", "resources": resources})


def test_project_material_packages_glb_variants_without_its_mesh(tmp_path, export_project, pixel_png):
    from termin.project_build.runtime_package_validator import validate_runtime_package

    project = write_project(tmp_path)
    _write_textured_glb(project / "Ship.glb", pixel_png, "unused-body")
    write_json(project / "Paint.material", {
        "uuid": "ship-material", "shader": "CookTorrancePBR",
        "textures": {"u_albedo_texture": "ship-paint", "u_normal_texture": "ship-normal"},
    })
    result = export_project(project)
    assert not [d for d in result.diagnostics if d.level == "error"]
    package = result.package_dir.rename(tmp_path / "relocated")
    shutil.rmtree(project)
    assert not [d for d in validate_runtime_package(package) if d.level == "error"]
    resources = read_json(package / "manifest.json")["resources"]
    assert not [r for r in resources if r["type"] == "mesh"]
    textures = {r["uuid"]: r["path"] for r in resources if r["type"] == "texture"}
    assert set(textures) == {"ship-paint", "ship-normal"}
    material = read_json(package / "materials/ship-material.tmat.json")
    for slot, uid, encoding in (
        ("u_albedo_texture", "ship-paint", "srgb"),
        ("u_normal_texture", "ship-normal", "linear"),
    ):
        assert material["textures"][slot]["uuid"] == uid
        spec = read_json(package / textures[uid])
        assert spec["uuid"] == uid
        assert (package / spec["source_path"]).read_bytes() == pixel_png
        assert spec["import_settings"] == {
            "encoding": encoding, "flip_x": False, "flip_y": True, "transpose": False, "alpha_mode": "straight",
            "filter": "nearest", "mipmaps": True, "wrap": "clamp",
        }


def test_project_material_reports_missing_glb_texture_variant(tmp_path, export_project):
    project = write_project(tmp_path, {
        "uuid": "missing-texture-scene", "entities": [],
        "preview": {"type": "uuid", "kind": "texture", "uuid": "lost-uuid"},
    })
    write_json(project / "Lost.material", {
        "uuid": "lost-material", "shader": "CookTorrancePBR", "textures": {"u_albedo_texture": "lost-uuid"},
    })
    result = export_project(project)
    errors = {d.path: d.message for d in result.diagnostics if d.level == "error"}
    assert "Cannot resolve texture 'lost-uuid'" in errors["Lost.material"]
    assert "no project texture source" in errors["textures/lost-uuid.texture.json"]


def test_resource_include_selects_just_one_glb_variant(tmp_path, export_project, pixel_png):
    project = write_project(tmp_path)
    write_json(project / "Paint.resources.json", {"textures": {"Normal": "ship-normal"}})
    _write_textured_glb(project / "Ship.glb", pixel_png, "unused-body")
    result = export_project(project, resource_includes=["Paint.resources.json"])
    assert not [d for d in result.diagnostics if d.level == "error"]
    resources = read_json(result.manifest_path)["resources"]
    assert [r["uuid"] for r in resources if r["type"] == "texture"] == ["ship-normal"]


def test_glb_texture_reference_rejects_ambiguous_children(tmp_path: Path) -> None:
    for name in ("Glider", "Ship"):
        _write_textured_glb(tmp_path / f"{name}.glb", b"unread", f"{name}-mesh")
    diagnostics = []
    sources = collect_glb_sources(tmp_path, RuntimeRefs(textures={"ship-paint": "Paint"}), diagnostics)
    assert not sources.textures
    [error] = diagnostics
    assert error.level == "error" and "Duplicate GLB texture UUID 'ship-paint'" in error.message
    assert "Glider.glb:0:srgb" in error.message and "Ship.glb:0:srgb" in error.message


def test_package_collects_glb_mesh_and_external_texture_without_editor(tmp_path, export_project, pixel_png):
    uid = "package-glb-body"
    project = write_project(tmp_path, mesh_scene(mesh=_mesh_ref(uid, "Ship_Body")))
    (project / "Models").mkdir()
    paint = project / "Paint 1.png"
    paint.write_bytes(pixel_png)
    _write_textured_glb(project / "Models/Ship.glb", "../Paint%201.png", uid)
    result = export_project(project)
    assert not [d for d in result.diagnostics if d.level == "error"]
    with (result.package_dir / "meshes" / f"{uid}.tmesh").open("rb") as stream:
        mesh = read_mesh_header(stream)
    assert mesh["vertex_count"] == 3 and mesh["uuid"] == uid
    manifest = read_json(result.manifest_path)
    [texture] = [r for r in manifest["resources"] if r["type"] == "texture"]
    spec = read_json(result.package_dir / texture["path"])
    assert (result.package_dir / spec["source_path"]).read_bytes() == paint.read_bytes()
    assert spec["import_settings"]["encoding"] == "srgb"
    assert spec["import_settings"]["wrap"] == "repeat"
    assert not Path(f"{paint}.meta").exists()


def test_mesh_export_preserves_storage_order_skinning_and_material_slots(tmp_path: Path) -> None:
    from termin.mesh import TcAttribType, TcMesh, TcSubmesh, TcVertexLayout
    from termin.project_build.runtime_package.meshes import write_meshes

    layout = TcVertexLayout.skinned()
    assert layout.add("wind", 1, TcAttribType.FLOAT32, 7)
    assert layout.add("color", 4, TcAttribType.FLOAT32, 6)
    layout.use_shader_input_locations = 1
    vertices = np.zeros((6, layout.stride // 4), dtype=np.float32)
    vertices[:, 12:16] = [3, 5, 0, 0]
    vertices[:, 16:20] = [0.125, 0.875, 0, 0]
    vertices[:, 20] = np.linspace(-0.2, 0.8, 6)
    indices = np.array([0, 1, 2, 0, 2, 1], dtype=np.uint32)
    parts = [
        TcSubmesh(first_index=0, index_count=3, material_slot=1, name="Left"),
        TcSubmesh(first_index=3, index_count=3, vertex_offset=3, material_slot=5, name="Right"),
    ]
    mesh = TcMesh.from_interleaved_with_submeshes(
        vertices.ravel(), 6, indices, layout, parts, "Rig", "mesh-export-rig",
    )
    resources, diagnostics = [], []
    write_meshes(tmp_path, tmp_path, {mesh.uuid: "Rig"}, resources, diagnostics, "strict")
    assert not diagnostics
    [entry] = resources
    with (tmp_path / entry["path"]).open("rb") as stream:
        header = read_mesh_header(stream)
        assert header["use_shader_input_locations"]
        assert [a["name"] for a in header["layout"]][-4:] == ["joints", "weights", "wind", "color"]
        assert [a["location"] for a in header["layout"]][-2:] == [7, 6]
        assert header["submeshes"][1]["vertex_offset"] == 3
        assert header["submeshes"][1]["material_slot"] == 5
        assert stream.read() == vertices.astype("<f4").tobytes() + indices.astype("<u4").tobytes()


def test_mesh_export_preserves_morph_arrays(tmp_path: Path) -> None:
    from termin.mesh import TcMesh, TcVertexLayout
    from termin.project_build.runtime_package.mesh_binary import write_mesh
    from termin.project_build.runtime_package.meshes import mesh_to_spec

    vertices = np.zeros(24, dtype=np.float32)
    indices = np.arange(3, dtype=np.uint32)
    weights = np.array([-.25, .75], dtype=np.float32)
    positions = np.arange(18, dtype=np.float32).reshape(2, 3, 3)
    normals = positions * -0.125
    mesh = TcMesh.from_interleaved_with_submeshes(
        vertices, 3, indices, TcVertexLayout.pos_normal_uv(), [], "Face", "mesh-export-face",
        morph_positions=positions, morph_normals=normals, morph_weights=weights,
    )
    path = tmp_path / "face.tmesh"
    write_mesh(path, mesh_to_spec(mesh))
    with path.open("rb") as stream:
        assert read_mesh_header(stream)["morph_target_count"] == 2
        assert stream.read() == b"".join(
            data.astype(data.dtype.newbyteorder("<")).tobytes()
            for data in (vertices, indices, weights, positions, normals)
        )
    path.write_bytes(path.read_bytes()[:-4])
    with path.open("rb") as stream, pytest.raises(ValueError, match="payload size"):
        read_mesh_header(stream)


def test_mesh_writer_checks_indices_after_applying_vertex_offset(tmp_path: Path) -> None:
    from termin.project_build.runtime_package.mesh_binary import write_mesh
    from termin.project_build.runtime_package.meshes import fallback_mesh_spec

    spec = fallback_mesh_spec("offset-mesh", "Offset")
    spec["indices"] = [1, 2, 3]
    path = tmp_path / "offset.tmesh"
    for offset in (0, -2):
        spec["submeshes"][0]["vertex_offset"] = offset
        with pytest.raises(ValueError, match="out-of-range vertex index"):
            write_mesh(path, spec)
        assert not path.exists()
    spec["submeshes"][0]["vertex_offset"] = -1
    write_mesh(path, spec)
    assert path.is_file()


@pytest.mark.parametrize(("uri", "reason"), [("Paint.png", "Paint.png"), ("../outside.png", "inside the project")])
def test_glb_rejects_missing_or_external_images(tmp_path, uri, reason):
    project = tmp_path / "Game"
    project.mkdir()
    _write_textured_glb(project / "Ship.glb", uri, "body")
    diagnostics = []
    sources = collect_glb_sources(project, RuntimeRefs(meshes={"body": "Body"}), diagnostics)
    assert not sources.meshes and not sources.textures
    [error] = diagnostics
    assert error.level == "error" and error.path == "Ship.glb"
    assert reason in error.message


def _write_sprite(project, uid, x, texture="atlas"):
    path = project / f"{uid}.sprite"
    write_json(path, {
        "format": "termin.sprite", "version": 1, "texture": texture,
        "region": [x, 0, 16, 16], "source_size": [32, 16],
    })
    write_json(Path(f"{path}.meta"), {"uuid": uid})


def test_sprite_asset_ref_and_texture_are_exported_together(tmp_path: Path) -> None:
    project = tmp_path / "SpriteGame"
    package = tmp_path / "package"
    _write_sprite(project / "Assets", "hero", 0, texture={"uuid": "texture-uuid", "name": "atlas"})
    refs = collect_runtime_refs({"components": [{"type": "SpriteRenderer2D", "data": {
        "sprite": {"type": "uuid", "kind": "sprite_asset", "role": "sprite", "uuid": "hero"},
    }}]})
    assert refs.sprites == {"hero": "hero"}
    resources, diagnostics = [], []
    write_sprites(project, package, refs.sprites, refs.textures, resources, diagnostics)

    assert not diagnostics
    assert refs.textures == {"texture-uuid": "atlas"}
    assert resources == [{"type": "sprite_asset", "uuid": "hero", "name": "hero", "path": "sprites/hero.sprite.json"}]
    assert read_json(package / resources[0]["path"])["texture"]["uuid"] == "texture-uuid"


def test_sprite_animation_clip_collects_unique_frame_dependencies(tmp_path: Path) -> None:
    project = tmp_path / "project"
    package = tmp_path / "package"
    source = project / "walk.spriteclip"
    frames = [
        {"sprite": "right", "duration": 0.1, "event": "step"},
        {"sprite": "left", "duration": 0.2},
        {"sprite": "right", "duration": 0.3},
    ]
    write_json(source, {"format": "termin.sprite-animation", "version": 1, "frames": frames})
    write_json(Path(f"{source}.meta"), {"uuid": "walk"})
    refs = collect_runtime_refs({
        "components": [{"type": "SpriteAnimator2D", "data": {
            "clip": {"type": "uuid", "kind": "sprite_animation_clip", "uuid": "walk"},
        }}],
    })
    assert refs.sprite_animation_clips == {"walk": "walk"}
    resources = []
    diagnostics = []
    write_sprite_animation_clips(project, package, refs.sprite_animation_clips, refs.sprites, resources, diagnostics)
    assert diagnostics == []
    assert refs.sprites == {"right": "right", "left": "left"}
    assert resources[0]["type"] == "sprite_animation_clip"
    assert read_json(package / resources[0]["path"])["frames"] == frames

    # The second frame is required even if it shares the first frame's atlas.
    _write_sprite(project, "right", 0)
    write_sprites(project, package, refs.sprites, refs.textures, resources, diagnostics)
    assert len(diagnostics) == 1
    assert diagnostics[0].level == "error" and "'left'" in diagnostics[0].message
    _write_sprite(project, "left", 16)
    diagnostics.clear()
    resources.clear()
    write_sprites(project, package, refs.sprites, refs.textures, resources, diagnostics)
    assert diagnostics == []
    assert {entry["uuid"] for entry in resources} == {"left", "right"}
    assert refs.textures == {"atlas": "atlas"}


def test_tile_map_packages_its_palette_sprite_and_texture_closure(tmp_path: Path) -> None:
    project = tmp_path / "project"
    package = tmp_path / "package"
    refs = collect_runtime_refs({
        "components": [{"type": "TileMapRenderer2D", "data": {
            "tilemap": {"type": "uuid", "kind": "tile_map_asset", "uuid": "level"},
        }}],
    })
    assert refs.tile_maps == {"level": "level"}

    tileset = {
        "format": "termin.tileset", "version": 1,
        "tiles": [
            {"id": "ground", "sprite": {"type": "uuid", "kind": "sprite_asset", "uuid": "sprite-a"},
             "collision": {"shape": "box"}},
            {"id": "unused", "sprite": {"type": "uuid", "kind": "sprite_asset", "uuid": "sprite-b"}},
        ],
    }
    tile_map = {
        "format": "termin.tilemap", "version": 1,
        "tileset": {"type": "uuid", "kind": "tile_set_asset", "uuid": "palette"},
        "cell_size": [1, 1],
        "layers": [{"name": "Ground", "sorting_layer": 0, "order_in_layer": 0, "visible": True, "chunks": [{
            "x": -1, "y": 0, "cells": [{"x": 15, "y": 0, "tile": "ground", "rotation": 2, "flip_x": True}],
        }]}],
    }
    for source, uuid, payload in (
        (project / "Level.tilemap", "level", tile_map), (project / "Palette.tileset", "palette", tileset),
    ):
        write_json(source, payload)
        write_json(Path(f"{source}.meta"), {"uuid": uuid})
    _write_sprite(project, "sprite-a", 0)
    _write_sprite(project, "sprite-b", 16)

    resources = []
    diagnostics = []
    write_tile_assets(project, package, refs.tile_maps, refs.sprites, resources, diagnostics)
    write_sprites(project, package, refs.sprites, refs.textures, resources, diagnostics)
    assert diagnostics == []
    assert {resource["uuid"]: resource["type"] for resource in resources} == {
        "level": "tile_map_asset", "palette": "tile_set_asset", "sprite-a": "sprite_asset", "sprite-b": "sprite_asset",
    }
    assert refs.textures == {"atlas": "atlas"}
    assert read_json(package / "tiles" / "level.tilemap") == tile_map
    assert read_json(package / "tiles" / "palette.tileset") == tileset

    tile_map["layers"][0]["chunks"][0]["cells"][0]["tile"] = "missing"
    write_json(project / "Level.tilemap", tile_map)
    resources.clear()
    write_tile_assets(project, package, refs.tile_maps, refs.sprites, resources, diagnostics)
    assert {resource["uuid"] for resource in resources} == {"palette"}
    assert len(diagnostics) == 1
    assert diagnostics[0].level == "error"
    assert "unknown tile IDs" in diagnostics[0].message and "missing" in diagnostics[0].message


def test_native_ui_document_ref_is_compiled_for_runtime(tmp_path: Path) -> None:
    project = tmp_path / "UiGame"
    package = tmp_path / "package"
    uuid_value = "native-ui-uuid"
    source = project / "UI" / "hud.uiscript"
    source.parent.mkdir(parents=True)
    source.write_text("""uiscript: 2
root:
  type: termin.gui.ScrollArea
  name: hud
  horizontal_scroll: false
  children:
    - type: termin.gui.GridLayout
      columns: [{policy: stretch}]
      rows: [{policy: stretch}]
      children:
        - {type: termin.gui.Panel, row: 0, column: 0, background_color: [0.1, 0.2, 0.3, 1]}
""", encoding="utf-8")
    write_json(Path(f"{source}.meta"), {"uuid": uuid_value})
    refs = collect_runtime_refs({
        "ui_layout": {"type": "uuid", "kind": "ui_document", "uuid": uuid_value, "name": "hud"},
    })
    assert refs.ui_documents == {uuid_value: "hud"}
    resources, diagnostics = [], []
    write_ui_documents(project, package, refs.ui_documents, resources, diagnostics)
    assert not diagnostics
    assert resources == [{
        "type": "ui_document", "uuid": uuid_value, "name": "hud", "path": f"ui/{uuid_value}.ui-document.json",
    }]
    payload = read_json(package / resources[0]["path"])
    assert payload["ui_document_asset"] == 1
    assert payload["uuid"] == uuid_value
    assert payload["type_dependencies"] == [
        "termin.gui.ScrollArea",
        "termin.gui.GridLayout",
        "termin.gui.Panel",
    ]
    assert payload["recipe"]["uiscript"] == 2
    from termin.gui_native import UiDocumentAsset

    assert not UiDocumentAsset.from_uuid(uuid_value).valid
    temporary = stage_ui_documents_for_scene_analysis(package, resources, diagnostics)
    try:
        assert not diagnostics
        assert len(temporary) == 1 and temporary[0].valid
        assert UiDocumentAsset.from_uuid(uuid_value).valid
    finally:
        for asset in temporary:
            assert asset.remove()
    assert not UiDocumentAsset.from_uuid(uuid_value).valid


def test_runtime_material_texture_export_records_builtin_placeholders() -> None:
    material = SimpleNamespace(texture_sources={}, textures={
        "u_albedo_texture": SimpleNamespace(name="__white_1x1__", uuid="white-uuid", is_valid=True),
        "u_normal_texture": SimpleNamespace(name="__normal_1x1__", uuid="normal-uuid", is_valid=True),
    })
    assert _material_textures_to_json(material) == {
        "u_albedo_texture": {"kind": "builtin", "name": "white"},
        "u_normal_texture": {"kind": "builtin", "name": "normal"},
    }


def test_default_pipeline_exports_world_text_shader() -> None:
    shader_uuids = {shader.uuid for shader in _default_pipeline_engine_shaders()}

    assert ENGINE_TEXT3D_SHADER_UUID in shader_uuids
    assert ENGINE_MULTIVIEW_TONEMAP_SHADER_UUID in shader_uuids


def test_builtin_shader_program_artifact_stages_match_material_parser() -> None:
    from termin.materials import parse_shader_text

    source_root = Path(__file__).resolve().parents[3] / "graphics/termin-graphics/resources/builtin_shaders"
    catalog = read_json(source_root / "engine-shader-catalog.json")
    program_entries = [entry for entry in catalog["shaders"] if entry["language"] == "shader"]
    assert program_entries
    for entry in program_entries:
        program = parse_shader_text((source_root / entry["program"]["path"]).read_text(encoding="utf-8"))
        assert len(program.phases) == 1
        for stage_name, artifact_stage in entry["artifact_stages"].items():
            assert (source_root / artifact_stage["path"]).read_text(encoding="utf-8") == program.phases[0].stages[
                stage_name
            ].source


def test_prebuilt_engine_shader_artifacts_are_verified_and_copied(
    tmp_path: Path,
) -> None:
    root = tmp_path / "prebuilt"
    catalog_path = root / "builtin_shaders/engine-shader-catalog.json"
    write_json(catalog_path, {"version": 1, "shaders": []})
    relative_artifact = "shaders/webgpu/engine-example.vert.wgsl"
    artifact = root / relative_artifact
    artifact.parent.mkdir(parents=True)
    artifact.write_text("@vertex fn main() {}", encoding="utf-8")
    layout = Path(f"{artifact}.layout.json")
    write_json(layout, {"version": 3, "target": "webgpu", "stage": "vertex", "resources": []})
    manifest = {
        "schema_version": 1,
        "catalog": "builtin_shaders/engine-shader-catalog.json",
        "catalog_sha256": hashlib.sha256(catalog_path.read_bytes()).hexdigest(),
        "targets": ["webgpu"],
        "artifacts": [
            {
                "uuid": "engine-example",
                "target": "webgpu",
                "stage": "vertex",
                "path": relative_artifact,
                "sha256": hashlib.sha256(artifact.read_bytes()).hexdigest(),
                "layout": f"{relative_artifact}.layout.json",
                "layout_sha256": hashlib.sha256(layout.read_bytes()).hexdigest(),
            }
        ],
    }
    write_json(root / "builtin-shader-artifacts.json", manifest)
    package = tmp_path / "package"
    shaders = [EngineShaderArtifact(uuid="engine-example", name="Example", language="slang", vertex_source="source")]

    with pytest.raises(FileNotFoundError, match="manifest does not exist"):
        copy_prebuilt_engine_shader_artifacts(package, tmp_path / "missing-root", shaders, ("webgpu",))

    copy_prebuilt_engine_shader_artifacts(package, root, shaders, ("webgpu",))

    copied = package / relative_artifact
    assert copied.read_bytes() == artifact.read_bytes()
    assert Path(f"{copied}.layout.json").read_bytes() == layout.read_bytes()

    artifact.write_text("corrupted", encoding="utf-8")
    with pytest.raises(ValueError, match="hash does not match"):
        copy_prebuilt_engine_shader_artifacts(tmp_path / "invalid-package", root, shaders, ("webgpu",))

    manifest["schema_version"] = 99
    write_json(root / "builtin-shader-artifacts.json", manifest)
    with pytest.raises(ValueError, match="requires schema version 1"):
        copy_prebuilt_engine_shader_artifacts(tmp_path / "incompatible-package", root, shaders, ("webgpu",))


def test_shader_artifact_cache_hits_and_source_changes_invalidate(
    tmp_path, monkeypatch, fake_shader_compiler, shader_compiler_calls,
):
    builtin_root = tmp_path / "builtin-shaders"
    builtin_root.mkdir()
    builtin_source = builtin_root / "termin_prelude.slang"
    builtin_source.write_text("builtin-first", encoding="utf-8")
    monkeypatch.setenv("TGFX2_BUILTIN_SHADER_ROOT", str(builtin_root))
    source = tmp_path / "shader.slang"
    source.write_text("first", encoding="utf-8")

    def compile_stage(name):
        output = tmp_path / f"{name}.spv"
        compile_shader_stage(
            fake_shader_compiler, "slang", "vulkan", "vertex", source, output, "cache-test",
            artifact_cache_dir=tmp_path / "cache",
        )
        return output.read_bytes(), read_json(Path(f"{output}.layout.json"))

    original = compile_stage("first")
    assert len(shader_compiler_calls) == 1
    assert compile_stage("restored") == original
    assert len(shader_compiler_calls) == 1
    builtin_source.write_text("builtin-second", encoding="utf-8")
    compile_stage("new-builtin")
    assert len(shader_compiler_calls) == 2
    source.write_text("second", encoding="utf-8")
    compile_stage("new-source")
    assert len(shader_compiler_calls) == 3


def test_collect_runtime_refs_accepts_explicit_mesh_material_metadata() -> None:
    diagnostics = []

    refs = collect_runtime_refs({"components": [
        {"mesh_ref": {"uuid": "typed-mesh", "name": "Typed Mesh", "type": "uuid", "kind": "tc_mesh"}},
        {"material_ref": {"uuid": "typed-material", "name": "Typed Material", "type": "uuid", "role": "material"}},
    ]}, diagnostics)
    assert refs.meshes == {"typed-mesh": "Typed Mesh"}
    assert refs.materials == {"typed-material": "Typed Material"}
    assert diagnostics == []


def test_collect_runtime_refs_accepts_default_scene_contract() -> None:
    diagnostics = []

    refs = collect_runtime_refs(make_default_scene()["scene"], diagnostics)

    assert refs.meshes == {
        "00000000-0000-0000-0003-000000000001": "Cube",
        "00000000-0000-0000-0003-000000000003": "Plane",
    }
    assert refs.materials == {
        "00000000-0001-0000-0001-000000000001": "CookTorrancePBR",
    }
    assert diagnostics == []


def test_builtin_pipeline_names_include_future_builtin_without_uuid() -> None:
    scene = {"extensions": {"render_mount": {"render_target_configs": [
        {"pipeline_name": "Default"},
        {"pipeline_name": "FutureBuiltin"},
        {"pipeline_name": "Authored", "pipeline_uuid": "authored-pipeline-uuid"},
    ]}}}
    assert _builtin_pipeline_names(scene) == {"Default", "FutureBuiltin"}


def test_surface_producer_shader_is_metadata_only(tmp_path: Path) -> None:
    resources: list[dict[str, str]] = []
    shader = ShaderSpec(
        uuid="surface-producer",
        name="Surface Producer",
        source_path="Materials/Surface.shader",
        vertex_source="",
        fragment_source="TerminSurface evaluate_surface() {}",
        language="slang",
        surface_producer={
            "contract_id": "game.surface",
            "contract_version": 1,
            "surface_type_name": "TerminSurface",
            "evaluator_entry": "evaluate_surface",
            "evaluator_source": "TerminSurface evaluate_surface() {}",
            "source_identity": "evaluator:v1",
        },
        surface_interface_identity="interface:v1",
        source_identity="sha256:producer",
        artifact_role="surface_producer",
    )

    spec = write_shader(tmp_path, resources, [], shader, compiler=None, requested_targets=("vulkan", "opengl", "d3d11"))
    assert "artifacts" not in spec
    assert spec["artifact_role"] == "surface_producer"
    assert spec["surface_contract"] == {
        "id": "game.surface",
        "version": 1,
        "interface_source_identity": "interface:v1",
    }
    assert resources == [{
        "type": "shader", "uuid": "surface-producer", "path": "shaders/surface-producer.shader.json",
    }]
    assert not list(tmp_path.rglob("*.spv"))
    assert not list(tmp_path.rglob("*.cso"))


def test_composed_shader_identity_tracks_every_source_dependency() -> None:
    shader = SimpleNamespace(
        language="slang",
        vertex_entry="vertex_main",
        fragment_entry="fragment_main",
        geometry_entry="",
        vertex_source="// vertex-provider:v1",
        fragment_source=(
            '// interface:v1\n// evaluator:v1\n// consumer:v1\n[shader("fragment")] void fragment_main() {}'
        ),
        geometry_source="",
    )

    original = _shader_source_identity(shader, surface_interface_identity="interface:v1")
    assert _shader_source_identity(shader, surface_interface_identity="interface:v2") != original
    for dependency in ("evaluator", "consumer"):
        changed = shader.fragment_source.replace(f"{dependency}:v1", f"{dependency}:v2")
        variant = SimpleNamespace(**{**vars(shader), "fragment_source": changed})
        assert _shader_source_identity(variant, surface_interface_identity="interface:v1") != original, dependency


@pytest.mark.parametrize("with_vertex", [True, False], ids=["surface", "fragment-only"])
def test_pipeline_variant_compiles_only_present_stages_for_all_targets(tmp_path, fake_shader_compiler, with_vertex):
    shader = ShaderSpec(
        uuid="shv_variant",
        name="PipelineVariant",
        source_path="runtime-registry",
        vertex_source='[shader("vertex")] void vertex_main() {}' if with_vertex else "",
        fragment_source=(
            "// interface:project-v1\n// evaluator:project-v1\n// consumer:gbuffer-v1\n"
            '[shader("fragment")] void fragment_main() {}'
        ),
        language="slang",
        vertex_entry="vertex_main",
        fragment_entry="fragment_main",
        source_identity="sha256:variant",
        artifact_role="pipeline_variant",
        register_in_runtime=False,
    )
    resources = []
    targets = ("vulkan", "opengl", "d3d11", "webgpu")
    spec = write_shader(tmp_path, resources, [], shader, fake_shader_compiler, targets)

    assert not resources
    if not with_vertex:
        assert "vertex_source_path" not in spec and "vertex_entry" not in spec
        assert not list(tmp_path.rglob("shv_variant.vert.*"))
    stages = {"vertex", "fragment"} if with_vertex else {"fragment"}
    assert set(spec["artifacts"]) == set(targets)
    for target, artifacts in spec["artifacts"].items():
        assert set(artifacts) == stages, target
        for stage, artifact in artifacts.items():
            assert (tmp_path / artifact).read_bytes() == f"ARTIFACT-{target}-{stage}".encode("ascii")
            if target == "webgpu":
                suffix = {"vertex": "vert", "fragment": "frag"}[stage]
                assert artifact == f"shaders/webgpu/shv_variant.{suffix}.wgsl"
                layout = read_json(tmp_path / f"{artifact}.layout.json")
                assert (layout["version"], layout["target"], layout["stage"]) == (3, target, stage)


def test_constrained_gl_shader_targets_have_distinct_package_paths() -> None:
    assert normalize_shader_targets(["OpenGL330", "webgl2"]) == ("opengl330", "webgl2")
    assert artifact_path_text("shader-uuid", "opengl330", "vertex", "vert") == "shaders/opengl330/shader-uuid.vert.glsl"
    assert artifact_path_text("shader-uuid", "webgl2", "fragment", "frag") == "shaders/webgl2/shader-uuid.frag.glsl"


@full_runtime_package_exporter
def test_strict_runtime_export_accepts_default_scene_resources(tmp_path, export_project):
    result = export_project(write_project(tmp_path, make_default_scene()))
    assert not [d for d in result.diagnostics if d.level == "error"]
    assert (result.package_dir / "meshes" / "00000000-0000-0000-0003-000000000001.tmesh").exists()
    assert (result.package_dir / "meshes" / "00000000-0000-0000-0003-000000000003.tmesh").exists()
    assert (result.package_dir / "materials" / "00000000-0001-0000-0001-000000000001.tmat.json").exists()


def test_collect_runtime_refs_accepts_canonical_pipeline_template_mount() -> None:
    template = {"uuid": "compiled-pipeline-uuid", "name": "Main Pipeline"}
    refs = collect_runtime_refs({"extensions": {"render_mount": {"pipeline_templates": [template]}}})
    assert refs.pipelines == {"compiled-pipeline-uuid": "Main Pipeline"}


def test_collect_runtime_refs_rejects_legacy_mesh_material_inference() -> None:
    diagnostics = []
    refs = collect_runtime_refs({"components": [
        {"mesh": {"uuid": "field-mesh", "name": "Field Mesh", "type": "uuid"}},
        {"resource_ref": {"uuid": "name-material", "name": "Name Material", "type": "uuid"}},
    ]}, diagnostics)
    assert refs.meshes == {}
    assert refs.materials == {}
    assert len(diagnostics) == 2
    for diagnostic, reason, field, kind, role in (
        (diagnostics[0], "legacy field name", "$.components[0].mesh", "tc_mesh", "mesh"),
        (diagnostics[1], "legacy resource name", "$.components[1].resource_ref", "tc_material", "material"),
    ):
        assert (diagnostic.level, diagnostic.path) == ("error", "scene.json")
        assert reason in diagnostic.message and field in diagnostic.message
        assert f"kind='{kind}'" in diagnostic.message and f"role='{role}'" in diagnostic.message


@pytest.fixture
def missing_resources_project(tmp_path):
    project = tmp_path / "Game"
    scene = mesh_scene(
        mesh=_mesh_ref("mesh-uuid"),
        material={"type": "uuid", "kind": "tc_material", "uuid": "material-uuid", "name": "Triangle Material"},
    )
    write_json(project / "Scenes/Main.scene", {"version": "1.0", "scene": scene, "editor": {"ignored": True}})
    return project


@full_runtime_package_exporter
def test_export_runtime_package_writes_runtime_contract(missing_resources_project, export_project):
    result = export_project(
        missing_resources_project, entry_scene=Path("Scenes/Main.scene"), resource_policy="dev_smoke",
    )
    scene = read_json(result.scene_path)
    assert scene["uuid"] == "scene-uuid"
    assert "scene" not in scene and "editor" not in scene

    manifest = read_json(result.manifest_path)
    assert manifest["version"] == 4
    assert manifest["entry_scene"] == "Scenes/Main.scene"
    assert manifest["world_controller"] is None
    assert manifest["entity_classification"] == {"layer_names": [""] * 64, "flag_names": [""] * 64}
    assert manifest["scenes"] == [{"identity": "Scenes/Main.scene", "path": "scenes/Scenes/Main.scene.json"}]
    assert "shader_artifact_root" not in manifest
    assert manifest["resources"] == [
        {"type": "shader", "uuid": "termin-runtime-default-color",
         "path": "shaders/termin-runtime-default-color.shader.json"},
        {"type": "mesh", "uuid": "mesh-uuid", "name": "Triangle", "path": "meshes/mesh-uuid.tmesh"},
        {"type": "material", "uuid": "material-uuid", "name": "Triangle Material",
         "path": "materials/material-uuid.tmat.json"},
    ]
    for resource in manifest["resources"]:
        assert (result.package_dir / resource["path"]).is_file()
    assert all(d["level"] == "warning" for d in manifest["diagnostics"])
    for kind in ("mesh", "material"):
        assert any(f"used fallback {kind}" in d["message"] for d in manifest["diagnostics"])


@full_runtime_package_exporter
def test_export_runtime_package_reports_missing_resources_as_errors_by_default(
    missing_resources_project, export_project,
):
    result = export_project(missing_resources_project, entry_scene="Scenes/Main.scene")
    expected = {"meshes/mesh-uuid.tmesh", "materials/material-uuid.tmat.json"}
    errors = [d for d in result.diagnostics if d.level == "error"]
    assert sorted(d.path for d in errors) == sorted(expected)
    assert all("resource_policy=dev_smoke" in d.message for d in errors)
    for path in expected:
        assert not (result.package_dir / path).exists()
    resources = read_json(result.manifest_path)["resources"]
    assert {"mesh-uuid", "material-uuid"}.isdisjoint(r["uuid"] for r in resources)


@full_runtime_package_exporter
def test_export_runtime_package_emits_multi_scene_closure(tmp_path, export_project):
    project = tmp_path / "Game"
    controller = {"module": "game", "type": "game.ProjectDirector"}
    write_json(project / "project_settings/project.json", {"world_controller": controller})

    # All three supported source layouts must project to ordinary scene files.
    roots = {"Scenes/Main.scene": "main", "Scenes/Menu.scene": "menu", "Scenes/Intro.scene": "intro"}
    for identity, name in roots.items():
        scene = mesh_scene(mesh=_mesh_ref(f"{name}-mesh", f"{name} Mesh"))
        scene["uuid"] = f"{name}-scene"
        scene["entities"][0].update(name="Section", children=[{"name": "Deck"}])
        write_json(project / identity, {
            "main": {"version": "1.0", "scene": scene},
            "menu": {"scenes": [scene]},
            "intro": scene,
        }[name])

    result = export_project(
        project, entry_scene=project / "Scenes/Main.scene", scenes=[project / identity for identity in roots],
        output_dir=tmp_path / "bundle/package", resource_policy="dev_smoke",
    )
    shutil.rmtree(project)
    manifest = read_json(result.manifest_path)
    assert manifest["entry_scene"] == "Scenes/Main.scene"
    assert manifest["world_controller"] == controller
    assert manifest["scenes"] == [
        {"identity": identity, "path": f"scenes/{identity}.json"} for identity in sorted(roots)
    ]
    assert result.scene_paths.keys() == roots.keys()
    assert result.scene_path == result.scene_paths["Scenes/Main.scene"]
    mesh_ids = {r["uuid"] for r in manifest["resources"] if r["type"] == "mesh"}
    for identity, name in roots.items():
        scene = read_json(result.scene_paths[identity])
        assert scene["uuid"] == f"{name}-scene"
        [section] = scene["entities"]
        assert section["name"] == "Section" and section["children"][0]["name"] == "Deck"
        assert f"{name}-mesh" in mesh_ids
        assert (result.package_dir / f"meshes/{name}-mesh.tmesh").is_file()


@full_runtime_package_exporter
def test_export_runtime_package_includes_project_material_assets(tmp_path, export_project, pixel_png):
    project = write_project(tmp_path)
    texture = project / "Textures/Highlight.png"
    texture.parent.mkdir()
    texture.write_bytes(pixel_png)
    write_json(Path(f"{texture}.meta"), {"uuid": "dynamic-highlight-texture"})
    target = {"kind": "render_target", "target": "Waves", "channel": "color"}
    write_json(project / "Materials/Highlight.material", {
        "uuid": "dynamic-highlight-material", "shader": "CookTorrancePBR",
        "uniforms": {"u_color": [1.0, 0.9, 0.1, 1.0]},
        "textures": {"u_albedo_texture": "dynamic-highlight-texture"},
        "texture_refs": {"u_normal_texture": target},
    })

    result = export_project(project, resource_policy="dev_smoke")
    resources = read_json(result.manifest_path)["resources"]
    material_path = "materials/dynamic-highlight-material.tmat.json"
    texture_path = "textures/dynamic-highlight-texture.texture.json"
    for kind, path in (("material", material_path), ("texture", texture_path)):
        assert {"type": kind, "uuid": f"dynamic-highlight-{kind}", "name": "Highlight", "path": path} in resources
    material = read_json(result.package_dir / material_path)
    assert material["textures"]["u_albedo_texture"]["uuid"] == "dynamic-highlight-texture"
    assert material["textures"]["u_normal_texture"] == target
    assert (result.package_dir / "textures/dynamic-highlight-texture.png").read_bytes() == pixel_png


def _write_triangle_obj(project: Path) -> Path:
    """Return the metadata path so each case can supply its own contents."""
    path = project / "Models/Triangle.obj"
    path.parent.mkdir(parents=True)
    path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    return Path(f"{path}.meta")


@full_runtime_package_exporter
def test_export_runtime_package_reads_standalone_mesh_asset_by_meta_uuid(tmp_path, export_project):
    mesh_uuid = "standalone-mesh-uuid"
    # If the source stem matched the reference, a failed UUID lookup could still resolve the OBJ.
    project = write_project(tmp_path, mesh_scene(mesh=_mesh_ref(mesh_uuid, "Renamed")))
    metadata = _write_triangle_obj(project)
    write_json(metadata, {
        "uuid": mesh_uuid, "scale": 1.0, "axis_x": "x", "axis_y": "y", "axis_z": "z", "flip_uv_v": False,
    })
    result = export_project(project)
    assert not [d for d in result.diagnostics if d.level == "error"]
    with (result.package_dir / f"meshes/{mesh_uuid}.tmesh").open("rb") as stream:
        mesh_data = read_mesh_header(stream)
        stream.seek(mesh_data["stride"] * mesh_data["vertex_count"], 1)
        assert stream.read() == struct.pack("<3I", 0, 1, 2)
    assert mesh_data["uuid"] == mesh_uuid
    assert mesh_data["name"] == "Renamed"
    assert mesh_data["vertex_count"] == mesh_data["index_count"] == 3
    attributes = {a["name"] for a in mesh_data["layout"]}
    assert {"position", "normal", "uv"} <= attributes and "color" not in attributes


@full_runtime_package_exporter
def test_export_runtime_package_reports_malformed_mesh_meta_before_dev_smoke_fallback(
    tmp_path, export_project,
):
    mesh_uuid = "broken-meta-mesh-uuid"
    project = write_project(tmp_path, mesh_scene(mesh=_mesh_ref(mesh_uuid)))
    metadata = _write_triangle_obj(project)
    metadata.write_text("{", encoding="utf-8")
    result = export_project(project, resource_policy="dev_smoke")
    path = f"meshes/{mesh_uuid}.tmesh"
    assert (result.package_dir / path).is_file()
    events = [
        d for d in result.diagnostics
        if d.path == "Models/Triangle.obj.meta" or d.path == path
    ]
    assert events[0].path == "Models/Triangle.obj.meta"
    assert "failed to inspect mesh metadata" in events[0].message
    assert any(d.path == path and "used fallback mesh" in d.message for d in events[1:])
