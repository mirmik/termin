import json
import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from shaderc_test_helpers import _resolve_slangc, _write_fake_fxc


def _repo_root() -> Path:
    return Path(__file__).resolve().parents[4]


def _termin_shaderc() -> Path:
    binary_names = ["termin_shaderc.exe", "termin_shaderc"] if os.name == "nt" else ["termin_shaderc"]
    candidates: list[Path] = []
    explicit = os.environ.get("TERMIN_SHADERC")
    if explicit:
        candidates.append(Path(explicit))
    root = _repo_root()
    candidate_dirs = [
        root / "build" / "Release" / "bin" / "Release",
        root / "build" / "Release" / "bin",
        root / "sdk" / "bin",
    ]
    candidates.extend(candidate_dir / name for candidate_dir in candidate_dirs for name in binary_names)
    sdk = os.environ.get("TERMIN_SDK")
    if sdk:
        candidates.extend(Path(sdk) / "bin" / name for name in binary_names)
    for candidate in candidates:
        if candidate.exists():
            return candidate
    pytest.skip("termin_shaderc binary is not available in this test environment")


def _resolve_fxc() -> Path:
    explicit = os.environ.get("TERMIN_FXC")
    if explicit:
        if not Path(explicit).is_file():
            pytest.fail(f"TERMIN_FXC points to a missing executable: {explicit}")
        return Path(explicit)
    found = shutil.which("fxc")
    if found:
        return Path(found)
    if os.name != "nt":
        pytest.skip("set TERMIN_FXC to a working FXC command to compile D3D11 artifacts")
    program_files_x86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    kit_bin = Path(program_files_x86) / "Windows Kits" / "10" / "bin"
    candidates = sorted(kit_bin.glob(r"*\x64\fxc.exe"))
    if candidates:
        return candidates[-1]
    pytest.skip("fxc.exe is not available")


