import os
from pathlib import Path
import subprocess

import numpy as np
import pytest

from termin.base._geom_native import LinearColor
from termin.graphics import ShaderLanguage, TcTexture, TextureEncoding, TextureFilter, Tgfx2Context
from termin.gui_native import (
    CommandData,
    CommandModel,
    DynamicTextureLease,
    ImageFit,
    MenuBarEntry,
    ModifierFlag,
    OffscreenGuiComposition,
    OverlayAnchor,
    Point,
    Rect,
    ScrollBarPolicy,
    Size,
    SrgbColor,
    UniformTransform,
    tc_ui_document_create,
    tc_ui_document_destroy,
)
from termin.materials import TcMaterial


MATERIAL_WIDGET_SHADER = """
import termin_prelude;

struct CanvasDraw {
    column_major float4x4 u_projection;
    float4 u_color;
};
[[TerminScope("draw")]] ConstantBuffer<CanvasDraw> canvas_draw;

struct MaterialParams { float fraction; };
[[TerminScope("material")]] ConstantBuffer<MaterialParams> material;
[[TerminScope("material")]] Sampler2D u_pattern;
[[TerminScope("material")]] Sampler2D u_blue;

struct VertexInput {
    float3 pos : POSITION;
    float4 uv_pad : TEXCOORD0;
};
struct VertexOutput {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    output.pos = termin_to_native_clip(mul(canvas_draw.u_projection, float4(input.pos.xy, 0.0, 1.0)));
    output.uv = input.uv_pad.xy;
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target0 {
    float4 color = lerp(u_pattern.Sample(input.uv), u_blue.Sample(input.uv), material.fraction);
    color.a *= canvas_draw.u_color.a;
    return color;
}
"""


