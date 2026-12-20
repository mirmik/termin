import json
from pathlib import Path
import re

import pytest

from shaderc_test_helpers import (
    _FAKE_SLANGC_HEADER,
    _resolve_slangc,
    _run_shaderc,
    _shader_tool,
    _spirv_decoration_value,
    _spirv_fixture,
    _write_fake_fxc,
    _write_fake_slangc,
)


def test_slangc_selection_preserves_overrides_and_finds_the_sdk_tool(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch,
) -> None:
    for folder in ("toolchain", "external", "custom"):
        (tmp_path / folder).mkdir()
    tool = "slangc.exe"
    local, external, custom = (
        _write_fake_slangc(tmp_path / folder / tool) for folder in ("toolchain", "external", "custom")
    )

    monkeypatch.delenv("TERMIN_SLANGC", raising=False)
    monkeypatch.setenv("PATH", str(tmp_path / "empty"))
    assert _shader_tool("TERMIN_SLANGC", local, search_path=True) == local
    monkeypatch.setenv("PATH", str(external.parent))
    assert _shader_tool("TERMIN_SLANGC", local, search_path=True) == external
    assert _shader_tool("TERMIN_SLANGC", local) == local

    monkeypatch.setenv("TERMIN_SLANGC", str(custom))
    assert _shader_tool("TERMIN_SLANGC", local, search_path=True) == custom
    monkeypatch.setenv("TERMIN_SLANGC", str(tmp_path / "missing"))
    with pytest.raises(pytest.fail.Exception, match="TERMIN_SLANGC"):
        _shader_tool("TERMIN_SLANGC", local, search_path=True)


def test_termin_shaderc_help_describes_compile_debug_options() -> None:
    result = _run_shaderc(["--help"])

    assert result.returncode == 0
    assert result.stderr == ""
    assert "termin_shaderc - Termin shader artifact compiler" in result.stdout
    assert "termin_shaderc compile [options]" in result.stdout
    assert "--slangc <path>" in result.stdout
    assert "--fxc <path>" in result.stdout
    assert "--wgsl-validator <path>" in result.stdout
    assert "opengl330" in result.stdout
    assert "webgl2" in result.stdout
    assert "--include-dir <dir>" in result.stdout
    assert "--default-scope <scope>" in result.stdout
    assert "<output>.layout.json" in result.stdout
    assert "<output>.artifact" in result.stdout
    assert '[[TerminScope("frame|pass|material|draw|transient")]]' in result.stdout


def test_termin_shaderc_compile_help_is_successful() -> None:
    direct = _run_shaderc(["compile", "--help"])
    topic = _run_shaderc(["help", "compile"])

    assert direct.returncode == 0
    assert topic.returncode == 0
    assert direct.stdout == topic.stdout
    assert "Compile options:" in direct.stdout
    assert "Examples:" in direct.stdout
    assert "--layout-scheme" not in direct.stdout


def test_termin_shaderc_requires_explicit_source_language(tmp_path: Path) -> None:
    source = tmp_path / "shader.frag"
    source.write_text("void main() {}\n", encoding="utf-8")

    result = _run_shaderc(
        [
            "compile",
            "--target",
            "vulkan",
            "--stage",
            "fragment",
            "--input",
            str(source),
            "--output",
            str(tmp_path / "shader.frag.spv"),
        ]
    )

    assert result.returncode == 2
    assert "--language glsl|slang" in result.stderr


