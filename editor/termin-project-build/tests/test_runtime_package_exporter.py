import hashlib
import json
import shutil
import struct
from pathlib import Path
from types import SimpleNamespace

import pytest

from termin.project import make_default_scene
from termin.project_build import export_runtime_package
from termin.project_build.runtime_package_exporter import (
    ENGINE_TEXT3D_SHADER_UUID,
    _builtin_pipeline_names,
    _default_pipeline_engine_shaders,
    _material_textures_to_json,
)
from termin.project_build.runtime_package.models import ShaderSpec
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

full_runtime_package_exporter = pytest.mark.full(
    reason="runtime package export/build scenarios spawn shader compiler subprocesses"
)


def _write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")


def _write_counting_shader_compiler(tmp_path: Path) -> tuple[Path, Path]:
    compiler = tmp_path / "counting_termin_shaderc.py"
    calls = tmp_path / "shaderc-calls.txt"
    compiler.write_text(
        "#!/usr/bin/env python3\n"
        "import json, pathlib, sys\n"
        f"calls = pathlib.Path({str(calls)!r})\n"
        "out = pathlib.Path(sys.argv[sys.argv.index('--output') + 1])\n"
        "target = sys.argv[sys.argv.index('--target') + 1]\n"
        "stage = sys.argv[sys.argv.index('--stage') + 1]\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        "out.write_text('compiled-' + target, encoding='utf-8')\n"
        "layout = {'version': 3 if target == 'webgpu' else 1, 'target': target, 'stage': stage, 'resources': []}\n"
        "pathlib.Path(str(out) + '.layout.json').write_text(json.dumps(layout), encoding='utf-8')\n"
        "with calls.open('a', encoding='utf-8') as stream: stream.write('call\\n')\n",
        encoding="utf-8",
    )
    compiler.chmod(0o755)
    return compiler, calls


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
        binary += b"\x00" * (-len(binary) % 4)
        data["images"] = [{"bufferView": 3, "mimeType": "image/png"}, {"uri": "Unused.png"}]
        data["samplers"] = [{"magFilter": 9728, "minFilter": 9984, "wrapS": 33071, "wrapT": 33071}]
        data["textures"] = [{"source": 0, "sampler": 0}, {"source": 1}]
        data["materials"][0]["normalTexture"] = {"index": 0}
        resources["textures"] = {"0:srgb": "ship-paint", "0:linear": "ship-normal", "1:srgb": "unused"}
    header = json.dumps(data).encode()
    header += b" " * (-len(header) % 4)
    path.write_bytes(
        struct.pack("<4sIIII", b"glTF", 2, 28 + len(header) + len(binary), len(header), 0x4E4F534A)
        + header + struct.pack("<II", len(binary), 0x004E4942) + binary
    )
    _write_json(Path(f"{path}.meta"), {"uuid": "ship-model", "resources": resources})


