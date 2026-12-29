import json
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

import numpy as np
import pytest

from termin.editor_core.resource_inspector_models import format_file_size
from termin.editor_native.resource_inspectors import build_native_resource_inspectors
from termin.graphics import TextureEncoding
from termin.gui_native import Rect
from termin.image import write_png_rgba8_file


@pytest.fixture
def inspectors(text_document, resource_manager, request_ui_render):
    changed = Mock()
    panels = build_native_resource_inspectors(
        text_document, resource_manager=resource_manager, request_render=request_ui_render, changed=changed,
    )
    yield (*panels, changed)
    for panel in panels:
        assert text_document.destroy_widget_recursive(panel.root.handle)
    assert text_document.live_widget_count == 0
    request_ui_render.assert_called()


def _register_with_namesake(manager, kind, path, metadata):
    other = path.parent / "other" / path.name
    other.parent.mkdir()
    other.write_bytes(path.read_bytes())
    plugin = manager.asset_type_plugins.get_import(kind)
    for source, settings in ((other, {"uuid": f"other-{kind}"}), (path, metadata)):
        Path(f"{source}.meta").write_text(json.dumps(settings), encoding="utf-8")
        assert manager.register_file(plugin.preload(str(source)))
    return Path(f"{path}.meta")


def test_format_file_size_uses_compact_units():
    assert format_file_size(512) == "512 B"
    assert format_file_size(2048) == "2.0 KB"
    assert format_file_size(2 * 1024 * 1024) == "2.00 MB"


def test_texture_reimport_updates_preview_and_rolls_back_to_last_good_settings(
    tmp_path, inspectors, resource_manager,
):
    texture, _, _, changed = inspectors
    path = tmp_path / "albedo.png"
    pixels = np.array([[[0, 128, 255, 64]]], dtype=np.uint8)
    write_png_rgba8_file(path, pixels)
    settings = {
        "uuid": "inspector-texture-uuid", "filter": "nearest", "mipmaps": True,
        "wrap": "repeat", "encoding": "srgb", "alpha_mode": "opaque",
    }
    meta = _register_with_namesake(resource_manager, "texture", path, settings)
    asset = resource_manager.get_texture_asset_by_uuid(settings["uuid"])
    assert not asset.is_loaded
    texture.set_target(None, file_path=str(path))
    controls = texture.controls
    assert controls["uuid"].text == settings["uuid"]
    assert controls["resolution"].text == "1 × 1"
    assert controls["channels"].text == "4"
    assert controls["encoding"].selected_text == "sRGB"
    assert controls["flip-y"].checked
    np.testing.assert_array_equal(texture.controller.snapshot.preview_pixels, pixels)

    asset_version, native_version = asset.version, asset.texture_data.version
    controls["encoding"].selected_index = 1
    changed.assert_called_once_with()
    controls["flip-x"].checked = True
    controls["flip-y"].checked = False
    controls["transpose"].checked = True
    saved = dict(settings, encoding="linear", flip_x=True, flip_y=False, transpose=True)
    assert json.loads(meta.read_text()) == saved
    assert asset.version > asset_version
    assert (asset.filter, asset.mipmaps, asset.wrap, asset.alpha_mode) == ("nearest", True, "repeat", "opaque")
    native = asset.texture_data
    assert native.uuid == settings["uuid"]
    assert native.version > native_version
    assert native.encoding == TextureEncoding.LINEAR
    np.testing.assert_array_equal(native.data, pixels)
    np.testing.assert_array_equal(texture.controller.snapshot.preview_pixels, [[[0, 188, 255, 64]]])

    path.write_bytes(b"not an image")
    last_version = asset.version
    controls["encoding"].selected_index = 0
    assert "runtime recreation failed" in controls["error"].text
    assert controls["encoding"].selected_text == "Linear"
    assert asset.encoding == "linear"
    assert asset.version == last_version
    assert json.loads(meta.read_text()) == saved


def test_mesh_apply_saves_axes_scale_and_uv_without_changing_uuid(tmp_path, inspectors, resource_manager, click_widget):
    _, mesh, _, changed = inspectors
    path = tmp_path / "crate.obj"
    path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    meta = _register_with_namesake(resource_manager, "mesh", path, {"uuid": "crate-uuid", "scale": 2.0})
    mesh.set_target(None, file_path=str(path))
    controls = mesh.controls
    assert (controls["vertices"].text, controls["triangles"].text) == ("3", "1")
    assert controls["scale"].value == 2.0
    assert controls["axis-y"].selected_text == "z"
    with pytest.raises(ValueError, match="invalid mesh import axis"):
        mesh.controller.save_import_settings(scale=1, axis_x="sideways", axis_y="y", axis_z="z", flip_uv_v=False)

    controls["scale"].value = 0.5
    controls["axis-x"].selected_index = 3
    controls["flip-uv-v"].checked = True
    mesh.root.layout(Rect(0, 0, 420, 460))
    click_widget(controls["apply"].widget)
    changed.assert_called_once_with()
    assert json.loads(meta.read_text()) == {
        "uuid": "crate-uuid", "scale": 0.5, "axis_x": "-x", "axis_y": "z", "axis_z": "y", "flip_uv_v": True,
    }


def test_glb_apply_persists_reimport_settings(tmp_path, inspectors, click_widget, monkeypatch):
    _, _, glb, changed = inspectors
    path = tmp_path / "actor.glb"
    path.touch()
    scene = SimpleNamespace(meshes=(1, 2), textures=(1,), animations=(1, 2, 3))
    monkeypatch.setattr("termin.glb.loader.load_glb_file", lambda _: scene)
    glb.set_target(None, file_path=str(path))
    controls = glb.controls
    assert [controls[key].text for key in ("meshes", "textures", "animations")] == ["2", "1", "3"]
    controls["convert-z-up"].checked = False
    controls["normalize-scale"].checked = True
    controls["blender-fix"].checked = True
    glb.root.layout(Rect(0, 0, 420, 460))
    click_widget(controls["apply"].widget)
    changed.assert_called_once_with()
    assert json.loads(Path(f"{path}.meta").read_text()) == {
        "convert_to_z_up": False, "normalize_scale": True, "blender_z_up_fix": True,
    }