def test_termin_shaderc_patches_d3d11_fragment_struct_input_with_sv_position(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "struct FragmentInput { float2 uv : TEXCOORD0; };\n"
        "[shader(\"fragment\")] float4 fs_main(FragmentInput input) : SV_Target0 {\n"
        "    return float4(input.uv, 0.0, 1.0);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.ps.cso"
    fake_slangc = tmp_path / "fake_slangc.py"
    fake_slangc.write_text(
        _FAKE_SLANGC_HEADER
        + "out = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])\n"
        "reflection = pathlib.Path(sys.argv[sys.argv.index('-reflection-json') + 1])\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        "out.write_text(\n"
        "    'struct FragmentInput_0\\n'\n"
        "    '{\\n'\n"
        "    '    float2 uv_0 : TEXCOORD0;\\n'\n"
        "    '};\\n'\n"
        "    'float4 fs_main(FragmentInput_0 input_0) : SV_Target0\\n'\n"
        "    '{\\n'\n"
        "    '    return float4(input_0.uv_0, 0.0, 1.0);\\n'\n"
        "    '}\\n',\n"
        "    encoding='utf-8')\n"
        "reflection.write_text(json.dumps({'parameters': []}), encoding='utf-8')\n",
        encoding="utf-8",
    )
    fake_slangc.chmod(0o755)
    fake_fxc = _write_fake_fxc(tmp_path / "fake_fxc.py")

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "d3d11",
            "--stage",
            "fragment",
            "--entry",
            "fs_main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(fake_slangc),
            "--fxc",
            str(fake_fxc),
        ],
        env={"TERMIN_SHADERC_KEEP_INTERMEDIATE": "1"},
    )

    assert result.returncode == 0, result.stderr
    hlsl = Path(str(output) + ".hlsl").read_text(encoding="utf-8")
    assert "float4 __termin_screen_pos : SV_Position;" in hlsl
    assert hlsl.index("__termin_screen_pos") < hlsl.index("float2 uv_0")


def test_termin_shaderc_rejects_invalid_default_scope(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("[shader(\"fragment\")] float4 main() : SV_Target0 { return 1; }\n", encoding="utf-8")
    output = tmp_path / "out.spv"

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "fragment",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--default-scope",
            "materialish",
        ]
    )

    assert result.returncode == 2
    assert "invalid --default-scope value 'materialish'" in result.stderr
    assert not output.exists()


def test_termin_shaderc_invokes_fake_slangc_for_vulkan(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("[shader(\"vertex\")] void main() {}\n", encoding="utf-8")
    output = tmp_path / "out.spv"
    args_path = tmp_path / "slang_args.json"
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py")

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "vertex",
            "--entry",
            "main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(fake_slangc),
        ],
        env={"FAKE_SLANGC_ARGS": str(args_path)},
    )

    assert result.returncode == 0, result.stderr
    assert output.read_bytes() == _spirv_fixture()
    assert not (tmp_path / "out.spv.reflection.json").exists()
    slang_args = json.loads(args_path.read_text(encoding="utf-8"))
    assert slang_args[0] == str(shader)
    assert slang_args[slang_args.index("-entry") + 1] == "main"
    assert slang_args[slang_args.index("-stage") + 1] == "vertex"
    assert slang_args[slang_args.index("-target") + 1] == "spirv"
    assert "-matrix-layout-column-major" in slang_args
    assert slang_args[slang_args.index("-reflection-json") + 1] == str(output) + ".reflection.json"
    assert slang_args[slang_args.index("-profile") + 1] == "spirv_1_5"
    assert "-DTERMIN_NATIVE_CLIP_DEPTH_NEGATIVE_ONE_TO_ONE=0" in slang_args
    assert "-DTERMIN_MAX_SHADOW_SAMPLERS=16" in slang_args
    assert slang_args[slang_args.index("-o") + 1] == str(output)
    include_values = [
        slang_args[i + 1]
        for i, value in enumerate(slang_args[:-1])
        if value == "-I"
    ]
    assert str(tmp_path) in include_values


