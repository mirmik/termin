import re
from pathlib import Path


_ROOT = Path(__file__).resolve().parents[4]
_GRAPHICS = _ROOT / "graphics/termin-graphics"
_STDLIB = _ROOT / "engine/termin-stdlib/python/termin/stdlib/resources"


def test_builtin_vertex_outputs_use_native_clip_helper() -> None:
    # Output structs usually precede the vertex function. Shared helpers can
    # assign SV_Position without declaring a vertex entry point themselves.
    semantic = re.compile(r"\b(\w+)\s*:\s*SV_Position\b")
    assignment = re.compile(r"\.(\w+)\s*=(?!=)\s*")
    native_clip = re.compile(r"termin_to_native_clip\s*\(")
    failures: list[str] = []
    for directory in (
        _GRAPHICS / "resources/builtin_shaders",
        _STDLIB / "slang",
        _STDLIB / "shaders",
    ):
        checked = 0
        for path in sorted(directory.iterdir()):
            if path.suffix not in {".slang", ".shader"}:
                continue
            text = path.read_text(encoding="utf-8")
            fields = set(semantic.findall(text))
            for match in assignment.finditer(text):
                if match[1] not in fields:
                    continue
                checked += 1
                if native_clip.match(text, match.end()):
                    continue
                number = text.count("\n", 0, match.start()) + 1
                line = text.splitlines()[number - 1]
                failures.append(f"{path.relative_to(_ROOT)}:{number}: {line.strip()}")
        assert checked, f"No SV_Position assignments checked in {directory}"

    assert not failures, (
        "SV_Position assignments must use termin_to_native_clip:\n"
        + "\n".join(failures)
    )


def test_ground_grid_uses_zero_to_one_depth_contract() -> None:
    path = (
        _GRAPHICS
        / "resources"
        / "builtin_shaders"
        / "termin-engine-ground-grid.slang"
    )
    text = path.read_text(encoding="utf-8")

    assert "return clip.z / clip.w;" in text
    assert "(clip.z / clip.w) * 0.5 + 0.5" not in text
    assert "float linear_depth = mul(GridParams.u_view, float4(pos, 1.0)).y;" in text
    assert "ndc_depth" not in text


def test_opengl_clip_control_is_validated_and_centralized() -> None:
    root = _GRAPHICS / "src" / "tgfx2" / "opengl"
    device_source = (root / "opengl_render_device.cpp").read_text(encoding="utf-8")
    command_source = (root / "opengl_command_list.cpp").read_text(encoding="utf-8")
    operations_source = (root / "gl_platform_operations.cpp").read_text(encoding="utf-8")
    coordinates_source = (root / "gl_coordinates.cpp").read_text(encoding="utf-8")

    assert "glClipControl(" not in device_source
    assert "\n        glClipControl(" not in command_source
    assert "glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE)" in operations_source
    assert "glGetIntegerv(GL_CLIP_ORIGIN, &origin)" in operations_source
    assert "glGetIntegerv(GL_CLIP_DEPTH_MODE, &depth_mode)" in operations_source
    assert "apply_clip_space_contract(error)" in device_source
    assert "throw std::runtime_error" in device_source
    stale_drain = operations_source.index("for (GLenum stale = glGetError()")
    clip_control_call = operations_source.index("glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE)")
    apply_error_check = operations_source.index("const GLenum apply_error = glGetError()")
    assert stale_drain < clip_control_call < apply_error_check
    assert "pre-existing error" in operations_source

    assert "wglGetProcAddress" not in command_source
    assert "device_.enforce_clip_space_contract();" in command_source
    assert "gl_native_framebuffer_rect(" in command_source
    assert "framebuffer_height - (top_left_rect.y + top_left_rect.height)" in coordinates_source


def test_constrained_gl_prelude_remaps_y_and_depth() -> None:
    prelude = (
        _GRAPHICS
        / "resources"
        / "builtin_shaders"
        / "termin_prelude.slang"
    ).read_text(encoding="utf-8")

    assert "#if TERMIN_NATIVE_CLIP_Y_UP" in prelude
    assert "clip.y = -clip.y;" in prelude
    assert "#if TERMIN_NATIVE_CLIP_DEPTH_NEGATIVE_ONE_TO_ONE" in prelude
    assert "clip.z = 2.0 * clip.z - clip.w;" in prelude