def test_project_material_packages_glb_variants_without_its_mesh(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    import numpy as np
    from termin.image import encode_png_rgba8
    from termin.project_build.runtime_package_validator import validate_runtime_package

    project = tmp_path / "Game"
    project.mkdir()
    pixels = encode_png_rgba8(np.array([[[255, 0, 0, 255]]], dtype=np.uint8))
    _write_textured_glb(project / "Ship.glb", pixels, "unused-body")
    _write_json(project / "Main.scene", {"uuid": "scene-without-ship", "entities": []})
    _write_json(project / "Paint.material", {
        "uuid": "ship-material", "shader": "CookTorrancePBR",
        "textures": {"u_albedo_texture": "ship-paint", "u_normal_texture": "ship-normal"},
    })
    result = export_runtime_package(project, "Main.scene", project / "dist", shader_compiler=fake_shader_compiler)
    assert not [d for d in result.diagnostics if d.level == "error"]
    package = result.package_dir.rename(tmp_path / "relocated")
    shutil.rmtree(project)
    assert not [d for d in validate_runtime_package(package) if d.level == "error"]
    resources = json.loads((package / "manifest.json").read_text())["resources"]
    assert not [r for r in resources if r["type"] == "mesh"]
    textures = {r["uuid"]: r["path"] for r in resources if r["type"] == "texture"}
    assert set(textures) == {"ship-paint", "ship-normal"}
    material = json.loads((package / "materials/ship-material.tmat.json").read_text())
    for slot, uid, encoding in (
        ("u_albedo_texture", "ship-paint", "srgb"),
        ("u_normal_texture", "ship-normal", "linear"),
    ):
        assert material["textures"][slot]["uuid"] == uid
        spec = json.loads((package / textures[uid]).read_text())
        assert spec["uuid"] == uid
        assert (package / spec["source_path"]).read_bytes() == pixels
        assert spec["import_settings"] == {
            "encoding": encoding, "flip_x": False, "flip_y": True, "transpose": False, "alpha_mode": "straight",
            "filter": "nearest", "mipmaps": True, "wrap": "clamp",
        }


def test_project_material_reports_missing_glb_texture_variant(tmp_path: Path, fake_shader_compiler: Path) -> None:
    project = tmp_path / "Game"
    _write_json(project / "Main.scene", {
        "uuid": "missing-texture-scene", "entities": [],
        "preview": {"type": "uuid", "kind": "texture", "uuid": "lost-uuid"},
    })
    _write_json(project / "Lost.material", {
        "uuid": "lost-material", "shader": "CookTorrancePBR", "textures": {"u_albedo_texture": "lost-uuid"},
    })
    result = export_runtime_package(project, "Main.scene", project / "dist", shader_compiler=fake_shader_compiler)
    errors = {d.path: d.message for d in result.diagnostics if d.level == "error"}
    assert "Cannot resolve texture 'lost-uuid'" in errors["Lost.material"]
    assert "no project texture source" in errors["textures/lost-uuid.texture.json"]


def test_resource_include_selects_just_one_glb_variant(tmp_path: Path, fake_shader_compiler: Path) -> None:
    import numpy as np
    from termin.image import encode_png_rgba8

    project = tmp_path / "Game"
    _write_json(project / "Main.scene", {"uuid": "include-scene", "entities": []})
    _write_json(project / "Paint.resources.json", {"textures": {"Normal": "ship-normal"}})
    _write_textured_glb(project / "Ship.glb", encode_png_rgba8(np.zeros((1, 1, 4), dtype=np.uint8)), "unused-body")
    result = export_runtime_package(
        project, "Main.scene", project / "dist", shader_compiler=fake_shader_compiler,
        resource_includes=["Paint.resources.json"],
    )
    assert not [d for d in result.diagnostics if d.level == "error"]
    resources = json.loads(result.manifest_path.read_text())["resources"]
    assert [r["uuid"] for r in resources if r["type"] == "texture"] == ["ship-normal"]


def test_glb_texture_reference_rejects_ambiguous_children(tmp_path: Path) -> None:
    from termin.project_build.runtime_package.glb import collect_glb_sources
    from termin.project_build.runtime_package.models import RuntimeRefs

    for name in ("Glider", "Ship"):
        _write_textured_glb(tmp_path / f"{name}.glb", b"unread", f"{name}-mesh")
    diagnostics = []
    sources = collect_glb_sources(tmp_path, RuntimeRefs(textures={"ship-paint": "Paint"}), diagnostics)
    assert not sources.textures
    [error] = diagnostics
    assert error.level == "error" and "Duplicate GLB texture UUID 'ship-paint'" in error.message
    assert "Glider.glb:0:srgb" in error.message and "Ship.glb:0:srgb" in error.message


def test_package_collects_glb_mesh_and_external_texture_without_editor(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    import numpy as np
    from termin.image import encode_png_rgba8

    project = tmp_path / "Game"
    models = project / "Models"
    models.mkdir(parents=True)
    paint = project / "Paint 1.png"
    paint.write_bytes(encode_png_rgba8(np.array([[[255, 0, 0, 255]]], dtype=np.uint8)))
    uid = "package-glb-body"
    _write_textured_glb(models / "Ship.glb", "../Paint%201.png", uid)
    _write_json(project / "Main.scene", {"uuid": "ship-scene", "entities": [{
        "uuid": "ship", "components": [{"type": "MeshComponent", "data": {
            "mesh": {"type": "uuid", "kind": "tc_mesh", "uuid": uid, "name": "Ship_Body"},
        }}],
    }]})
    result = export_runtime_package(project, "Main.scene", project / "dist", shader_compiler=fake_shader_compiler)
    assert not [d for d in result.diagnostics if d.level == "error"]
    with (result.package_dir / "meshes" / f"{uid}.tmesh").open("rb") as stream:
        mesh = read_mesh_header(stream)
    assert mesh["vertex_count"] == 3 and mesh["uuid"] == uid
    manifest = json.loads(result.manifest_path.read_text())
    [texture] = [r for r in manifest["resources"] if r["type"] == "texture"]
    spec = json.loads((result.package_dir / texture["path"]).read_text())
    assert (result.package_dir / spec["source_path"]).read_bytes() == paint.read_bytes()
    assert spec["import_settings"]["encoding"] == "srgb"
    assert spec["import_settings"]["wrap"] == "repeat"
    assert not Path(f"{paint}.meta").exists()


def test_mesh_export_preserves_storage_order_skinning_and_material_slots(tmp_path: Path) -> None:
    import numpy as np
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
    import numpy as np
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


def test_glb_dependency_diagnostics_do_not_use_a_live_mesh_to_mask_missing_files(tmp_path: Path) -> None:
    from termin.project_build.runtime_package.glb import collect_glb_sources
    from termin.project_build.runtime_package.models import RuntimeRefs

    project = tmp_path / "Game"
    project.mkdir()
    for uri, reason in (("Paint.png", "Paint.png"), ("../outside.png", "inside the project")):
        _write_textured_glb(project / "Ship.glb", uri, "body")
        diagnostics = []
        sources = collect_glb_sources(project, RuntimeRefs(meshes={"body": "Body"}), diagnostics)
        assert not sources.meshes and not sources.textures
        assert len(diagnostics) == 1
        assert diagnostics[0].level == "error" and diagnostics[0].path == "Ship.glb"
        assert reason in diagnostics[0].message


def test_sprite_asset_ref_and_texture_are_exported_together(tmp_path: Path) -> None:
    project = tmp_path / "SpriteGame"
    package = tmp_path / "package"
    sprite_uuid = "sprite-uuid"
    texture_uuid = "texture-uuid"
    sprite_path = project / "Assets" / "hero.sprite"
    _write_json(
        sprite_path,
        {
            "format": "termin.sprite",
            "version": 1,
            "texture": {"uuid": texture_uuid, "name": "atlas"},
            "region": [4, 8, 16, 24],
            "source_size": [64, 64],
            "pivot": [0.5, 0.0],
            "pixels_per_unit": 16.0,
            "sampling": "nearest",
        },
    )
    _write_json(Path(f"{sprite_path}.meta"), {"uuid": sprite_uuid})
    refs = collect_runtime_refs(
        {
            "components": [
                {
                    "type": "SpriteRenderer2D",
                    "data": {
                        "sprite": {
                            "type": "uuid",
                            "kind": "sprite_asset",
                            "role": "sprite",
                            "uuid": sprite_uuid,
                        }
                    },
                }
            ]
        }
    )
    assert refs.sprites == {sprite_uuid: sprite_uuid}

    resources: list[dict[str, str]] = []
    diagnostics = []
    write_sprites(
        project,
        package,
        refs.sprites,
        refs.textures,
        resources,
        diagnostics,
    )

    assert diagnostics == []
    assert refs.textures == {texture_uuid: "atlas"}
    assert resources == [
        {
            "type": "sprite_asset",
            "uuid": sprite_uuid,
            "name": sprite_uuid,
            "path": f"sprites/{sprite_uuid}.sprite.json",
        }
    ]
    packaged = json.loads((package / "sprites" / f"{sprite_uuid}.sprite.json").read_text(encoding="utf-8"))
    assert packaged["texture"]["uuid"] == texture_uuid


def test_sprite_animation_clip_collects_unique_frame_dependencies(tmp_path: Path) -> None:
    project = tmp_path / "project"
    package = tmp_path / "package"
    source = project / "walk.spriteclip"
    frames = [
        {"sprite": "right", "duration": 0.1, "event": "step"},
        {"sprite": "left", "duration": 0.2},
        {"sprite": "right", "duration": 0.3},
    ]
    _write_json(source, {"format": "termin.sprite-animation", "version": 1, "frames": frames})
    _write_json(Path(f"{source}.meta"), {"uuid": "walk"})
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
    assert json.loads((package / resources[0]["path"]).read_text())["frames"] == frames

    # Independently authored frames share an atlas. Each sprite is required even
    # when it is only referenced by a clip and appears after the initial frame.
    def add_frame(sprite: str, x: int) -> None:
        path = project / f"{sprite}.sprite"
        _write_json(path, {
            "format": "termin.sprite", "version": 1, "texture": "atlas",
            "region": [x, 0, 16, 16], "source_size": [32, 16],
        })
        _write_json(Path(f"{path}.meta"), {"uuid": sprite})

    add_frame("right", 0)
    write_sprites(project, package, refs.sprites, refs.textures, resources, diagnostics)
    assert len(diagnostics) == 1
    assert diagnostics[0].level == "error" and "'left'" in diagnostics[0].message
    add_frame("left", 16)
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
        _write_json(source, payload)
        _write_json(Path(f"{source}.meta"), {"uuid": uuid})
    for uuid, x in (("sprite-a", 0), ("sprite-b", 16)):
        source = project / f"{uuid}.sprite"
        _write_json(source, {
            "format": "termin.sprite", "version": 1, "texture": "atlas",
            "region": [x, 0, 16, 16], "source_size": [32, 16],
        })
        _write_json(Path(f"{source}.meta"), {"uuid": uuid})

    resources = []
    diagnostics = []
    write_tile_assets(project, package, refs.tile_maps, refs.sprites, resources, diagnostics)
    write_sprites(project, package, refs.sprites, refs.textures, resources, diagnostics)
    assert diagnostics == []
    assert {resource["uuid"]: resource["type"] for resource in resources} == {
        "level": "tile_map_asset", "palette": "tile_set_asset", "sprite-a": "sprite_asset", "sprite-b": "sprite_asset",
    }
    assert refs.textures == {"atlas": "atlas"}
    assert json.loads((package / "tiles" / "level.tilemap").read_text()) == tile_map
    assert json.loads((package / "tiles" / "palette.tileset").read_text()) == tileset

    tile_map["layers"][0]["chunks"][0]["cells"][0]["tile"] = "missing"
    _write_json(project / "Level.tilemap", tile_map)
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
    source.write_text(
        "uiscript: 2\n"
        "root:\n"
        "  type: termin.gui.ScrollArea\n"
        "  name: hud\n"
        "  horizontal_scroll: false\n"
        "  children:\n"
        "    - type: termin.gui.GridLayout\n"
        "      columns:\n"
        "        - policy: stretch\n"
        "      rows:\n"
        "        - policy: stretch\n"
        "      children:\n"
        "        - type: termin.gui.Panel\n"
        "          row: 0\n"
        "          column: 0\n"
        "          background_color: [0.1, 0.2, 0.3, 1]\n",
        encoding="utf-8",
    )
    _write_json(Path(f"{source}.meta"), {"uuid": uuid_value})
    refs = collect_runtime_refs(
        {
            "ui_layout": {
                "type": "uuid",
                "kind": "ui_document",
                "uuid": uuid_value,
                "name": "hud",
            }
        }
    )
    assert refs.ui_documents == {uuid_value: "hud"}

    resources: list[dict[str, str]] = []
    diagnostics = []
    write_ui_documents(
        project,
        package,
        refs.ui_documents,
        resources,
        diagnostics,
    )

    assert diagnostics == []
    assert resources == [
        {
            "type": "ui_document",
            "uuid": uuid_value,
            "name": "hud",
            "path": f"ui/{uuid_value}.ui-document.json",
        }
    ]
    payload = json.loads((package / "ui" / f"{uuid_value}.ui-document.json").read_text(encoding="utf-8"))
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
    temporary = stage_ui_documents_for_scene_analysis(
        package,
        resources,
        diagnostics,
    )
    assert diagnostics == []
    assert len(temporary) == 1
    assert temporary[0].valid
    assert UiDocumentAsset.from_uuid(uuid_value).valid
    assert temporary[0].remove()
    assert not UiDocumentAsset.from_uuid(uuid_value).valid


def _write_fake_player_runtime_distributions(site_packages: Path) -> None:
    distributions: dict[str, tuple[dict[str, str], list[str]]] = {
        "termin-player": ({"termin/player/__init__.py": "VALUE = 'player seed'\n"}, ["termin-mcp"]),
        "termin-mcp": ({"termin/mcp/__init__.py": "VALUE = 'mcp seed'\n"}, []),
        "termin-nanobind": ({"termin_nanobind/__init__.py": "VALUE = 'nanobind seed'\n"}, []),
        "termin-base": ({"termin/base/__init__.py": "VALUE = 'runtime seed'\n"}, []),
        "termin-assets": ({"termin_assets_seed/__init__.py": "VALUE = 'assets seed'\n"}, []),
        "termin-default-assets": ({"termin/default_assets/__init__.py": "VALUE = 'default assets seed'\n"}, []),
        "termin-stdlib": (
            {
                "termin/stdlib/__init__.py": "VALUE = 'stdlib seed'\n",
                "termin/stdlib/resources/materials/BlinnPhong.material": "{}\n",
            },
            [],
        ),
        "termin-prefab": ({"termin/prefab_seed/__init__.py": "VALUE = 'prefab seed'\n"}, []),
        "termin-glb": ({"termin/glb/__init__.py": "VALUE = 'glb seed'\n"}, ["termin-skeleton", "termin-animation"]),
        "termin-tween": ({"termin/tween/__init__.py": "VALUE = 'tween seed'\n"}, []),
        "termin-components-tween": ({"termin/tween_components/__init__.py": "VALUE = 'tween components seed'\n"}, []),
        "termin-components-kinematic": (
            {
                "termin/kinematic/__init__.py": "VALUE = 'kinematic seed'\n",
                "termin/kinematic/kinematic_components.py": "VALUE = 'kinematic components seed'\n",
                "termin_kinematic_component_specs/__init__.py": "COMPONENT_SPECS = ()\n",
            },
            ["termin-scene", "termin-inspect", "termin-robotics"],
        ),
        "termin-audio": ({"termin/audio/__init__.py": "VALUE = 'audio seed'\n"}, []),
        "termin-voxels": ({"termin/voxels/__init__.py": "VALUE = 'voxels seed'\n"}, []),
        "termin-components-voxels": ({"termin/voxel_components/__init__.py": "VALUE = 'voxel components seed'\n"}, []),
        "termin-components-physics": (
            {"termin/physics_components/__init__.py": "VALUE = 'physics components seed'\n"},
            [],
        ),
        "termin-components-ui": (
            {"termin/ui_components/__init__.py": "VALUE = 'ui components seed'\n"},
            ["termin-gui-native"],
        ),
        "termin-gui-native": (
            {"termin/gui_native/__init__.py": "VALUE = 'native ui dependency'\n"},
            [],
        ),
        "termin-materials": ({"termin/materials/__init__.py": "VALUE = 'materials seed'\n"}, []),
        "termin-shader-runtime": (
            {
                "termin/shader_tools.py": "VALUE = 'shader tools seed'\n",
                "termin/shader_runtime.py": "VALUE = 'shader runtime seed'\n",
            },
            [],
        ),
        "termin-render-passes": ({"termin/render_passes/__init__.py": "VALUE = 'render passes seed'\n"}, []),
        "termin-modules": ({"termin_modules/__init__.py": "VALUE = 'modules seed'\n"}, []),
        "termin-project": ({"termin/project/__init__.py": "VALUE = 'project seed'\n"}, []),
        "termin-project-modules": (
            {"termin/project_modules/__init__.py": "VALUE = 'project modules seed'\n"},
            ["termin-engine", "termin-project", "termin-modules"],
        ),
        "termin-scene": ({"termin/scene/__init__.py": "VALUE = 'scene seed'\n"}, []),
        "termin-display": (
            {
                "termin/display/__init__.py": "VALUE = 'display seed'\n",
                "termin/viewport/__init__.py": "VALUE = 'viewport seed'\n",
            },
            ["termin-image", "optional-extra; extra == 'debug'"],
        ),
        "termin-engine": ({"termin/engine/__init__.py": "VALUE = 'engine seed'\n"}, []),
        "termin-render": ({"termin/render/__init__.py": "VALUE = 'render seed'\n"}, []),
        "termin-components-render": (
            {"termin/render_components/__init__.py": "VALUE = 'render components seed'\n"},
            [],
        ),
        "termin-input": ({"termin/input/__init__.py": "VALUE = 'input seed'\n"}, []),
        "termin-inspect": ({"termin/inspect/__init__.py": "VALUE = 'inspect seed'\n"}, []),
        "termin-collision": ({"termin/collision/__init__.py": "VALUE = 'collision seed'\n"}, []),
        "termin-physics": ({"termin/physics/__init__.py": "VALUE = 'physics seed'\n"}, []),
        "termin-robotics": ({"termin/robotics/__init__.py": "VALUE = 'robotics seed'\n"}, []),
        "termin-physics-fem": ({"termin/physics_fem/__init__.py": "VALUE = 'physics fem seed'\n"}, ["termin-qopt"]),
        "termin-navmesh": ({"termin/navmesh/__init__.py": "VALUE = 'navmesh seed'\n"}, []),
        "termin-lighting": ({"termin/lighting/__init__.py": "VALUE = 'lighting seed'\n"}, []),
        "termin-mesh": ({"termin/mesh/__init__.py": "VALUE = 'mesh seed'\n"}, []),
        "termin-graphics-core": (
            {"termin/graphics/__init__.py": "VALUE = 'graphics seed'\n"},
            [],
        ),
        "numpy": ({"numpy/__init__.py": "VALUE = 'numpy seed'\n"}, []),
        "termin-image": ({"termin/image/__init__.py": "VALUE = 'image seed'\n"}, []),
        "scipy": ({"scipy/__init__.py": "VALUE = 'scipy dependency'\n"}, []),
        "termin-qopt": ({"termin/fem/__init__.py": "VALUE = 'qopt fem seed'\n"}, ["scipy"]),
        "termin-skeleton": ({"termin/skeleton/__init__.py": "VALUE = 'skeleton seed'\n"}, []),
        "termin-animation": ({"termin/animation/__init__.py": "VALUE = 'animation seed'\n"}, []),
        "optional-extra": ({"optional_extra/__init__.py": "VALUE = 'optional extra'\n"}, []),
        "termin-build-tools": ({"termin_build/__init__.py": "VALUE = 'build tools'\n"}, ["setuptools"]),
    }
    for distribution, (files, requires) in distributions.items():
        _write_fake_distribution(site_packages, distribution, files, requires=requires)


def _write_fake_desktop_sdk(tmp_path: Path) -> Path:
    sdk = tmp_path / "fake-sdk"
    bin_dir = sdk / "bin"
    lib_dir = sdk / "lib"
    python_home = lib_dir / "python3.10"
    site_packages = python_home / "site-packages"
    python_overlay = lib_dir / "python"
    share_dir = sdk / "share" / "termin" / "builtin_shaders"

    bin_dir.mkdir(parents=True)
    lib_dir.mkdir(parents=True)
    site_packages.mkdir(parents=True)
    share_dir.mkdir(parents=True)

    player = bin_dir / "termin_player"
    player.write_text("#!/bin/sh\n", encoding="utf-8")
    player.chmod(0o755)
    (lib_dir / "libpython3.10.so").write_bytes(b"python")
    (lib_dir / "libtermin_base.so").write_bytes(b"termin")
    (python_home / "os.py").write_text("", encoding="utf-8")
    (site_packages / "termin").mkdir()
    (site_packages / "termin" / "__init__.py").write_text("", encoding="utf-8")
    _write_fake_player_runtime_distributions(site_packages)
    (python_overlay / "termin" / "player").mkdir(parents=True)
    (python_overlay / "termin" / "__init__.py").write_text("", encoding="utf-8")
    (python_overlay / "termin" / "player" / "__main__.py").write_text(
        "# fresh player overlay\n",
        encoding="utf-8",
    )
    (share_dir / "termin_prelude.slang").write_text("// prelude\n", encoding="utf-8")
    return sdk


def test_legacy_app_build_entrypoints_do_not_shadow_sdk_manifest() -> None:
    repo_root = Path(__file__).resolve().parents[2]
    app_root = repo_root / "termin-app"
    cpp_cmake = (repo_root / "termin-app" / "cpp" / "CMakeLists.txt").read_text(encoding="utf-8")

    assert not (app_root / "CMakeLists.txt").exists()
    assert not (app_root / "build.sh").exists()
    assert not (app_root / "build.ps1").exists()
    assert "termin-physics-fem" not in cpp_cmake
    assert "TERMIN_SDK_PYTHON_PACKAGE_DIRS" not in cpp_cmake
    assert "../termin-assets/termin_assets" not in cpp_cmake
    assert "../termin-nodegraph/python/termin.nodegraph" not in cpp_cmake


def _write_fake_windows_desktop_sdk(tmp_path: Path) -> Path:
    sdk = tmp_path / "fake-windows-sdk"
    bin_dir = sdk / "bin"
    lib_dir = sdk / "lib"
    python_lib = sdk / "python" / "Lib"
    python_dlls = sdk / "python" / "DLLs"
    site_packages = python_lib / "site-packages"
    python_overlay = lib_dir / "python"
    share_dir = sdk / "share" / "termin" / "builtin_shaders"

    bin_dir.mkdir(parents=True)
    lib_dir.mkdir(parents=True)
    site_packages.mkdir(parents=True)
    python_dlls.mkdir(parents=True)
    share_dir.mkdir(parents=True)

    (bin_dir / "termin_player.exe").write_bytes(b"player")
    (bin_dir / "termin_base.dll").write_bytes(b"termin")
    (bin_dir / "python312.dll").write_bytes(b"python")
    (sdk / "python" / "python.exe").write_bytes(b"python cli")
    (sdk / "python" / "python312.dll").write_bytes(b"python")
    (python_lib / "os.py").write_text("", encoding="utf-8")
    (python_dlls / "_ctypes.pyd").write_bytes(b"ctypes extension")
    (python_dlls / "libffi-8.dll").write_bytes(b"libffi")
    (site_packages / "termin").mkdir()
    (site_packages / "termin" / "__init__.py").write_text("", encoding="utf-8")
    _write_fake_player_runtime_distributions(site_packages)
    (python_overlay / "termin" / "player").mkdir(parents=True)
    (python_overlay / "termin" / "__init__.py").write_text("", encoding="utf-8")
    (python_overlay / "termin" / "player" / "__main__.py").write_text(
        "# fresh player overlay\n",
        encoding="utf-8",
    )
    (share_dir / "termin_prelude.slang").write_text("// prelude\n", encoding="utf-8")
    return sdk


def _write_fake_distribution(
    site_packages: Path,
    distribution: str,
    files: dict[str, str],
    requires: list[str] | None = None,
    version: str = "1.0",
) -> None:
    normalized = distribution.replace("-", "_")
    dist_info = site_packages / f"{normalized}-{version}.dist-info"
    dist_info.mkdir(parents=True)
    metadata_lines = [
        "Metadata-Version: 2.1",
        f"Name: {distribution}",
        f"Version: {version}",
    ]
    for requirement in requires or []:
        metadata_lines.append(f"Requires-Dist: {requirement}")
    (dist_info / "METADATA").write_text("\n".join(metadata_lines) + "\n", encoding="utf-8")

    record_paths: list[str] = []
    for rel_path, text in files.items():
        path = site_packages / rel_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        record_paths.append(rel_path)
    record_paths.append(f"{dist_info.name}/METADATA")
    record_paths.append(f"{dist_info.name}/RECORD")
    (dist_info / "RECORD").write_text(
        "".join(f"{path},,\n" for path in record_paths),
        encoding="utf-8",
    )


def _write_target_marking_shader_compiler(tmp_path: Path) -> Path:
    compiler = tmp_path / "fake_target_termin_shaderc.py"
    calls_path = tmp_path / "target_shaderc_calls.jsonl"
    compiler.write_text(
        "#!/usr/bin/env python3\n"
        "import json, pathlib, sys\n"
        f"calls = pathlib.Path({str(calls_path)!r})\n"
        "out = pathlib.Path(sys.argv[sys.argv.index('--output') + 1])\n"
        "target = sys.argv[sys.argv.index('--target') + 1]\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        "out.write_bytes(('ARTIFACT-' + target).encode('ascii'))\n"
        "with calls.open('a', encoding='utf-8') as f:\n"
        "    f.write(json.dumps(sys.argv[1:]) + '\\n')\n",
        encoding="utf-8",
    )
    compiler.chmod(0o755)
    return compiler


def test_runtime_material_texture_export_records_builtin_placeholders() -> None:
    class FakeTexture:
        def __init__(self, name: str, uuid: str) -> None:
            self.name = name
            self.uuid = uuid
            self.is_valid = True

    class FakeMaterial:
        texture_sources = {}
        textures = {
            "u_albedo_texture": FakeTexture("__white_1x1__", "white-uuid"),
            "u_normal_texture": FakeTexture("__normal_1x1__", "normal-uuid"),
        }

    assert _material_textures_to_json(FakeMaterial()) == {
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
    catalog = json.loads((source_root / "engine-shader-catalog.json").read_text(encoding="utf-8"))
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
    catalog_path.parent.mkdir(parents=True)
    catalog_path.write_text('{"version": 1, "shaders": []}\n', encoding="utf-8")
    relative_artifact = "shaders/webgpu/engine-example.vert.wgsl"
    artifact = root / relative_artifact
    artifact.parent.mkdir(parents=True)
    artifact.write_text("@vertex fn main() {}", encoding="utf-8")
    layout = Path(f"{artifact}.layout.json")
    layout.write_text(
        json.dumps(
            {
                "version": 3,
                "target": "webgpu",
                "stage": "vertex",
                "resources": [],
            }
        ),
        encoding="utf-8",
    )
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
    _write_json(root / "builtin-shader-artifacts.json", manifest)
    package = tmp_path / "package"
    shaders = [
        EngineShaderArtifact(
            uuid="engine-example",
            name="Example",
            language="slang",
            vertex_source="source",
        )
    ]

    with pytest.raises(FileNotFoundError, match="manifest does not exist"):
        copy_prebuilt_engine_shader_artifacts(
            tmp_path / "missing-package",
            tmp_path / "missing-root",
            shaders,
            ("webgpu",),
        )

    copy_prebuilt_engine_shader_artifacts(package, root, shaders, ("webgpu",))

    copied = package / relative_artifact
    assert copied.read_bytes() == artifact.read_bytes()
    assert Path(f"{copied}.layout.json").read_bytes() == layout.read_bytes()

    artifact.write_text("corrupted", encoding="utf-8")
    with pytest.raises(ValueError, match="hash does not match"):
        copy_prebuilt_engine_shader_artifacts(tmp_path / "invalid-package", root, shaders, ("webgpu",))

    manifest["schema_version"] = 99
    _write_json(root / "builtin-shader-artifacts.json", manifest)
    with pytest.raises(ValueError, match="requires schema version 1"):
        copy_prebuilt_engine_shader_artifacts(tmp_path / "incompatible-package", root, shaders, ("webgpu",))


def test_shader_artifact_cache_hits_and_source_changes_invalidate(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    compiler, calls = _write_counting_shader_compiler(tmp_path)
    builtin_root = tmp_path / "builtin-shaders"
    builtin_root.mkdir()
    builtin_source = builtin_root / "termin_prelude.slang"
    builtin_source.write_text("builtin-first", encoding="utf-8")
    monkeypatch.setenv("TGFX2_BUILTIN_SHADER_ROOT", str(builtin_root))
    source = tmp_path / "shader.slang"
    source.write_text("first", encoding="utf-8")
    cache = tmp_path / "cache"
    output = tmp_path / "one.spv"

    compile_shader_stage(
        compiler,
        "slang",
        "vulkan",
        "vertex",
        source,
        output,
        "cache-test",
        artifact_cache_dir=cache,
    )
    output.unlink()
    Path(f"{output}.layout.json").unlink()
    compile_shader_stage(
        compiler,
        "slang",
        "vulkan",
        "vertex",
        source,
        output,
        "cache-test",
        artifact_cache_dir=cache,
    )
    builtin_source.write_text("builtin-second", encoding="utf-8")
    compile_shader_stage(
        compiler,
        "slang",
        "vulkan",
        "vertex",
        source,
        tmp_path / "two.spv",
        "cache-test",
        artifact_cache_dir=cache,
    )
    source.write_text("second", encoding="utf-8")
    compile_shader_stage(
        compiler,
        "slang",
        "vulkan",
        "vertex",
        source,
        tmp_path / "three.spv",
        "cache-test",
        artifact_cache_dir=cache,
    )

    assert calls.read_text(encoding="utf-8").splitlines() == ["call", "call", "call"]
    output_text = capsys.readouterr().out
    assert "[ShaderArtifact] compiling" in output_text
    assert "[ShaderArtifact] cache hit" in output_text


def test_collect_runtime_refs_accepts_explicit_mesh_material_metadata() -> None:
    diagnostics = []

    refs = collect_runtime_refs(
        {
            "components": [
                {
                    "mesh_ref": {
                        "uuid": "typed-mesh",
                        "name": "Typed Mesh",
                        "type": "uuid",
                        "kind": "tc_mesh",
                    },
                },
                {
                    "material_ref": {
                        "uuid": "typed-material",
                        "name": "Typed Material",
                        "type": "uuid",
                        "role": "material",
                    },
                },
            ],
        },
        diagnostics,
    )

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
    scene = {
        "extensions": {
            "render_mount": {
                "render_target_configs": [
                    {"pipeline_name": "Default"},
                    {"pipeline_name": "FutureBuiltin"},
                    {
                        "pipeline_name": "Authored",
                        "pipeline_uuid": "authored-pipeline-uuid",
                    },
                ]
            }
        }
    }

    assert _builtin_pipeline_names(scene) == {"Default", "FutureBuiltin"}


def test_surface_producer_shader_is_metadata_only(tmp_path: Path) -> None:
    compiler = tmp_path / "compiler-must-not-run"
    compiler.write_text("#!/bin/sh\nexit 97\n", encoding="utf-8")
    compiler.chmod(0o755)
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

    spec = write_shader(
        tmp_path / "package",
        resources,
        [],
        shader,
        compiler,
        ("vulkan", "opengl", "d3d11"),
    )

    assert "artifacts" not in spec
    assert spec["artifact_role"] == "surface_producer"
    assert spec["surface_contract"] == {
        "id": "game.surface",
        "version": 1,
        "interface_source_identity": "interface:v1",
    }
    assert resources == [
        {
            "type": "shader",
            "uuid": "surface-producer",
            "path": "shaders/surface-producer.shader.json",
        }
    ]
    assert not list((tmp_path / "package" / "shaders").rglob("*.spv"))
    assert not list((tmp_path / "package" / "shaders").rglob("*.cso"))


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
    evaluator_changed = SimpleNamespace(
        **{
            **vars(shader),
            "fragment_source": shader.fragment_source.replace("evaluator:v1", "evaluator:v2"),
        }
    )
    consumer_changed = SimpleNamespace(
        **{
            **vars(shader),
            "fragment_source": shader.fragment_source.replace("consumer:v1", "consumer:v2"),
        }
    )

    assert _shader_source_identity(shader, surface_interface_identity="interface:v2") != original
    assert _shader_source_identity(evaluator_changed, surface_interface_identity="interface:v1") != original
    assert _shader_source_identity(consumer_changed, surface_interface_identity="interface:v1") != original


def test_synthetic_surface_pass_variant_compiles_all_targets(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    shader = ShaderSpec(
        uuid="shv_synthetic_surface",
        name="SyntheticSurface_GBuffer",
        source_path="runtime-registry",
        vertex_source='[shader("vertex")] void vertex_main() {}',
        fragment_source=(
            "// interface:project-v1\n"
            "// evaluator:project-v1\n"
            "// consumer:gbuffer-v1\n"
            '[shader("fragment")] void fragment_main() {}'
        ),
        language="slang",
        vertex_entry="vertex_main",
        fragment_entry="fragment_main",
        source_identity="sha256:synthetic-composed",
        artifact_role="pipeline_variant",
        register_in_runtime=False,
    )
    resources: list[dict[str, str]] = []
    package = tmp_path / "package"

    spec = write_shader(
        package,
        resources,
        [],
        shader,
        fake_shader_compiler,
        ("vulkan", "opengl", "d3d11", "webgpu"),
    )

    assert list(spec["artifacts"]) == ["vulkan", "opengl", "d3d11", "webgpu"]
    assert all((package / path).is_file() for target in spec["artifacts"].values() for path in target.values())
    assert resources == []
    assert spec["artifacts"]["webgpu"] == {
        "vertex": "shaders/webgpu/shv_synthetic_surface.vert.wgsl",
        "fragment": "shaders/webgpu/shv_synthetic_surface.frag.wgsl",
    }
    for artifact in spec["artifacts"]["webgpu"].values():
        layout = json.loads(Path(f"{package / artifact}.layout.json").read_text(encoding="utf-8"))
        assert layout["version"] == 3
        assert layout["target"] == "webgpu"


def test_fragment_only_pipeline_variant_compiles_only_fragment_stage(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    shader = ShaderSpec(
        uuid="shv_fragment_only",
        name="FragmentOnlyLineVariant",
        source_path="runtime-registry",
        vertex_source="",
        fragment_source='[shader("fragment")] void fragment_main() {}',
        language="slang",
        fragment_entry="fragment_main",
        source_identity="sha256:fragment-only",
        artifact_role="pipeline_variant",
        register_in_runtime=False,
    )
    resources: list[dict[str, str]] = []
    package = tmp_path / "package"

    spec = write_shader(
        package,
        resources,
        [],
        shader,
        fake_shader_compiler,
        ("vulkan", "opengl", "d3d11", "webgpu"),
    )

    assert "vertex_source_path" not in spec
    assert "vertex_entry" not in spec
    assert all(set(artifacts) == {"fragment"} for artifacts in spec["artifacts"].values())
    assert not list((package / "shaders").rglob("shv_fragment_only.vert.*"))
    assert all((package / artifact["fragment"]).is_file() for artifact in spec["artifacts"].values())
    assert resources == []


def test_constrained_gl_shader_targets_have_distinct_package_paths() -> None:
    assert normalize_shader_targets(["OpenGL330", "webgl2"]) == (
        "opengl330",
        "webgl2",
    )
    assert artifact_path_text("shader-uuid", "opengl330", "vertex", "vert") == "shaders/opengl330/shader-uuid.vert.glsl"
    assert artifact_path_text("shader-uuid", "webgl2", "fragment", "frag") == "shaders/webgl2/shader-uuid.frag.glsl"


@full_runtime_package_exporter
def test_strict_runtime_export_accepts_default_scene_resources(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "DefaultSceneGame"
    project.mkdir()
    _write_json(project / "scene.scene", make_default_scene())

    result = export_runtime_package(
        project_root=project,
        entry_scene="scene.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=fake_shader_compiler,
    )

    assert [diagnostic for diagnostic in result.diagnostics if diagnostic.level == "error"] == []
    assert (result.package_dir / "meshes" / "00000000-0000-0000-0003-000000000001.tmesh").exists()
    assert (result.package_dir / "meshes" / "00000000-0000-0000-0003-000000000003.tmesh").exists()
    assert (result.package_dir / "materials" / "00000000-0001-0000-0001-000000000001.tmat.json").exists()


def test_collect_runtime_refs_accepts_canonical_pipeline_template_mount() -> None:
    refs = collect_runtime_refs(
        {
            "extensions": {
                "render_mount": {"pipeline_templates": [{"uuid": "compiled-pipeline-uuid", "name": "Main Pipeline"}]}
            }
        }
    )

    assert refs.pipelines == {"compiled-pipeline-uuid": "Main Pipeline"}


def test_collect_runtime_refs_rejects_legacy_mesh_material_inference() -> None:
    diagnostics = []

    refs = collect_runtime_refs(
        {
            "components": [
                {
                    "mesh": {
                        "uuid": "field-mesh",
                        "name": "Field Mesh",
                        "type": "uuid",
                    },
                },
                {
                    "resource_ref": {
                        "uuid": "name-material",
                        "name": "Name Material",
                        "type": "uuid",
                    },
                },
            ],
        },
        diagnostics,
    )

    assert refs.meshes == {}
    assert refs.materials == {}
    assert [(diagnostic.level, diagnostic.path, diagnostic.message) for diagnostic in diagnostics] == [
        (
            "error",
            "scene.json",
            "Runtime exporter rejected legacy mesh resource ref from legacy field name "
            "at $.components[0].mesh; add kind='tc_mesh' or role='mesh' to the uuid ref",
        ),
        (
            "error",
            "scene.json",
            "Runtime exporter rejected legacy material resource ref from legacy resource name "
            "at $.components[1].resource_ref; add kind='tc_material' or role='material' "
            "to the uuid ref",
        ),
    ]


@full_runtime_package_exporter
def test_export_runtime_package_writes_runtime_contract(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "RuntimeGame"
    project.mkdir()
    scene_path = project / "Scenes" / "Main.scene"
    _write_json(
        scene_path,
        {
            "version": "1.0",
            "scene": {
                "uuid": "scene-uuid",
                "entities": [
                    {
                        "uuid": "triangle-entity",
                        "name": "Triangle",
                        "components": [
                            {
                                "type": "MeshComponent",
                                "data": {
                                    "mesh": {
                                        "uuid": "mesh-uuid",
                                        "name": "Triangle",
                                        "type": "uuid",
                                        "kind": "tc_mesh",
                                    },
                                },
                            },
                            {
                                "type": "MeshRenderer",
                                "data": {
                                    "material": {
                                        "uuid": "material-uuid",
                                        "name": "Triangle Material",
                                        "type": "uuid",
                                        "kind": "tc_material",
                                    },
                                },
                            },
                        ],
                    },
                ],
            },
            "editor": {"ignored": True},
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene=Path("Scenes") / "Main.scene",
        output_dir=project / "dist" / "android" / "RuntimeGame" / "package",
        shader_compiler=fake_shader_compiler,
        resource_policy="dev_smoke",
    )

    assert result.manifest_path.exists()
    assert result.scene_path.exists()
    assert (result.package_dir / "meshes" / "mesh-uuid.tmesh").exists()
    assert (result.package_dir / "materials" / "material-uuid.tmat.json").exists()
    assert (result.package_dir / "shaders" / "termin-runtime-default-color.shader.json").exists()
    assert (result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.vert.spv").exists()
    assert (result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.frag.spv").exists()
    default_vertex_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.slang"
    ).read_text(encoding="utf-8")
    default_fragment_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.slang"
    ).read_text(encoding="utf-8")
    assert "vk::" not in default_vertex_source
    assert "per_frame" in default_vertex_source
    assert "draw_data" in default_vertex_source
    assert "SV_Target0" in default_fragment_source

    scene_data = json.loads(result.scene_path.read_text(encoding="utf-8"))
    assert scene_data["uuid"] == "scene-uuid"
    assert "scene" not in scene_data
    assert "editor" not in scene_data

    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    assert manifest["version"] == 4
    assert manifest["entry_scene"] == "Scenes/Main.scene"
    assert manifest["world_controller"] is None
    assert manifest["entity_classification"] == {
        "layer_names": [""] * 64,
        "flag_names": [""] * 64,
    }
    assert manifest["scenes"] == [
        {
            "identity": "Scenes/Main.scene",
            "path": "scenes/Scenes/Main.scene.json",
        }
    ]
    assert "shader_artifact_root" not in manifest
    assert manifest["resources"] == [
        {
            "type": "shader",
            "uuid": "termin-runtime-default-color",
            "path": "shaders/termin-runtime-default-color.shader.json",
        },
        {
            "type": "mesh",
            "uuid": "mesh-uuid",
            "name": "Triangle",
            "path": "meshes/mesh-uuid.tmesh",
        },
        {
            "type": "material",
            "uuid": "material-uuid",
            "name": "Triangle Material",
            "path": "materials/material-uuid.tmat.json",
        },
    ]
    assert all(diagnostic["level"] == "warning" for diagnostic in manifest["diagnostics"])
    diagnostic_messages = [diagnostic["message"] for diagnostic in manifest["diagnostics"]]
    assert "Runtime exporter used fallback mesh because registry entry is unavailable" in diagnostic_messages
    assert "Runtime exporter used fallback material because registry entry is unavailable" in diagnostic_messages


@full_runtime_package_exporter
@pytest.mark.parametrize("layout", ["scene", "scenes", "root"])
def test_export_runtime_package_emits_multi_scene_closure(
    tmp_path: Path, layout: str, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "MultiSceneGame"
    main_scene = project / "Scenes" / "Main.scene"
    menu_scene = project / "Scenes" / "Menu.scene"
    _write_json(
        project / "project_settings" / "project.json",
        {
            "world_controller": {
                "module": "game",
                "type": "game.ProjectDirector",
            }
        },
    )
    _write_json(
        main_scene,
        {
            "uuid": "main-scene",
            "entities": [
                {
                    "components": [
                        {
                            "data": {
                                "mesh": {
                                    "type": "uuid",
                                    "uuid": "main-mesh",
                                    "name": "Main Mesh",
                                    "kind": "tc_mesh",
                                }
                            }
                        }
                    ]
                }
            ],
        },
    )
    _write_json(
        menu_scene,
        {
            "uuid": "menu-scene",
            "entities": [
                {
                    "components": [
                        {
                            "data": {
                                "mesh": {
                                    "type": "uuid",
                                    "uuid": "menu-mesh",
                                    "name": "Menu Mesh",
                                    "kind": "tc_mesh",
                                }
                            }
                        }
                    ]
                }
            ],
        },
    )

    payload = json.loads(main_scene.read_text(encoding="utf-8"))
    payload["entities"][0]["name"] = "Section"
    payload["entities"][0]["children"] = [{"name": "Deck"}]
    _write_json(main_scene, {
        "scene": {"version": "1.0", "scene": payload},
        "scenes": {"scenes": [payload]},
        "root": payload,
    }[layout])

    result = export_runtime_package(
        project_root=project,
        entry_scene=main_scene,
        scenes=(main_scene, menu_scene),
        output_dir=tmp_path / "bundle/package",
        shader_compiler=fake_shader_compiler,
        resource_policy="dev_smoke",
    )

    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    shutil.rmtree(project)
    assert manifest["entry_scene"] == "Scenes/Main.scene"
    assert manifest["world_controller"] == {
        "module": "game",
        "type": "game.ProjectDirector",
    }
    assert manifest["scenes"] == [
        {
            "identity": "Scenes/Main.scene",
            "path": "scenes/Scenes/Main.scene.json",
        },
        {
            "identity": "Scenes/Menu.scene",
            "path": "scenes/Scenes/Menu.scene.json",
        },
    ]
    assert set(result.scene_paths) == {"Scenes/Main.scene", "Scenes/Menu.scene"}
    assert all(path.is_file() for path in result.scene_paths.values())
    packaged_scene = json.loads(result.scene_paths["Scenes/Main.scene"].read_text(encoding="utf-8"))
    assert packaged_scene["uuid"] == "main-scene"
    assert packaged_scene["entities"][0]["name"] == "Section"
    assert packaged_scene["entities"][0]["children"][0]["name"] == "Deck"
    assert (result.package_dir / "meshes/main-mesh.tmesh").is_file()
    assert (result.package_dir / "meshes/menu-mesh.tmesh").is_file()
    resource_uuids = {resource.get("uuid") for resource in manifest["resources"]}
    assert {"main-mesh", "menu-mesh"} <= resource_uuids


@full_runtime_package_exporter
def test_export_runtime_package_includes_project_material_assets(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    import numpy as np

    from termin.image import write_png_rgba8_file

    project = tmp_path / "DynamicMaterialGame"
    project.mkdir()
    material_uuid = "dynamic-highlight-material"
    texture_uuid = "dynamic-highlight-texture"
    texture_path = project / "Textures" / "Highlight.png"
    texture_path.parent.mkdir()
    write_png_rgba8_file(
        texture_path,
        np.full((1, 1, 4), [255, 230, 26, 255], dtype=np.uint8),
    )
    _write_json(Path(f"{texture_path}.meta"), {"uuid": texture_uuid})
    _write_json(project / "Main.scene", {"uuid": "scene-uuid", "entities": []})
    _write_json(
        project / "Materials" / "Highlight.material",
        {
            "uuid": material_uuid,
            "shader": "CookTorrancePBR",
            "uniforms": {
                "u_color": [1.0, 0.9, 0.1, 1.0],
            },
            "textures": {
                "u_albedo_texture": texture_uuid,
            },
            "texture_refs": {
                "u_normal_texture": {"kind": "render_target", "target": "Waves", "channel": "color"},
            },
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "desktop" / "DynamicMaterialGame" / "package",
        shader_compiler=fake_shader_compiler,
        resource_policy="dev_smoke",
    )

    assert (result.package_dir / "materials" / f"{material_uuid}.tmat.json").exists()
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    assert {
        "type": "material",
        "uuid": material_uuid,
        "name": "Highlight",
        "path": f"materials/{material_uuid}.tmat.json",
    } in manifest["resources"]
    material_spec = json.loads(
        (result.package_dir / "materials" / f"{material_uuid}.tmat.json").read_text(encoding="utf-8")
    )
    assert material_spec["textures"]["u_albedo_texture"]["uuid"] == texture_uuid
    assert material_spec["textures"]["u_normal_texture"] == {
        "kind": "render_target", "target": "Waves", "channel": "color",
    }
    assert {
        "type": "texture",
        "uuid": texture_uuid,
        "name": "Highlight",
        "path": f"textures/{texture_uuid}.texture.json",
    } in manifest["resources"]
    assert (result.package_dir / "textures" / f"{texture_uuid}.png").read_bytes() == (texture_path.read_bytes())


@full_runtime_package_exporter
def test_export_runtime_package_reports_missing_resources_as_errors_by_default(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "StrictResourceGame"
    project.mkdir()
    _write_json(
        project / "Main.scene",
        {
            "uuid": "scene-uuid",
            "entities": [
                {
                    "uuid": "entity-uuid",
                    "components": [
                        {
                            "type": "MeshComponent",
                            "data": {
                                "mesh": {
                                    "uuid": "missing-mesh",
                                    "name": "MissingMesh",
                                    "type": "uuid",
                                    "kind": "tc_mesh",
                                },
                            },
                        },
                        {
                            "type": "MeshRenderer",
                            "data": {
                                "material": {
                                    "uuid": "missing-material",
                                    "name": "MissingMaterial",
                                    "type": "uuid",
                                    "kind": "tc_material",
                                },
                            },
                        },
                    ],
                }
            ],
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "strict" / "package",
        shader_compiler=fake_shader_compiler,
    )

    assert not (result.package_dir / "meshes" / "missing-mesh.tmesh").exists()
    assert not (result.package_dir / "materials" / "missing-material.tmat.json").exists()
    assert {
        "type": "mesh",
        "uuid": "missing-mesh",
        "path": "meshes/missing-mesh.tmesh",
    } not in json.loads(result.manifest_path.read_text(encoding="utf-8"))["resources"]
    assert [
        (diagnostic.level, diagnostic.path) for diagnostic in result.diagnostics if diagnostic.level == "error"
    ] == [
        ("error", "meshes/missing-mesh.tmesh"),
        ("error", "materials/missing-material.tmat.json"),
    ]


@full_runtime_package_exporter
def test_export_runtime_package_reads_standalone_mesh_asset_by_meta_uuid(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "MeshAssetGame"
    project.mkdir()
    mesh_uuid = "standalone-mesh-uuid"
    material_uuid = "material-uuid"

    models_dir = project / "Models"
    models_dir.mkdir()
    mesh_path = models_dir / "Triangle.obj"
    mesh_path.write_text(
        "\n".join(
            [
                "v 0 0 0",
                "v 1 0 0",
                "v 0 1 0",
                "f 1 2 3",
                "",
            ]
        ),
        encoding="utf-8",
    )
    _write_json(
        Path(str(mesh_path) + ".meta"),
        {
            "uuid": mesh_uuid,
            "scale": 1.0,
            "axis_x": "x",
            "axis_y": "y",
            "axis_z": "z",
            "flip_uv_v": False,
        },
    )
    _write_json(
        project / "Main.scene",
        {
            "uuid": "scene-uuid",
            "entities": [
                {
                    "uuid": "entity-uuid",
                    "components": [
                        {
                            "type": "MeshComponent",
                            "data": {
                                "mesh": {
                                    "uuid": mesh_uuid,
                                    "name": "Triangle",
                                    "type": "uuid",
                                    "kind": "tc_mesh",
                                },
                            },
                        },
                        {
                            "type": "MeshRenderer",
                            "data": {
                                "material": {
                                    "uuid": material_uuid,
                                    "name": "Triangle Material",
                                    "type": "uuid",
                                    "kind": "tc_material",
                                },
                            },
                        },
                    ],
                }
            ],
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "desktop" / "MeshAssetGame" / "package",
        shader_compiler=fake_shader_compiler,
    )

    with (result.package_dir / "meshes" / f"{mesh_uuid}.tmesh").open("rb") as stream:
        mesh_data = read_mesh_header(stream)
        stream.seek(mesh_data["stride"] * mesh_data["vertex_count"], 1)
        assert stream.read() == struct.pack("<3I", 0, 1, 2)
    assert mesh_data["uuid"] == mesh_uuid
    assert mesh_data["name"] == "Triangle"
    assert mesh_data["vertex_count"] == 3
    assert mesh_data["index_count"] == 3
    attribute_names = [attribute["name"] for attribute in mesh_data["layout"]]
    assert "position" in attribute_names
    assert "normal" in attribute_names
    assert "uv" in attribute_names
    assert "color" not in attribute_names
    diagnostic_messages = [diagnostic.message for diagnostic in result.diagnostics]
    assert "Runtime exporter used fallback mesh because registry entry is unavailable" not in diagnostic_messages


@full_runtime_package_exporter
def test_export_runtime_package_reports_malformed_mesh_meta_before_dev_smoke_fallback(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "MalformedMeshMetaGame"
    project.mkdir()
    mesh_uuid = "broken-meta-mesh-uuid"

    models_dir = project / "Models"
    models_dir.mkdir()
    mesh_path = models_dir / "Triangle.obj"
    mesh_path.write_text(
        "\n".join(
            [
                "v 0 0 0",
                "v 1 0 0",
                "v 0 1 0",
                "f 1 2 3",
                "",
            ]
        ),
        encoding="utf-8",
    )
    Path(str(mesh_path) + ".meta").write_text("{", encoding="utf-8")
    _write_json(
        project / "Main.scene",
        {
            "uuid": "scene-uuid",
            "entities": [
                {
                    "uuid": "entity-uuid",
                    "components": [
                        {
                            "type": "MeshComponent",
                            "data": {
                                "mesh": {
                                    "uuid": mesh_uuid,
                                    "name": "Triangle",
                                    "type": "uuid",
                                    "kind": "tc_mesh",
                                },
                            },
                        }
                    ],
                }
            ],
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "dev_smoke" / "MalformedMeshMetaGame" / "package",
        shader_compiler=fake_shader_compiler,
        resource_policy="dev_smoke",
    )

    assert (result.package_dir / "meshes" / f"{mesh_uuid}.tmesh").exists()
    diagnostics = [(diagnostic.path, diagnostic.message) for diagnostic in result.diagnostics]
    assert any(
        path == "Models/Triangle.obj.meta" and message.startswith("Runtime exporter failed to inspect mesh metadata:")
        for path, message in diagnostics
    )
    assert any(
        path == f"meshes/{mesh_uuid}.tmesh"
        and message == "Runtime exporter used fallback mesh because registry entry is unavailable"
        for path, message in diagnostics
    )