def test_builtin_shadow_helper_compiles_with_filtering_and_cascades(tmp_path: Path) -> None:
    slangc = _resolve_slangc()

    source_root = (
        Path(__file__).resolve().parents[3]
        / "termin-graphics"
        / "resources"
        / "builtin_shaders"
    )
    shader = tmp_path / "shadow-smoke.slang"
    shader.write_text(
        "import termin_shadows;\n"
        "struct FragmentInput { float3 world_pos : TEXCOORD0; };\n"
        "[shader(\"fragment\")]\n"
        "float4 fs_main(FragmentInput input) : SV_Target0 {\n"
        "    float visibility = compute_shadow_auto(0, input.world_pos);\n"
        "    return float4(visibility, visibility, visibility, 1.0);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "shadow-smoke.spv"

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "fragment",
            "--entry",
            "fs_main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(slangc),
            "--include-dir",
            str(source_root),
        ]
    )

    assert result.returncode == 0, result.stderr
    assert output.is_file()
    assert Path(f"{output}.layout.json").is_file()


@pytest.mark.parametrize(("target", "shadow_count"), [("opengl", 16), ("opengl330", 8), ("webgl2", 8)])
def test_gl_shadow_array_and_ibl_share_program_texture_units(
    tmp_path: Path, target: str, shadow_count: int
) -> None:
    slangc = _resolve_slangc()

    source_root = (
        Path(__file__).resolve().parents[3]
        / "termin-graphics"
        / "resources"
        / "builtin_shaders"
    )
    fragment = tmp_path / "shadow-budget.frag.slang"
    fragment.write_text(
        "import termin_shadows;\n"
        "import termin_ibl;\n"
        "import termin_standard_pbr;\n"
        "import termin_sky_visibility;\n"
        "struct FragmentInput { float3 world_pos : TEXCOORD0; };\n"
        "[shader(\"fragment\")]\n"
        "float4 fs_main(FragmentInput input) : SV_Target0 {\n"
        "    float visibility = compute_shadow_auto(0, input.world_pos);\n"
        "    float4 baked = sample_baked_lighting(input.world_pos, normalize(input.world_pos));\n"
        "    float3 diffuse = sample_ibl_diffuse_irradiance(input.world_pos) * baked.r + baked.gba;\n"
        "    float3 specular = sample_ibl_prefiltered_specular(input.world_pos, 1.0);\n"
        "    float2 brdf = sample_ibl_brdf(abs(normalize(input.world_pos).z), 1.0 / 6.0);\n"
        "    return float4((diffuse + specular * (brdf.x + brdf.y)) * visibility, 1.0);\n"
        "}\n",
        encoding="utf-8",
    )
    vertex = tmp_path / "shadow-budget.vert.slang"
    vertex.write_text(
        "import termin_ibl;\n"
        'typedef Sampler2D OffsetSampler;\n'
        '[[TerminScope("transient")]] OffsetSampler vertex_offset;\n'
        '#if 0\nSampler2D unused_textures[32];\n#endif\n'
        "struct VertexOutput { float4 position : SV_Position; float3 world_pos : TEXCOORD0; };\n"
        '[shader("vertex")] VertexOutput vs_main(float3 p : POSITION) {\n'
        "    VertexOutput o;\n"
        "    o.world_pos = p + sample_ibl_prefiltered_specular(p, 1.0);\n"
        "    o.position = float4(o.world_pos + vertex_offset.SampleLevel(p.xy, 0).xyz, 1.0);\n"
        "    return o;\n"
        "}\n",
        encoding="utf-8",
    )
    bindings = {}
    for stage, source, entry in (("fragment", fragment, "fs_main"), ("vertex", vertex, "vs_main")):
        output = tmp_path / f"{stage}.glsl"
        result = _run_shaderc([
            "compile", "--language", "slang", "--target", target,
            "--stage", stage, "--entry", entry, "--input", str(source), "--output", str(output),
            "--slangc", str(slangc), "--include-dir", str(source_root),
            "--program-source", str(fragment), "--program-source", str(vertex),
        ])
        assert result.returncode == 0, result.stderr
        layout = json.loads(Path(f"{output}.layout.json").read_text(encoding="utf-8"))
        bindings[stage] = {
            r["name"]: r["binding"] for r in layout["resources"] if r["kind"] == "texture"
        }
        glsl = output.read_text(encoding="utf-8")
        if stage == "fragment":
            assert re.search(rf"sampler2DShadow\s+shadow_maps(?:_0)?\[{shadow_count}\]", glsl)
        if target == "opengl":
            for name, binding in bindings[stage].items():
                assert re.search(
                    rf"layout\s*\(\s*binding\s*=\s*{binding}\s*\)\s*uniform\s+sampler2D(?:Shadow)?\s+{name}_0\b",
                    glsl,
                )

    textures = bindings["fragment"]
    shadow_slots = range(textures["shadow_maps"], textures["shadow_maps"] + shadow_count)
    scalar_slots = {
        textures["ibl_brdf_lut"], textures["ibl_prefiltered_specular"], textures["sky_visibility"],
        bindings["vertex"]["vertex_offset"],
    }
    assert len(scalar_slots) == 4
    assert scalar_slots.isdisjoint(shadow_slots)
    assert bindings["vertex"]["ibl_prefiltered_specular"] == textures["ibl_prefiltered_specular"]
    if target in {"opengl330", "webgl2"}:
        assert max(*scalar_slots, shadow_slots[-1]) < 16