def test_material_widget_composes_with_native_ui(tmp_path):
    with OffscreenGuiComposition(
        width=80,
        height=40,
        clear_linear_color=LinearColor(0, 0, 0, 1),
        continuous_rendering=False,
        enable_shader_dev_compile=True,
        shader_cache_root=str(tmp_path / "shader-cache"),
    ) as application:
        pattern = TcTexture.from_data(
            np.array([[[255, 0, 0, 255], [0, 255, 0, 255]]], dtype=np.uint8),
            2,
            1,
        )
        pattern.set_filters(TextureFilter.NEAREST, TextureFilter.NEAREST, TextureFilter.NEAREST)
        blue = TcTexture.from_data(np.array([[[0, 0, 255, 255]]], dtype=np.uint8), 1, 1)

        base = TcMaterial.create("TestMaterialWidget")
        base.add_phase_from_sources(
            MATERIAL_WIDGET_SHADER,
            MATERIAL_WIDGET_SHADER,
            shader_name="TestMaterialWidget",
            language=ShaderLanguage.SLANG.value,
            vertex_entry="vs_main",
            fragment_entry="fs_main",
        )
        assert base.set_texture("u_pattern", pattern)
        assert base.set_texture("u_blue", blue)
        base.set_uniform_float("fraction", 0.25)
        first_instance = TcMaterial.from_uuid(base.uuid).copy()
        second_instance = TcMaterial.from_uuid(base.uuid).copy()

        document = application.document
        root = document.create_overlay_layout()
        assert document.add_root(root.handle)
        background = document.create_panel()
        background.set_fill(SrgbColor(0, 0, 0, 1))
        background.set_border(SrgbColor(0, 0, 0, 0), 0)
        assert root.add_child(background.widget)

        clip = document.create_scroll_area()
        clip.widget.preferred_size = Size(24, 24)
        clip.widget.opacity = 0.5
        clip.widget.subtree_transform = UniformTransform(Point(5, 3))
        clip.set_scroll_axes(True, False)
        clip.set_scrollbar_policy(ScrollBarPolicy.Hidden, ScrollBarPolicy.Hidden)
        assert root.add_child(clip.widget, OverlayAnchor.TopLeft, Point(8, 6))

        first = document.create_material_widget()
        first.widget.preferred_size = Size(48, 24)
        first.uv_rect = Rect(0.25, 0, 0.375, 1)
        first.set_material(first_instance)
        clip.set_content(first.widget)

        second = document.create_material_widget()
        second.widget.preferred_size = Size(16, 24)
        second.set_material(second_instance)
        assert root.add_child(second.widget, OverlayAnchor.TopLeft, Point(42, 9))

        overlay = document.create_panel()
        overlay.widget.preferred_size = Size(8, 16)
        overlay.set_fill(SrgbColor(0, 1, 0, 0.5))
        overlay.set_border(SrgbColor(0, 0, 0, 0), 0)
        assert root.add_child(overlay.widget, OverlayAnchor.TopLeft, Point(20, 12))

        image_lease = DynamicTextureLease(application)
        image_lease.set_rgba8(np.array([[[255, 255, 0, 255]]], dtype=np.uint8), TextureEncoding.LINEAR)
        image = document.create_image_widget()
        image.set_texture(image_lease.texture, Size(8, 8))
        image.fit = ImageFit.Stretch
        assert root.add_child(image.widget, OverlayAnchor.TopLeft, Point(65, 12))

        document.layout_roots(Rect(0, 0, 80, 40))
        clip.scroll_x = 12
        assert application.render_frame()
        before = application.read_frame_rgba_float()

        np.testing.assert_allclose(before[16, 12, :3], (0, 0, 0), atol=0.01)
        np.testing.assert_allclose(before[16, 37, :3], (0, 0, 0), atol=0.01)
        np.testing.assert_allclose(before[16, 30, :3], (0.375, 0, 0.125), atol=0.01)
        np.testing.assert_allclose(before[16, 35, :3], (0, 0.375, 0.125), atol=0.01)
        np.testing.assert_allclose(before[16, 24, :3], (0.1875, 0.5, 0.0625), atol=0.01)
        np.testing.assert_allclose(before[16, 46, :3], (0.75, 0, 0.25), atol=0.01)
        np.testing.assert_allclose(before[16, 67, :3], (1, 1, 0), atol=0.01)

        first_instance.set_uniform_float("fraction", 0.75)
        assert application.render_frame()
        after = application.read_frame_rgba_float()
        np.testing.assert_allclose(after[16, 30, :3], (0.125, 0, 0.375), atol=0.01)
        np.testing.assert_array_equal(before[:, 37:], after[:, 37:])


def test_public_surface_contains_compositions_but_no_ownership_hosts():
    import termin.gui_native as gui_native

    document = tc_ui_document_create()
    assert document.valid
    tc_ui_document_destroy(document)
    assert not document.valid
    assert OffscreenGuiComposition.__module__ == "termin.gui_native._gui_native"
    assert DynamicTextureLease.__module__ == "termin.gui_native._gui_native"
    assert "termin.display" not in gui_native.__dict__
    assert "GuiWindowHost" not in gui_native.__dict__
    assert "StandaloneGuiApplication" not in gui_native.__dict__
    assert "OffscreenGuiApplication" not in gui_native.__dict__


def test_missing_canvas_shader_does_not_publish_a_frame(tmp_path):
    (tmp_path / "shaders").mkdir()
    with OffscreenGuiComposition(
        width=48, height=32, continuous_rendering=False,
        shader_artifact_root=str(tmp_path), enable_shader_dev_compile=False,
    ) as application:
        assert application.render_frame()  # An empty document only needs the clear.
        assert application.frame_generation == 1
        panel = application.document.create_panel()
        panel.set_fill(SrgbColor(1, 0, 0, 1))
        assert application.document.add_root(panel.handle)

        assert not application.render_frame()
        assert application.frame_generation == 1
        assert tuple(application.latest_frame_size) == (0, 0)
        with pytest.raises(RuntimeError, match="no published frame"):
            application.read_frame_rgba_float()


