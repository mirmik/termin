from pathlib import Path

from termin.project_build.runtime_package.textures import collect_material_texture_refs, write_textures

from desktop_runtime_packager_test_support import read_json, write_json


def _texture(project: Path, filename: str, uuid: str, **settings) -> bytes:
    source = project / "Textures" / filename
    write_json(Path(f"{source}.meta"), {"uuid": uuid, **settings})
    payload = f"pixels of {filename}".encode("ascii")
    source.write_bytes(payload)
    return payload


def test_runtime_texture_export_copies_sources_with_their_own_import_settings(tmp_path: Path) -> None:
    project = tmp_path / "project"
    package = tmp_path / "package"
    sources = {
        "albedo-uuid": _texture(project, "Albedo.png", "albedo-uuid", flip_x=True, flip_y=False, transpose=True),
        "normal-uuid": _texture(project, "Normal.png", "normal-uuid", encoding="linear"),
    }

    resources, diagnostics = [], []
    names = {"albedo-uuid": "Albedo", "normal-uuid": "Normal"}
    write_textures(project, package, names, resources, diagnostics)
    assert diagnostics == []
    assert len(resources) == len(names)
    settings = {}
    for entry in resources:
        uuid = entry["uuid"]
        assert entry == {
            "type": "texture", "uuid": uuid, "name": names[uuid], "path": f"textures/{uuid}.texture.json",
        }
        spec = read_json(package / entry["path"])
        assert (spec["uuid"], spec["name"]) == (uuid, names[uuid])
        assert spec["source_path"] == f"textures/{uuid}.png"
        assert (package / spec["source_path"]).read_bytes() == sources[uuid]
        settings[uuid] = spec["import_settings"]
    assert settings["normal-uuid"]["encoding"] == "linear"
    assert settings["albedo-uuid"] == {
        "flip_x": True, "flip_y": False, "transpose": True, "filter": "linear",
        "mipmaps": False, "wrap": "clamp", "encoding": "srgb", "alpha_mode": "straight",
    }


def test_invalid_textures_are_reported_once_and_excluded_from_the_manifest(tmp_path: Path) -> None:
    project = tmp_path / "project"
    _texture(project, "Legacy.png", "legacy", color_space="linear")
    _texture(project, "Albedo.dds", "albedo")
    _texture(project, "Mask.tga", "mask")
    names = {"legacy": "Legacy", "albedo": "Albedo", "mask": "Mask", "missing": "Missing"}
    resources, diagnostics = [], []
    write_textures(project, tmp_path / "package", names, resources, diagnostics)

    assert not resources
    assert len(diagnostics) == len(names)
    assert all(item.level == "error" for item in diagnostics)
    errors = {item.path: item.message for item in diagnostics}
    assert "field 'color_space' is obsolete" in errors["Textures/Legacy.png.meta"]
    assert "no project texture source with UUID 'missing'" in errors["textures/missing.texture.json"]
    for path, uuid in [("Textures/Albedo.dds", "albedo"), ("Textures/Mask.tga", "mask")]:
        assert f"does not support texture source format '{Path(path).suffix}' for UUID '{uuid}'" in errors[path]


def test_material_texture_reference_collection_excludes_builtins() -> None:
    references: dict[str, str] = {}
    diagnostics = []

    collect_material_texture_refs(
        {
            "textures": {
                "u_albedo": {"kind": "asset", "uuid": "albedo-uuid", "name": "Albedo"},
                "u_normal": {"kind": "builtin", "name": "normal"},
                "u_panel": {"kind": "render_target", "target": "Panel", "channel": "color"},
                "u_depth": {"kind": "render_target", "target": "Panel", "channel": "depth"},
            }
        },
        references,
        diagnostics,
        "materials/example.tmat.json",
    )

    assert diagnostics == []
    assert references == {"albedo-uuid": "Albedo"}