@pytest.mark.parametrize("target", ["opengl330", "webgl2"])
@pytest.mark.parametrize("receiver", ["lightmap", "probes", "deferred"])
def test_standard_lighting_within_sixteen_texture_units(tmp_path: Path, target: str, receiver: str) -> None:
    source_root = Path(__file__).resolve().parents[2] / "resources" / "builtin_shaders"
    source = tmp_path / f"{receiver}.frag.slang"
    fragment = """import termin_prelude;
import termin_standard_pbr;
import termin_shadows;
#ifdef LIGHTMAPPED
import termin_lightmap;
#else
import termin_sky_visibility;
#endif
[[TerminScope("material")]] Sampler2D base_color;
[[TerminScope("material")]] Sampler2D normal;
[[TerminScope("material")]] Sampler2D metal_rough;
[[TerminScope("material")]] Sampler2D emission;
[[TerminScope("material")]] Sampler2D ao;
struct FragmentInput { float3 world_pos : TEXCOORD0; };
[shader("fragment")]
float4 fs_main(FragmentInput input, [[vk::location(6)]] float2 lightmap_uv : TEXCOORD6) : SV_Target0 {
    float2 uv = input.world_pos.xy;
    StandardPbrLighting surface = prepare_standard_pbr_lighting(base_color.Sample(uv).rgb, normal.Sample(uv).rgb,
        metal_rough.Sample(uv).b, metal_rough.Sample(uv).g, ao.Sample(uv).r, input.world_pos);
#ifdef LIGHTMAPPED
    float3 lit = lightmap_diffuse(lightmap_uv, surface.base_color, surface.metallic, surface.occlusion)
        + standard_pbr_environment_specular(surface);
#else
    float3 lit = standard_pbr_indirect_lighting(surface, sample_baked_lighting(input.world_pos, surface.normal));
#endif
    return float4(lit + emission.Sample(uv).rgb, compute_shadow_auto(0, input.world_pos));
}
"""
    if receiver == "deferred":
        source = source_root / "termin-engine-standard-deferred-lighting.frag.slang"
    else:
        source.write_text(("#define LIGHTMAPPED 1\n" if receiver == "lightmap" else "") + fragment, encoding="utf-8")
    output = tmp_path / f"{receiver}.glsl"
    result = _run_shaderc([
        "compile", "--language", "slang", "--target", target,
        "--stage", "fragment", "--entry", "fs_main", "--input", str(source), "--output", str(output),
        "--slangc", str(_resolve_slangc()), "--include-dir", str(source_root),
    ])
    assert result.returncode == 0, result.stderr
    layout = json.loads(Path(f"{output}.layout.json").read_text(encoding="utf-8"))
    textures = {r["name"]: r["binding"] for r in layout["resources"] if r["kind"] == "texture"}
    assert ("lightmap" in textures) == (receiver == "lightmap")
    assert ("sky_visibility" in textures) == (receiver != "lightmap")
    assert {"ibl_prefiltered_specular", "ibl_brdf_lut"} <= textures.keys()
    assert "ibl_diffuse_irradiance" not in textures
    first_shadow = textures.pop("shadow_maps")
    assert len(textures) == 8
    assert set(textures.values()) | set(range(first_shadow, first_shadow + 8)) == set(range(16))
    if receiver == "lightmap":
        assert re.search(r"in\s+(?:highp\s+)?vec2\s+termin_varying_6\b", output.read_text(encoding="utf-8"))


