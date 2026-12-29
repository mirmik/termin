import json
from pathlib import Path

from shaderc_test_helpers import (
    _STRUCTURED_BUFFER,
    _TEXTURE_2D,
    _compile_reflected,
    _constant_buffer,
    _parameter,
    _expected_scoped_binding,
    _run_shaderc,
    _write_fake_slangc,
)


def test_termin_shaderc_invokes_fake_slangc_for_opengl(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("[shader(\"fragment\")] void main() {}\n", encoding="utf-8")
    output = tmp_path / "out.glsl"
    args_path = tmp_path / "slang_args.json"
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py")

    result = _run_shaderc([
        "compile",
        "--language",
        "slang",
        "--target",
        "opengl",
        "--stage",
        "fragment",
        "--input",
        str(shader),
        "--output",
        str(output),
        "--slangc",
        str(fake_slangc),
    ], env={"FAKE_SLANGC_ARGS": str(args_path)})

    assert result.returncode == 0, result.stderr
    assert output.read_bytes() == b"FAKE-glsl"
    slang_args = json.loads(args_path.read_text(encoding="utf-8"))
    assert "-fvk-b-shift" not in slang_args
    assert "-fvk-t-shift" not in slang_args
    assert "-fvk-s-shift" not in slang_args


def test_termin_shaderc_patches_opengl_slang_constant_buffer_bindings(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "struct PerFrame { float4x4 view_projection; };\n"
        "struct DrawData { float4x4 model; };\n"
        "[[TerminScope(\"frame\")]] ConstantBuffer<PerFrame> per_frame;\n"
        "[[TerminScope(\"draw\")]] ConstantBuffer<DrawData> draw_data;\n"
        "[shader(\"vertex\")] float4 main(float3 position : POSITION) : SV_Position {\n"
        "    return mul(per_frame.view_projection, mul(draw_data.model, float4(position, 1.0)));\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.vert.glsl"
    result = _compile_reflected(
        shader, output, stage="vertex", target="opengl",
        parameters=(
            _parameter("per_frame", 0, _constant_buffer(64), "frame"),
            _parameter("draw_data", 1, _constant_buffer(64), "draw"),
        ),
        code=(
            b"layout(binding = 0)\nlayout(std140) uniform block_PerFrame_0 { mat4 view_projection; };\n"
            b"layout(binding = 1)\nlayout(std140) uniform block_DrawData_0 { mat4 model; };\n"
        ),
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    per_frame_binding = _expected_scoped_binding(
        "per_frame", "constant_buffer", "frame", target="opengl"
    )
    draw_data_binding = _expected_scoped_binding(
        "draw_data", "constant_buffer", "draw", target="opengl"
    )
    assert f"layout(binding = {per_frame_binding})\nlayout(std140) uniform block_PerFrame_0" in glsl
    assert f"layout(binding = {draw_data_binding})\nlayout(std140) uniform block_DrawData_0" in glsl
    layout = json.loads((tmp_path / "out.vert.glsl.layout.json").read_text(encoding="utf-8"))
    assert [(r["name"], r["binding"]) for r in layout["resources"]] == [
        ("per_frame", per_frame_binding),
        ("draw_data", draw_data_binding),
    ]


def test_termin_shaderc_patches_opengl_slang_transient_texture_bindings(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "[[TerminScope(\"transient\")]] Sampler2D u_font_atlas;\n"
        "[shader(\"fragment\")] float4 main(float2 uv : TEXCOORD0) : SV_Target0 {\n"
        "    return u_font_atlas.Sample(uv);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.frag.glsl"
    result = _compile_reflected(
        shader, output, stage="fragment", target="opengl",
        parameters=(_parameter("u_font_atlas", 0, _TEXTURE_2D, "transient"),),
        code=b"layout(binding = 0) uniform sampler2D u_font_atlas_0;\n",
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    assert "layout(binding = 0) uniform sampler2D u_font_atlas_0" in glsl
    layout = json.loads((tmp_path / "out.frag.glsl.layout.json").read_text(encoding="utf-8"))
    assert [(r["name"], r["scope"], r["binding"]) for r in layout["resources"]] == [
        ("u_font_atlas", "transient", 0),
    ]


def test_termin_shaderc_patches_opengl_slang_material_texture_bindings(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "struct MaterialParams { float4 color; };\n"
        "[[TerminScope(\"material\")]] ConstantBuffer<MaterialParams> material;\n"
        "[[TerminScope(\"material\")]] Sampler2D albedo_texture;\n"
        "[shader(\"fragment\")] float4 main(float2 uv : TEXCOORD0) : SV_Target0 {\n"
        "    return material.color * albedo_texture.Sample(uv);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.frag.glsl"
    result = _compile_reflected(
        shader, output, stage="fragment", target="opengl",
        parameters=(
            _parameter("material", 0, _constant_buffer(16), "material"),
            _parameter("albedo_texture", 1, _TEXTURE_2D, "material"),
        ),
        code=(
            b"layout(binding = 0)\nlayout(std140) uniform block_MaterialParams_0 { vec4 color; };\n"
            b"layout(binding = 1) uniform sampler2D albedo_texture_0;\n"
        ),
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    material_binding = _expected_scoped_binding(
        "material", "constant_buffer", "material", target="opengl"
    )
    assert f"layout(binding = {material_binding})\nlayout(std140) uniform block_MaterialParams_0" in glsl
    assert "layout(binding = 0) uniform sampler2D albedo_texture_0" in glsl
    layout = json.loads((tmp_path / "out.frag.glsl.layout.json").read_text(encoding="utf-8"))
    assert [(r["name"], r["binding"]) for r in layout["resources"]] == [
        ("material", material_binding),
        ("albedo_texture", 0),
    ]


def test_termin_shaderc_packs_opengl_pbr_material_texture_units(tmp_path: Path) -> None:
    texture_names = [
        "u_albedo_texture",
        "u_normal_texture",
        "u_metallic_roughness_texture",
        "u_occlusion_texture",
        "u_emissive_texture",
    ]
    shader = tmp_path / "test.slang"
    shader.write_text(
        "\n".join(f'[[TerminScope("material")]] Sampler2D {name};' for name in texture_names)
        + "\n[shader(\"fragment\")] float4 main(float2 uv : TEXCOORD0) : SV_Target0 {\n"
        + "    return "
        + " + ".join(f"{name}.Sample(uv)" for name in texture_names)
        + ";\n}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.frag.glsl"
    result = _compile_reflected(
        shader, output, stage="fragment", target="opengl",
        parameters=tuple(_parameter(name, i, _TEXTURE_2D, "material") for i, name in enumerate(texture_names)),
        code="".join(
            f"layout(binding = {i}) uniform sampler2D {name}_0;\n" for i, name in enumerate(texture_names)
        ).encode(),
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    layout = json.loads((tmp_path / "out.frag.glsl.layout.json").read_text(encoding="utf-8"))
    assert {r["name"] for r in layout["resources"]} == set(texture_names)
    assert sorted(r["binding"] for r in layout["resources"]) == list(range(len(texture_names)))
    for resource in layout["resources"]:
        assert resource["scope"] == "material"
        assert f'layout(binding = {resource["binding"]}) uniform sampler2D {resource["name"]}_0' in glsl


def test_termin_shaderc_filters_inactive_opengl_slang_reflection_resources(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "struct PerFrame { float4x4 view_projection; };\n"
        "[[TerminScope(\"frame\")]] ConstantBuffer<PerFrame> per_frame;\n"
        "[shader(\"fragment\")] void main() {}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.frag.glsl"
    result = _compile_reflected(
        shader, output, stage="fragment", target="opengl",
        parameters=(_parameter("per_frame", 0, _constant_buffer(64), "frame"),),
        code=b"void main() {}\n",
    )
    assert result.returncode == 0, result.stderr
    layout = json.loads((tmp_path / "out.frag.glsl.layout.json").read_text(encoding="utf-8"))
    assert layout["resources"] == []


def test_termin_shaderc_patches_imported_opengl_slang_constant_buffer_by_instance(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "import termin_lighting;\n"
        "[shader(\"fragment\")] float4 main() : SV_Target0 { return float4(get_light_count()); }\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.frag.glsl"
    result = _compile_reflected(
        shader, output, stage="fragment", target="opengl",
        parameters=(_parameter("lighting", 6, _constant_buffer(16), "pass"),),
        code=b"layout(binding = 6)\nlayout(std140) uniform block_LightingBlock_0 { vec4 data; } lighting_0;\n",
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    lighting_binding = _expected_scoped_binding(
        "lighting", "constant_buffer", "pass", target="opengl"
    )
    assert f"layout(binding = {lighting_binding})\nlayout(std140) uniform block_LightingBlock_0" in glsl
    layout = json.loads((tmp_path / "out.frag.glsl.layout.json").read_text(encoding="utf-8"))
    assert [(r["name"], r["binding"]) for r in layout["resources"]] == [
        ("lighting", lighting_binding)
    ]


def test_termin_shaderc_legalizes_opengl_slang_instance_index_builtin(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "[shader(\"vertex\")] float4 main(uint instance_id : SV_InstanceID) : SV_Position {\n"
        "    return float4(float(instance_id), 0.0, 0.0, 1.0);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.vert.glsl"
    result = _compile_reflected(
        shader, output, stage="vertex", target="opengl",
        parameters=(),
        code=(
            b"#version 460\n"
            b"#extension GL_ARB_shader_draw_parameters : require\n"
            b"void main() { uint instance_id = uint(gl_InstanceIndex - gl_BaseInstance); }\n"
        ),
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    assert glsl.startswith("#version 450\n")
    assert "#extension GL_ARB_shader_draw_parameters : require" in glsl
    assert "gl_InstanceIndex" not in glsl
    assert "uint(gl_InstanceID)" in glsl


def test_termin_shaderc_rejects_unsafe_opengl_slang_version_lowering(
    tmp_path: Path,
) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        '[shader("vertex")] float4 main() : SV_Position { return 0.0; }\n',
        encoding="utf-8",
    )
    output = tmp_path / "out.vert.glsl"
    result = _compile_reflected(
        shader, output, stage="vertex", target="opengl",
        parameters=(), code=b"#version 460\nvoid main() {}\n",
    )
    assert result.returncode == 1
    assert "refusing unsafe version lowering" in result.stderr


def test_termin_shaderc_patches_opengl_slang_storage_buffer_bindings(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "struct InstanceData { float3 position; };\n"
        "[[TerminScope(\"draw\")]] StructuredBuffer<InstanceData> foliage_instances;\n"
        "[shader(\"vertex\")] float4 main(uint instance_id : SV_InstanceID) : SV_Position {\n"
        "    return float4(foliage_instances[instance_id].position, 1.0);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.vert.glsl"
    result = _compile_reflected(
        shader, output, stage="vertex", target="opengl",
        parameters=(_parameter("foliage_instances", 2, _STRUCTURED_BUFFER, "draw"),),
        code=(
            b"layout(std430, binding = 2) readonly buffer StructuredBuffer_InstanceData_t_0 {\n"
            b"    vec4 _data[];\n} foliage_instances_0;\n"
        ),
    )
    assert result.returncode == 0, result.stderr
    glsl = output.read_text(encoding="utf-8")
    foliage_binding = _expected_scoped_binding(
        "foliage_instances", "storage_buffer", "draw", target="opengl"
    )
    assert f"layout(std430, binding = {foliage_binding}) readonly buffer" in glsl
    layout = json.loads((tmp_path / "out.vert.glsl.layout.json").read_text(encoding="utf-8"))
    assert [(r["name"], r["binding"]) for r in layout["resources"]] == [
        ("foliage_instances", foliage_binding),
    ]