def _builtin_shader_stage_jobs() -> list[tuple[Path, str, str]]:
    source_root = _repo_root() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders"
    attr_re = re.compile(r'\[shader\("(?P<stage>vertex|fragment|geometry|compute)"\)\]')
    entry_re = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)\s*\(")
    jobs: list[tuple[Path, str, str]] = []
    for path in sorted(source_root.glob("*.slang")):
        text = path.read_text(encoding="utf-8")
        for match in attr_re.finditer(text):
            search_window = text[match.end():match.end() + 300]
            entry_match = entry_re.search(search_window)
            assert entry_match is not None, f"could not infer entry point for {path.name}"
            jobs.append((path, match.group("stage"), entry_match.group(1)))
    assert jobs, "no builtin Slang shader stages were discovered"
    return jobs


def test_builtin_slang_shaders_compile_to_d3d11_cso(tmp_path: Path) -> None:
    shaderc = _termin_shaderc()
    slangc = _resolve_slangc()
    fxc = _resolve_fxc()
    source_root = _repo_root() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders"
    stage_suffix = {
        "vertex": "vs",
        "fragment": "ps",
        "geometry": "gs",
        "compute": "cs",
    }

    failures: list[str] = []
    for source, stage, entry in _builtin_shader_stage_jobs():
        suffix = stage_suffix[stage]
        output = tmp_path / "shaders" / "d3d11" / f"{source.stem}.{entry}.{suffix}.cso"
        result = subprocess.run(
            [
                str(shaderc),
                "compile",
                "--language",
                "slang",
                "--target",
                "d3d11",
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
                "--fxc",
                str(fxc),
                "--include-dir",
                str(source_root),
                "--debug-name",
                f"{source.name}:{stage}:{entry}",
            ],
            text=True,
            capture_output=True,
            check=False,
        )
        if result.returncode != 0 or not output.is_file() or not Path(str(output) + ".layout.json").is_file():
            failures.append(
                f"{source.name}:{stage}:{entry} rc={result.returncode}\n"
                f"stdout:\n{result.stdout}\n"
                f"stderr:\n{result.stderr}"
            )
        elif not output.read_bytes().startswith(b"DXBC"):
            failures.append(f"{source.name}:{stage}:{entry} did not produce FXC bytecode")

    assert not failures, "\n\n".join(failures)


def _run_stage(
    stage: str, entry: str, source: Path, artifact: Path, program_sources: tuple[Path, ...] = ()
) -> subprocess.CompletedProcess[str]:
    args = [
        str(_termin_shaderc()), "compile",
        "--language", "slang",
        "--target", "d3d11",
        "--stage", stage,
        "--entry", entry,
        "--input", str(source),
        "--output", str(artifact),
        "--slangc", str(_resolve_slangc()),
        "--fxc", str(_resolve_fxc()),
        "--include-dir", str(_repo_root() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders"),
    ]
    for path in program_sources:
        args.extend(["--program-source", str(path)])
    return subprocess.run(args, text=True, capture_output=True, check=False)


def _compile_stage(
    stage: str, entry: str, source: Path, artifact: Path, program_sources: tuple[Path, ...] = ()
) -> tuple[dict, str]:
    result = _run_stage(stage, entry, source, artifact, program_sources)
    diagnostics = result.stdout + result.stderr
    assert result.returncode == 0, diagnostics
    assert artifact.is_file()
    return json.loads(Path(f"{artifact}.layout.json").read_text(encoding="utf-8")), diagnostics


@pytest.fixture
def d3d11_sources(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    # Program placement and HLSL patching run before FXC, also on Linux.
    # When a real SDK is available, also submit the generated HLSL to FXC.
    if os.name != "nt" and not os.environ.get("TERMIN_FXC") and not shutil.which("fxc"):
        monkeypatch.setenv("TERMIN_FXC", str(_write_fake_fxc(tmp_path / "fake_fxc.py")))
    monkeypatch.setenv("TERMIN_SHADERC_KEEP_INTERMEDIATE", "1")
    return _repo_root() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders"


@pytest.mark.parametrize("variant", ["", "-msaa4"], ids=["single", "msaa4"])
def test_deferred_lighting_program_reflects_nested_includes(
    tmp_path: Path, d3d11_sources: Path, variant: str,
) -> None:
    vertex = d3d11_sources / "termin-engine-fsq.vert.slang"
    source = d3d11_sources / f"termin-engine-standard-deferred-lighting{variant}.frag.slang"
    output = tmp_path / "deferred.ps.cso"
    # The catalog builds the fullscreen vertex and both lighting fragments
    # as independent programs. Check the linked pair's vertex view as well.
    vertex_layout, _ = _compile_stage("vertex", "vs_main", vertex, tmp_path / "fsq.vs.cso", (vertex, source))
    assert vertex_layout["resources"] == []
    layout, diagnostics = _compile_stage("fragment", "fs_main", source, output, (source,))
    assert "warning X4000" not in diagnostics
    resources = {resource["name"]: resource for resource in layout["resources"]}
    params = resources["u_deferred_params"]
    assert params["scope"] == "transient"
    assert params["size"] == 64
    assert params["d3d11"]["register_class"] == "b"
    assert {"u_base_ao", "u_normal_rough", "u_metal_emit", "u_scene_depth", "u_background"} <= resources.keys()
    assert "cloud_projection" not in resources
    assert "cloud_shadow" not in resources
    shadow = resources["shadow_maps"]["d3d11"]
    assert shadow["scalar_sampler_for_texture_array"] is True
    hlsl = Path(f"{output}.hlsl").read_text(encoding="utf-8")
    register = params["d3d11"]["register_index"]
    assert re.search(rf"cbuffer\s+u_deferred_params_0\s*:\s*register\(b{register}\)", hlsl)
    assert "sky_visibility_texture_0.Load(int3(" in hlsl
    assert "sky_visibility_texture_0.SampleLevel(sky_visibility_sampler_0," in hlsl
    if variant:
        assert "u_background_texture_0.GetDimensions(" in hlsl
        assert "u_scene_depth_texture_0.Load(" in hlsl
    assert not re.search(r"\.(Load|GetDimensions)\(\s*\w+_sampler_0\s*,", hlsl)
    samplers = [int(slot) for slot in re.findall(r"register\(s(\d+)\)", hlsl)]
    assert samplers and len(samplers) == len(set(samplers))
    assert max(samplers) < 16


def test_d3d11_shared_ibl_registers_account_for_shadow_array_in_other_stage(
    tmp_path: Path, d3d11_sources: Path,
) -> None:
    vertex = tmp_path / "ibl.vert.slang"
    vertex.write_text(
        "import termin_prelude;\n"
        "import termin_ibl;\n"
        '[shader("vertex")] float4 vs_main(uint id : SV_VertexID) : SV_Position {\n'
        "    return float4(sample_ibl_brdf(0.5, 0.1), 0.0, 1.0);\n"
        "}\n",
        encoding="utf-8",
    )
    fragment = d3d11_sources / "termin-engine-standard-deferred-lighting-msaa4.frag.slang"
    program = (vertex, fragment)
    vs, _ = _compile_stage("vertex", "vs_main", vertex, tmp_path / "ibl.vs.cso", program)
    fs, _ = _compile_stage("fragment", "fs_main", fragment, tmp_path / "ibl.ps.cso", program)
    shared = {
        stage: next(r["d3d11"] for r in layout["resources"] if r["name"] == "ibl_brdf_lut")
        for stage, layout in (("vs", vs), ("fs", fs))
    }
    assert shared["vs"] == shared["fs"]
    assert shared["vs"]["sampler_register_index"] < 16
    assert not list(tmp_path.glob("*.program.hlsl"))


def test_d3d11_program_excludes_disabled_resources_and_rejects_an_unrelated_program(
    tmp_path: Path, d3d11_sources: Path,
) -> None:
    source = tmp_path / "conditional.frag.slang"
    source.write_text(
        "import termin_prelude;\n"
        "struct Params { float4 value; };\n"
        "#ifdef ENABLE_UNUSED_COLOR\n"
        '[[TerminScope("draw")]] ConstantBuffer<Params> unused_color;\n'
        "#endif\n"
        '// #include "nonexistent.slang"\n'
        '[[TerminScope("draw")]] ConstantBuffer<Params> selected_color;\n'
        '[shader("fragment")] float4 fs_main() : SV_Target { return selected_color.value; }\n',
        encoding="utf-8",
    )
    layout, _ = _compile_stage("fragment", "fs_main", source, tmp_path / "conditional.ps.cso", (source,))
    assert [r["name"] for r in layout["resources"]] == ["selected_color"]
    wrong = tmp_path / "wrong.ps.cso"
    result = _run_stage("fragment", "fs_main", source, wrong, (d3d11_sources / "termin-engine-fsq.vert.slang",))
    assert result.returncode == 1
    assert "stage resource 'selected_color'" in result.stderr
    assert "is absent from the program resource universe" in result.stderr
    assert not wrong.exists()


@pytest.mark.parametrize("program_layout", [False, True], ids=["stage", "program"])
def test_shadow_helper_with_material_and_ibl_textures(tmp_path: Path, program_layout: bool) -> None:
    shader = tmp_path / "shadow-warning-smoke.slang"
    shader.write_text(
        "import termin_prelude;\n"
        "import termin_shadows;\n"
        "import termin_ibl;\n"
        "struct MaterialParams { float4 color; float metallic; float roughness; float4 emission; float intensity; float strength; };\n"
        '[[TerminScope("material")]] ConstantBuffer<MaterialParams> material;\n'
        '[[TerminScope("material")]] Sampler2D u_albedo_texture;\n'
        "struct FragmentInput { float3 world_pos : TEXCOORD0; };\n"
        '[shader("fragment")]\n'
        "float4 fs_main(FragmentInput input) : SV_Target0 {\n"
        "    float visibility = compute_shadow_auto(0, input.world_pos);\n"
        "    float3 n = normalize(input.world_pos);\n"
        "    float3 light = sample_ibl_diffuse_irradiance(n) + sample_ibl_prefiltered_specular(n, 1.0);\n"
        "    float2 brdf = sample_ibl_brdf(n.z, 0.4);\n"
        "    return u_albedo_texture.Sample(n.xy) * float4(light * visibility, brdf.x) * material.strength;\n"
        "}\n",
        encoding="utf-8",
    )
    output = tmp_path / "shadow-warning-smoke.ps.cso"
    program_sources = ()
    if program_layout:
        vertex = tmp_path / "shadow-warning-smoke.vert.slang"
        vertex.write_text(
            "import termin_prelude;\n"
            "import termin_ibl;\n"
            '[[TerminScope("draw")]] StructuredBuffer<float4> positions;\n'
            '[shader("vertex")] float4 vs_main(uint id : SV_VertexID) : SV_Position {\n'
            "    float4 pos = positions[id];\n"
            "    return pos + float4(sample_ibl_prefiltered_specular(pos.xyz, 1.0), 0.0);\n"
            "}\n",
            encoding="utf-8",
        )
        program_sources = (vertex, shader)

    layout, diagnostics = _compile_stage("fragment", "fs_main", shader, output, program_sources)
    material = next(r for r in layout["resources"] if r["name"] == "material")
    assert material["fields"][-1]["offset"] == 52
    assert material["size"] == 64
    textures = {r["name"]: r["d3d11"] for r in layout["resources"] if r["kind"] == "texture"}
    shadow = textures.pop("shadow_maps")
    assert shadow["scalar_sampler_for_texture_array"] is True
    assert shadow["register_class"] == "t"
    shadow_slots = range(shadow["register_index"], shadow["register_index"] + 16)
    assert textures.keys() == {
        "u_albedo_texture",
        "ibl_brdf_lut",
        "ibl_prefiltered_specular",
    }
    slots = {tex["register_index"] for tex in textures.values()}
    assert len(slots) == len(textures)
    assert slots.isdisjoint(shadow_slots)
    samplers = [tex.get("sampler_register_index", tex["register_index"]) for tex in [shadow, *textures.values()]]
    assert len(set(samplers)) == len(samplers)
    assert all(0 <= slot < 16 for slot in samplers)
    assert "warning X3570" not in diagnostics
    assert "warning X4000" not in diagnostics
    assert "compilation object save succeeded" in diagnostics
    if program_layout:
        vertex_layout, _ = _compile_stage(
            "vertex", "vs_main", vertex, tmp_path / "shadow-warning-smoke.vs.cso", program_sources
        )
        bindings = {r["name"]: r["d3d11"] for r in vertex_layout["resources"]}
        assert bindings["ibl_prefiltered_specular"] == textures["ibl_prefiltered_specular"]
        assert bindings["positions"]["register_index"] not in shadow_slots


def test_split_texture_array_uses_only_its_explicit_sampler(tmp_path: Path) -> None:
    source = tmp_path / "tiles.slang"
    source.write_text(
        "import termin_prelude;\n"
        '[[TerminScope("material")]] Texture2D<float4> tiles[16];\n'
        '[[TerminScope("material")]] SamplerState tile_sampler;\n'
        '[shader("fragment")] float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {\n'
        "    return tiles[0].Sample(tile_sampler, uv) + tiles[15].Sample(tile_sampler, uv);\n"
        "}\n",
        encoding="utf-8",
    )
    layout, _ = _compile_stage("fragment", "fs_main", source, tmp_path / "tiles.ps.cso")
    bindings = {r["name"]: r["d3d11"] for r in layout["resources"]}
    assert bindings["tiles"]["register_class"] == "t"
    assert bindings["tiles"]["sampler_register_index"] is None
    assert bindings["tile_sampler"] == {"register_class": "s", "register_index": 0}