@pytest.mark.parametrize(
    ("target", "stage", "entry", "source_name", "version_line", "expects_clip_remap"),
    [
        ("opengl330", "vertex", "vs_main", "termin-engine-canvas2d-solid.slang", "#version 330", True),
        ("webgl2", "vertex", "vs_main", "termin-engine-canvas2d-solid.slang", "#version 300 es", True),
        ("webgl2", "fragment", "fs_main", "termin-engine-canvas2d-texture.slang", "#version 300 es", False),
    ],
)
def test_constrained_gl_targets_cross_compile_real_slang(
    tmp_path: Path,
    target: str,
    stage: str,
    entry: str,
    source_name: str,
    version_line: str,
    expects_clip_remap: bool,
) -> None:
    slangc = _resolve_slangc()

    source_root = (
        Path(__file__).resolve().parents[3]
        / "termin-graphics"
        / "resources"
        / "builtin_shaders"
    )
    output = tmp_path / f"canvas.{stage}.glsl"
    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            target,
            "--stage",
            stage,
            "--entry",
            entry,
            "--input",
            str(source_root / source_name),
            "--output",
            str(output),
            "--slangc",
            str(slangc),
            "--include-dir",
            str(source_root),
        ]
    )

    assert result.returncode == 0, result.stderr
    source = output.read_text(encoding="utf-8")
    assert source.startswith(version_line + "\n")
    assert "layout(binding" not in source
    if expects_clip_remap:
        assert re.search(r"\.y\s*=\s*-.*\.y", source)
        assert re.search(r"\.z\s*=\s*\(2\.0\s*\*.*\.z\)\s*-.*\.w", source)
    layout = json.loads(Path(f"{output}.layout.json").read_text(encoding="utf-8"))
    assert layout["target"] == target
    if target == "webgl2" and stage == "fragment":
        assert "uniform highp sampler2D u_texture;" in source
        texture = next(resource for resource in layout["resources"] if resource["name"] == "u_texture")
        assert texture["binding"] == 0


def test_opengl330_cross_stage_varying_names_match(tmp_path: Path) -> None:
    slangc = _resolve_slangc()

    source_root = Path(__file__).resolve().parents[3] / "termin-graphics" / "resources" / "builtin_shaders"
    source = source_root / "termin-engine-canvas2d-texture.slang"
    declarations: dict[str, str] = {}
    for stage, entry, qualifier in (("vertex", "vs_main", "out"), ("fragment", "fs_main", "in")):
        output = tmp_path / f"canvas.{stage}.glsl"
        result = _run_shaderc(
            [
                "compile",
                "--language",
                "slang",
                "--target",
                "opengl330",
                "--stage",
                stage,
                "--entry",
                entry,
                "--input",
                str(source),
                "--output",
                str(output),
                "--slangc",
                str(slangc),
                "--include-dir",
                str(source_root),
            ]
        )
        assert result.returncode == 0, result.stderr
        match = re.search(rf"\b{qualifier}\s+vec2\s+(termin_varying_\d+)\s*;", output.read_text(encoding="utf-8"))
        assert match
        declarations[stage] = match.group(1)

    assert declarations["vertex"] == declarations["fragment"]


