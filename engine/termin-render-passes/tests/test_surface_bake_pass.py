"""Run with the installed SDK so the authoring project's registries are isolated."""

from pathlib import Path
import subprocess
import sys

import pytest


def _probe() -> None:
    import numpy as np

    from termin.graphics import TcTexture, TextureEncoding
    from termin.player import open_authoring_project
    from termin.player.scene_builder import SceneBuilder
    from termin.render_components import MeshRenderer
    from termin.render_passes import SurfaceBakePass
    from termin.shader_runtime import configure_project_shader_runtime, resolve_slangc, resolve_termin_shaderc

    if resolve_termin_shaderc() is None or resolve_slangc() is None:
        print("SurfaceBakePass smoke requires termin_shaderc and slangc")
        sys.exit(77)
    try:
        baker = SurfaceBakePass()
    except RuntimeError as error:
        if str(error).startswith((
            "Vulkan backend not compiled", "Failed to create Vulkan instance", "No Vulkan-capable GPU found",
        )):
            print(error)
            sys.exit(77)
        raise

    assert configure_project_shader_runtime(Path.cwd(), label="surface bake test", render_engine=baker)
    project_file = Path("Bake.terminproj")
    project_file.write_text("{}", encoding="utf-8")
    with open_authoring_project(project_file) as project:
        scene = SceneBuilder(project, scene_uuid="surface-bake-smoke")
        entity = scene.mesh("textured", material="CookTorrancePBR", color=(.5, .75, 1))
        material = entity.get_component(MeshRenderer).get_material_for_submesh(0)
        texture = TcTexture.from_data(
            data=np.array([
                [[255, 0, 0, 255], [0, 255, 0, 255]],
                [[0, 0, 255, 255], [0, 0, 0, 255]],
            ], dtype=np.uint8),
            width=2, height=2, channels=4, flip_y=False, encoding=TextureEncoding.SRGB,
            name="BakeAlbedo", uuid="surface-bake-smoke-texture",
        )
        assert material.set_texture("u_albedo_texture", texture) > 0
        vertices = np.zeros((1, 3, 12), dtype=np.float32)
        vertices[:, :, 5] = 1
        vertices[0, 1, [0, 6]] = 1
        vertices[0, 2, [1, 7]] = 1

        result = baker.bake(material, vertices, resolution=2)
        assert result.shape == (1, 2, 2, 12) and result.dtype == np.float32
        # R=2 samples the red, green and blue texels at their centers. The
        # fourth sample mirrors to red, and tint is decoded from sRGB.
        np.testing.assert_allclose(result[0, :, :, :3], [
            [[.214041, 0, 0], [0, .522522, 0]],
            [[0, 0, 1], [.214041, 0, 0]],
        ], atol=1e-4)
        np.testing.assert_allclose(result[0, 0, 0, 3:], [1, 0, 0, 1, .5, 0, 0, 0, 0], atol=1e-4)
        assert baker.bake(material, vertices[:0], 1).shape == (0, 1, 1, 12)
        for invalid in (vertices.astype(np.float64), vertices[:, ::-1]):
            with pytest.raises(TypeError):
                baker.bake(material, invalid, 1)
        for invalid in (0, 33):
            with pytest.raises(ValueError, match="resolution"):
                baker.bake(material, vertices, invalid)
        final_color = scene.mesh("final-color", material="CookTorrancePBRSubsurface")
        with pytest.raises(ValueError, match="standard-pbr"):
            baker.bake(final_color.get_component(MeshRenderer).get_material_for_submesh(0), vertices, 1)


def test_surface_bake_textured_cook_torrance(tmp_path):
    result = subprocess.run(
        [sys.executable, "-I", "-B", str(Path(__file__).resolve())],
        cwd=tmp_path, capture_output=True, text=True, timeout=60, check=False,
    )
    if result.returncode == 77:
        pytest.skip(result.stdout.strip() or result.stderr.strip())
    assert result.returncode == 0, result.stdout + result.stderr


if __name__ == "__main__":
    _probe()