def test_device_reads_offscreen_texture_only_into_matching_output():
    with OffscreenGuiComposition(
        width=3, height=2, continuous_rendering=False, application_graphics_domain=True
    ) as application:
        assert application.render_frame()
        context = Tgfx2Context.from_runtime(application.graphics)
        device = context.device
        texture = application.latest_frame_texture
        pixels = np.empty((2, 3, 4), dtype=np.float32)
        assert device.read_texture_rgba_float(texture, pixels)
        np.testing.assert_array_equal(pixels, application.read_frame_rgba_float())

        for wrong_size in (pixels.ravel()[:-1], np.empty(28, dtype=np.float32)):
            with pytest.raises(ValueError, match="width.*height"):
                device.read_texture_rgba_float(texture, wrong_size)
        with pytest.raises(TypeError):
            device.read_texture_rgba_float(texture, np.empty_like(pixels, dtype=np.float64))
        with pytest.raises(TypeError):
            device.read_texture_rgba_float(texture, pixels.transpose(1, 0, 2))
        del device, context


def test_offscreen_composition_renders_and_accepts_synthetic_input():
    application = OffscreenGuiComposition(
        width=64,
        height=48,
        continuous_rendering=False,
    )
    document = application.document
    assert application.render_frame()
    pixels = application.read_frame_rgba_float()
    assert pixels.shape == (48, 64, 4)
    assert pixels.dtype == np.float32

    text_input = document.create_text_input()
    assert document.add_root(text_input.handle)
    assert document.set_focus(text_input.handle)
    application.push_text("headless")
    assert application.pump_events() == 1
    assert text_input.text == "headless"

    commands = CommandModel()
    commands.append(CommandData("redo", "Redo", shortcut="Ctrl+Y"))
    menu_bar = document.create_menu_bar()
    menu_bar.entries = [MenuBarEntry("edit", "Edit", commands)]
    assert document.add_root(menu_bar.handle)
    activations = []
    menu_bar.connect_activated(
        lambda _menu, _command, command: activations.append(command.stable_id)
    )
    application.set_unhandled_key_handler(menu_bar.dispatch_shortcut)
    application.push_key(ord("Y"), modifiers=ModifierFlag.Ctrl)
    assert application.pump_events() == 1
    assert activations == ["redo"]

    lease = DynamicTextureLease(application)
    from termin.graphics import TextureEncoding

    lease.set_rgba8(np.full((2, 3, 4), 127, dtype=np.uint8), TextureEncoding.SRGB)
    assert not lease.empty
    application.request_close()
    application.close()
    assert lease.closed
    assert not document.valid


def test_installed_sdk_offscreen_consumer_has_no_window_dependency():
    sdk_root = Path(os.environ["TERMIN_SDK"]).resolve()
    environment = os.environ.copy()
    environment.pop("DISPLAY", None)
    environment.pop("WAYLAND_DISPLAY", None)
    environment.update(
        {
            "PYTHONHOME": str(sdk_root / "__invalid_python_home__"),
            "PYTHONPATH": str(sdk_root / "__invalid_python_path__"),
            "PYTHONUSERBASE": str(sdk_root / "__invalid_user_base__"),
        }
    )
    script = """
import sys
from termin.gui_native import OffscreenGuiComposition
assert "termin.display" not in sys.modules
assert "termin.gui_native._gui_native_window" not in sys.modules
application = OffscreenGuiComposition(width=32, height=24, continuous_rendering=False)
assert application.render_frame()
assert application.read_frame_rgba_float().shape == (24, 32, 4)
application.close()
"""
    result = subprocess.run(
        [str(sdk_root / "bin" / "termin_python"), "-I", "-c", script],
        check=False,
        capture_output=True,
        text=True,
        env=environment,
        cwd=sdk_root,
    )
    assert result.returncode == 0, result.stderr