@pytest.mark.parametrize("target", ["opengl330", "webgl2"])
def test_constrained_gl_program_resources_share_one_binding_universe(
    tmp_path: Path, target: str
) -> None:
    slangc = _resolve_slangc()

    vertex = tmp_path / "program.vert.slang"
    fragment = tmp_path / "program.frag.slang"
    source_root = Path(__file__).resolve().parents[3] / "termin-graphics" / "resources" / "builtin_shaders"
    vertex.write_text(
        "import termin_prelude;\n"
        "struct FrameData { float4x4 view_projection; };\n"
        "struct DrawData { float4x4 model; };\n"
        "struct TexturedPush { float4 tint; };\n"
        "[[TerminScope(\"frame\")]] ConstantBuffer<FrameData> per_frame;\n"
        "[[TerminScope(\"draw\")]] ConstantBuffer<DrawData> draw_data;\n"
        "[[TerminScope(\"draw\")]] ConstantBuffer<TexturedPush> textured_push;\n"
        "[shader(\"vertex\")] float4 vs_main(float3 position : POSITION) : SV_Position {\n"
        "  return mul(per_frame.view_projection, mul(draw_data.model, float4(position, 1.0))) + textured_push.tint * 0.0;\n"
        "}\n",
        encoding="utf-8",
    )
    fragment.write_text(
        "import termin_prelude;\n"
        "struct MaterialData { float4 color; };\n"
        "[[TerminScope(\"material\")]] ConstantBuffer<MaterialData> material;\n"
        "[shader(\"fragment\")] float4 fs_main() : SV_Target0 { return material.color; }\n",
        encoding="utf-8",
    )

    layouts: list[dict] = []
    for stage, entry, source in (
        ("vertex", "vs_main", vertex),
        ("fragment", "fs_main", fragment),
    ):
        output = tmp_path / f"program.{stage}.glsl"
        result = _run_shaderc(
            [
                "compile",
                "--language",
                "slang",
                "--target",
                target,
                "--stage",
                stage,
                "--entry",
                entry,
                "--input",
                str(source),
                "--output",
                str(output),
                "--slangc",
                str(slangc),
                "--include-dir",
                str(source_root),
                "--program-source",
                str(vertex),
                "--program-source",
                str(fragment),
            ]
        )
        assert result.returncode == 0, result.stderr
        layouts.append(json.loads(Path(f"{output}.layout.json").read_text(encoding="utf-8")))

    bindings = {
        resource["name"]: resource["binding"]
        for layout in layouts
        for resource in layout["resources"]
        if resource["kind"] == "constant_buffer"
    }
    assert set(bindings) == {"per_frame", "draw_data", "textured_push", "material"}
    assert len(set(bindings.values())) == 4


def test_termin_shaderc_rejects_split_slang_texture_resources_for_vulkan(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "Texture2D<float4> albedo_texture;\n"
        "SamplerState linear_sampler;\n"
        "[shader(\"fragment\")] float4 main(float2 uv : TEXCOORD0) : SV_Target0 {\n"
        "    return albedo_texture.Sample(linear_sampler, uv);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.spv"
    fake_slangc = tmp_path / "fake_slangc.py"
    fake_slangc.write_text(
        _FAKE_SLANGC_HEADER
        + "out = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])\n"
        "reflection = pathlib.Path(sys.argv[sys.argv.index('-reflection-json') + 1])\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        f"out.write_bytes({_spirv_fixture('albedo_texture', 'linear_sampler')!r})\n"
        "reflection.write_text(json.dumps({\n"
        "    'parameters': [\n"
        "        {\n"
        "            'name': 'albedo_texture',\n"
        "            'binding': {'kind': 'shaderResource', 'index': 0},\n"
        "            'type': {'kind': 'resource', 'baseShape': 'texture2D'},\n"
        "        },\n"
        "        {\n"
        "            'name': 'linear_sampler',\n"
        "            'binding': {'kind': 'samplerState', 'index': 0},\n"
        "            'type': {'kind': 'samplerState'},\n"
        "        },\n"
        "    ]\n"
        "}), encoding='utf-8')\n",
        encoding="utf-8",
    )
    fake_slangc.chmod(0o755)

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "fragment",
            "--entry",
            "main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(fake_slangc),
        ]
    )

    assert result.returncode == 1
    assert "does not support split Slang" in result.stderr
    assert not (tmp_path / "out.spv.reflection.json").exists()


def test_termin_shaderc_normalizes_slang_sampler2d_register_resource_layout(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        "Sampler2D albedo_texture : register(t7, space2);\n"
        "[shader(\"fragment\")] float4 main(float2 uv : TEXCOORD0) : SV_Target0 {\n"
        "    return albedo_texture.Sample(uv);\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "out.spv"
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py", spirv_resources=("albedo_texture",))

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "fragment",
            "--entry",
            "main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(fake_slangc),
        ]
    )

    assert result.returncode == 0, result.stderr
    assert _spirv_decoration_value(output, 1, 33) == 7
    layout = json.loads((tmp_path / "out.spv.layout.json").read_text(encoding="utf-8"))
    assert layout["resources"] == [
        {
            "name": "albedo_texture",
            "kind": "texture",
            "scope": "unscoped",
            "set": 0,
            "binding": 7,
            "stage_mask": 2,
            "size": 0,
        },
    ]


def test_termin_shaderc_can_override_slang_matrix_layout(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("[shader(\"vertex\")] void main() {}\n", encoding="utf-8")
    output = tmp_path / "out.spv"
    args_path = tmp_path / "slang_args.json"
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py")

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "vertex",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--matrix-layout",
            "row",
            "--slangc",
            str(fake_slangc),
        ],
        env={"FAKE_SLANGC_ARGS": str(args_path)},
    )

    assert result.returncode == 0, result.stderr
    slang_args = json.loads(args_path.read_text(encoding="utf-8"))
    assert "-matrix-layout-row-major" in slang_args
    assert "-matrix-layout-column-major" not in slang_args


def test_termin_shaderc_rejects_unknown_slang_matrix_layout(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("[shader(\"vertex\")] void main() {}\n", encoding="utf-8")
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py")

    result = _run_shaderc([
        "compile",
        "--language",
        "slang",
        "--target",
        "vulkan",
        "--stage",
        "vertex",
        "--input",
        str(shader),
        "--output",
        str(tmp_path / "out.spv"),
        "--matrix-layout",
        "diagonal",
        "--slangc",
        str(fake_slangc),
    ])

    assert result.returncode == 1
    assert "unsupported matrix layout" in result.stderr


def test_termin_shaderc_reports_missing_slangc(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("void main() {}\n", encoding="utf-8")

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "vertex",
            "--input",
            str(shader),
            "--output",
            str(tmp_path / "out.spv"),
        ],
        env={
            "TERMIN_SLANGC": str(tmp_path / "missing_slangc"),
            "XDG_CONFIG_HOME": str(tmp_path / "empty-config"),
            "APPDATA": str(tmp_path / "empty-config"),
        },
    )

    assert result.returncode == 1
    assert "TERMIN_SLANGC points to missing slangc" in result.stderr


def test_termin_shaderc_reads_slangc_from_common_settings(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("void main() {}\n", encoding="utf-8")
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py")
    config_home = tmp_path / "config"
    settings_path = config_home / "termin" / "settings.json"
    settings_path.parent.mkdir(parents=True)
    settings_path.write_text(
        json.dumps({"Shader": {"slangCompiler": str(fake_slangc)}}),
        encoding="utf-8",
    )

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "vertex",
            "--input",
            str(shader),
            "--output",
            str(tmp_path / "out.spv"),
        ],
        env={
            "XDG_CONFIG_HOME": str(config_home),
            "APPDATA": str(config_home),
            "TERMIN_SLANGC": "",
        },
    )

    assert result.returncode == 0, result.stderr


def test_termin_shaderc_propagates_slangc_failure(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text("void main() {}\n", encoding="utf-8")
    fake_slangc = _write_fake_slangc(tmp_path / "fake_slangc.py", exit_code=7)

    result = _run_shaderc([
        "compile",
        "--language",
        "slang",
        "--target",
        "vulkan",
        "--stage",
        "vertex",
        "--input",
        str(shader),
        "--output",
        str(tmp_path / "out.spv"),
        "--slangc",
        str(fake_slangc),
    ])

    assert result.returncode == 1
    assert "slangc failed with exit code 7" in result.stderr


@pytest.mark.parametrize("reflection", [None, "", "{", "{}", '{"parameters": null}'])
def test_slang_compilation_rejects_missing_or_broken_reflection(tmp_path: Path, reflection: str | None) -> None:
    source = tmp_path / "test.slang"
    source.write_text("void main() {}\n", encoding="utf-8")
    output = tmp_path / "out.spv"
    fake_slangc = tmp_path / "fake_slangc.py"
    fake_slangc.write_text(
        _FAKE_SLANGC_HEADER
        + f"pathlib.Path(sys.argv[sys.argv.index('-o') + 1]).write_bytes({_spirv_fixture()!r})\n"
        + f"reflection = {reflection!r}\n"
        "if reflection is not None:\n"
        "    pathlib.Path(sys.argv[sys.argv.index('-reflection-json') + 1]).write_text(reflection)\n",
        encoding="utf-8",
    )
    fake_slangc.chmod(0o755)
    result = _run_shaderc([
        "compile", "--language", "slang", "--target", "vulkan", "--stage", "vertex",
        "--input", str(source), "--output", str(output), "--slangc", str(fake_slangc),
    ])
    assert result.returncode == 1
    assert "Slang reflection" in result.stderr
    assert not output.exists()
    assert not output.with_suffix(".spv.layout.json").exists()


def test_slang_semantic_error_stops_before_reflection_then_compiles_after_edit(tmp_path: Path) -> None:
    source = tmp_path / "edit.frag.slang"
    output = tmp_path / "edit.spv"
    args = [
        "compile", "--language", "slang", "--target", "vulkan", "--stage", "fragment",
        "--entry", "fs_main", "--input", str(source), "--output", str(output),
        "--slangc", str(_resolve_slangc()),
    ]
    invalid = """[shader("fragment")]
float4 fs_main() : SV_Target {
    float3 ink = float3(1);
    float3 ink = float3(0);
    return float4(ink, 1);
}
"""
    source.write_text(invalid, encoding="utf-8")
    failure = _run_shaderc(args)
    assert failure.returncode == 1
    assert "ink" in failure.stderr and "conflicting declaration" in failure.stderr, failure.stderr
    assert "Segmentation fault" not in failure.stderr
    assert "core dumped" not in failure.stderr
    assert "exit code 139" not in failure.stderr
    assert "exit code -11" not in failure.stderr
    assert not list(tmp_path.glob("edit.spv*"))

    source.write_text(invalid.replace("float3 ink = float3(0);", "ink = float3(0);"), encoding="utf-8")
    success = _run_shaderc(args)
    assert success.returncode == 0, success.stderr
    assert output.read_bytes()[:4] == bytes.fromhex("03022307")
    assert output.with_suffix(".spv.layout.json").is_file()


def test_termin_shaderc_rejects_missing_slang_entry_before_invoking_compiler(
    tmp_path: Path,
) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        '[shader("fragment")] float4 fs_main() : SV_Target0 { return 1; }\n',
        encoding="utf-8",
    )
    fake_slangc = tmp_path / "must-not-run.py"
    fake_slangc.write_text("#!/usr/bin/env python3\nraise SystemExit(99)\n", encoding="utf-8")
    fake_slangc.chmod(0o755)

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "vulkan",
            "--stage",
            "fragment",
            "--entry",
            "missing_entry",
            "--input",
            str(shader),
            "--output",
            str(tmp_path / "out.spv"),
            "--slangc",
            str(fake_slangc),
        ]
    )

    assert result.returncode == 1
    assert "Slang entry point 'missing_entry' is not defined" in result.stderr
    assert "exit code 139" not in result.stderr
    assert "Segmentation fault" not in result.stderr
    assert not (tmp_path / "out.spv").exists()
