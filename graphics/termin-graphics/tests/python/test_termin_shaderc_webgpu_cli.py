import json
import os
import re
import subprocess
from pathlib import Path

from shaderc_test_helpers import _FAKE_SLANGC_HEADER, _resolve_slangc, _run_shaderc, _shader_tool


def _write_fake_webgpu_slangc(path: Path) -> Path:
    path.write_text(
        _FAKE_SLANGC_HEADER
        + "out = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])\n"
        "reflection = pathlib.Path(sys.argv[sys.argv.index('-reflection-json') + 1])\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        "out.write_text(\n"
        "    'struct Params_std140_0 { @align(16) value_0: vec4<f32>, };\\n'\n"
        "    '@binding(0) @group(0) var<uniform> params_0: Params_std140_0;\\n'\n"
        "    '@binding(1) @group(0) var image_texture_0: texture_2d<f32>;\\n'\n"
        "    '@binding(2) @group(0) var image_sampler_0: sampler;\\n'\n"
        "    '@fragment fn fs_main() -> @location(0) vec4<f32> {\\n'\n"
        "    '  return textureSample(image_texture_0, image_sampler_0, vec2<f32>(0.0));\\n'\n"
        "    '}\\n', encoding='utf-8')\n"
        "reflection.write_text(json.dumps({'parameters': [\n"
        "  {'name': 'params', 'userAttribs': [{'name': 'TerminScope', 'arguments': ['pass']}],\n"
        "   'binding': {'kind': 'descriptorTableSlot', 'index': 0},\n"
        "   'type': {'kind': 'constantBuffer', 'elementVarLayout': {\n"
        "     'binding': {'kind': 'uniform', 'size': 16}, 'type': {'kind': 'struct', 'fields': []}}}},\n"
        "  {'name': 'image', 'userAttribs': [{'name': 'TerminScope', 'arguments': ['transient']}],\n"
        "   'binding': {'kind': 'descriptorTableSlot', 'index': 1, 'count': 2},\n"
        "   'type': {'kind': 'resource', 'baseShape': 'texture2D', 'combined': True}}\n"
        "]}), encoding='utf-8')\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


def _write_fake_naga(path: Path, *, exit_code: int = 0) -> Path:
    path.write_text(
        "#!/usr/bin/env python3\n"
        "import pathlib, sys\n"
        "assert sys.argv[1:3] == ['--input-kind', 'wgsl']\n"
        "source = pathlib.Path(sys.argv[3]).read_text(encoding='utf-8')\n"
        "assert '@group(0)' in source\n"
        f"raise SystemExit({exit_code})\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


def _write_fake_webgpu_binding_types_slangc(path: Path) -> Path:
    path.write_text(
        _FAKE_SLANGC_HEADER
        + "out = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])\n"
        "reflection = pathlib.Path(sys.argv[sys.argv.index('-reflection-json') + 1])\n"
        "out.write_text(\n"
        "    '@binding(0) @group(0) var shadow_map_texture_0: texture_depth_2d;\\n'\n"
        "    '@binding(1) @group(0) var shadow_map_sampler_0: sampler_comparison;\\n'\n"
        "    '@binding(2) @group(0) var values_0: texture_2d<f32>;\\n'\n"
        "    '@binding(3) @group(0) var<storage, read> vertices_0: array<vec4<f32>>;\\n'\n"
        "    '@binding(4) @group(0) var color_texture_0: texture_2d<f32>;\\n'\n"
        "    '@binding(5) @group(0) var color_sampler_0: sampler;\\n'\n"
        "    '@fragment fn fs_main() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\\n',\n"
        "    encoding='utf-8')\n"
        "def resource(name, index, *, combined=False, base_shape='texture2D'):\n"
        "    return {'name': name, 'binding': {'kind': 'descriptorTableSlot', 'index': index},\n"
        "            'type': {'kind': 'resource', 'baseShape': base_shape, 'combined': combined}}\n"
        "reflection.write_text(json.dumps({'parameters': [\n"
        "    resource('shadow_map', 0, combined=True),\n"
        "    resource('values', 2),\n"
        "    resource('vertices', 3, base_shape='structuredBuffer'),\n"
        "    resource('color', 4, combined=True),\n"
        "]}), encoding='utf-8')\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


def test_webgpu_target_patches_and_validates_wgsl_with_versioned_layout(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text(
        'struct Params { float4 value; };\n'
        '[[TerminScope("pass")]] ConstantBuffer<Params> params;\n'
        '[[TerminScope("transient")]] Sampler2D image;\n'
        '[shader("fragment")] float4 fs_main() : SV_Target { return image.Sample(float2(0)); }\n',
        encoding="utf-8",
    )
    output = tmp_path / "out.frag.wgsl"

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "webgpu",
            "--stage",
            "fragment",
            "--entry",
            "fs_main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(_write_fake_webgpu_slangc(tmp_path / "slangc.py")),
            "--wgsl-validator",
            str(_write_fake_naga(tmp_path / "naga.py")),
        ]
    )

    assert result.returncode == 0, result.stderr
    layout = json.loads(Path(f"{output}.layout.json").read_text(encoding="utf-8"))
    assert layout["version"] == 3
    assert layout["target"] == "webgpu"
    assert layout["stage"] == "fragment"
    assert [resource["name"] for resource in layout["resources"]] == ["params", "image"]
    texture = layout["resources"][1]
    assert texture["webgpu"]["binding"] == texture["binding"]
    assert texture["webgpu"]["sampler_binding"] != texture["binding"]
    wgsl = output.read_text(encoding="utf-8")
    assert f'@binding({texture["binding"]}) @group(0) var image_texture_0' in wgsl
    assert (
        f'@binding({texture["webgpu"]["sampler_binding"]}) @group(0) '
        "var image_sampler_0"
    ) in wgsl
    assert not Path(f"{output}.reflection.json").exists()


def test_webgpu_layout_records_wgsl_binding_types(tmp_path: Path) -> None:
    shader = tmp_path / "binding-types.slang"
    shader.write_text('[shader("fragment")] float4 fs_main() : SV_Target { return 1; }\n', encoding="utf-8")
    output = tmp_path / "binding-types.frag.wgsl"

    result = _run_shaderc(
        [
            "compile", "--language", "slang", "--target", "webgpu",
            "--stage", "fragment", "--entry", "fs_main",
            "--default-scope", "transient",
            "--input", str(shader), "--output", str(output),
            "--slangc", str(_write_fake_webgpu_binding_types_slangc(tmp_path / "slangc.py")),
            "--wgsl-validator", str(_write_fake_naga(tmp_path / "naga.py")),
        ]
    )

    assert result.returncode == 0, result.stderr
    layout = json.loads(Path(f"{output}.layout.json").read_text(encoding="utf-8"))
    bindings = {resource["name"]: resource["webgpu"] for resource in layout["resources"]}
    shadow = bindings["shadow_map"]
    assert shadow == {
        "group": 0,
        "binding": shadow["binding"],
        "sampler_binding": shadow["sampler_binding"],
        "sample_type": "depth",
        "sampler_kind": "comparison",
        "view_aspect": "depth_only",
        "view_dimension": "2d",
        "multisampled": False,
    }
    assert bindings["values"]["sample_type"] == "unfilterable_float"
    assert bindings["values"]["sampler_kind"] == "none"
    assert "sampler_binding" not in bindings["values"]
    assert bindings["vertices"]["access"] == "read_only"
    assert bindings["color"]["sample_type"] == "float"
    assert bindings["color"]["sampler_kind"] == "filtering"


def test_webgpu_target_rejects_geometry_before_running_slang(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text('[shader("geometry")] void gs_main() {}\n', encoding="utf-8")
    output = tmp_path / "out.geom.wgsl"

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "webgpu",
            "--stage",
            "geometry",
            "--entry",
            "gs_main",
            "--input",
            str(shader),
            "--output",
            str(output),
        ]
    )

    assert result.returncode == 1
    assert "WebGPU does not support geometry shaders" in result.stderr
    assert not output.exists()


def test_webgpu_target_removes_artifacts_when_validation_fails(tmp_path: Path) -> None:
    shader = tmp_path / "test.slang"
    shader.write_text('[shader("fragment")] float4 fs_main() : SV_Target { return 1; }\n', encoding="utf-8")
    output = tmp_path / "out.frag.wgsl"

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "slang",
            "--target",
            "webgpu",
            "--stage",
            "fragment",
            "--entry",
            "fs_main",
            "--input",
            str(shader),
            "--output",
            str(output),
            "--slangc",
            str(_write_fake_webgpu_slangc(tmp_path / "slangc.py")),
            "--wgsl-validator",
            str(_write_fake_naga(tmp_path / "naga.py", exit_code=9)),
        ]
    )

    assert result.returncode == 1
    assert not output.exists()
    assert not Path(f"{output}.layout.json").exists()


def _pinned_webgpu_tools() -> tuple[Path, Path]:
    root = Path(__file__).resolve().parents[4]
    tools = root / "build/toolchains"
    locks = root / "build-system"
    web = json.loads((locks / "web-shader-toolchain-lock.json").read_text(encoding="utf-8"))
    suffix = ".exe" if os.name == "nt" else ""
    return (
        _resolve_slangc(search_path=False),
        _shader_tool(
            "TERMIN_WGSL_VALIDATOR",
            tools / f"naga-{web['naga_cli']['version']}/bin/naga{suffix}",
        ),
    )


def test_builtin_catalog_compiles_to_validated_webgpu_artifacts(tmp_path: Path) -> None:
    root = Path(__file__).resolve().parents[4]
    source_root = root / "graphics/termin-graphics/resources/builtin_shaders"
    catalog = json.loads(
        (source_root / "engine-shader-catalog.json").read_text(encoding="utf-8")
    )
    slangc, naga = _pinned_webgpu_tools()
    shaderc = Path(os.environ["TERMIN_SHADERC"])
    shaders = [
        shader for shader in catalog["shaders"]
        if "targets" not in shader or "webgpu" in shader["targets"]
    ]
    compiled = 0
    expected = sum(
        len(shader["stages"])
        for shader in shaders
        if shader["language"] == "slang"
    )

    for shader in shaders:
        if shader["language"] != "slang":
            continue
        # A binding belongs to a program. Different passes can resolve a
        # hash collision differently (e.g. fog, sunlight and shadow_block).
        placements: dict[str, tuple[int, int, int | None]] = {}
        owners: dict[tuple[int, int], tuple[str, str]] = {}
        for stage, stage_spec in shader["stages"].items():
            output = tmp_path / f"{shader['uuid']}.{stage}.wgsl"
            result = subprocess.run(
                [
                    str(shaderc),
                    "compile",
                    "--language",
                    "slang",
                    "--target",
                    "webgpu",
                    "--stage",
                    stage,
                    "--entry",
                    stage_spec["entry"],
                    "--input",
                    str(source_root / stage_spec["path"]),
                    "--output",
                    str(output),
                    "--slangc",
                    str(slangc),
                    "--wgsl-validator",
                    str(naga),
                    "-I",
                    str(source_root),
                ],
                text=True,
                capture_output=True,
                check=False,
            )
            assert result.returncode == 0, (
                f"{shader['uuid']}:{stage}\n{result.stdout}\n{result.stderr}"
            )
            layout = json.loads(
                Path(f"{output}.layout.json").read_text(encoding="utf-8")
            )
            assert layout["version"] == 3
            wgsl = output.read_text(encoding="utf-8")
            emitted = [(int(group), int(slot)) for slot, group in
                       re.findall(r"@binding\((\d+)\)\s+@group\((\d+)\)", wgsl)]
            reflected = []
            resources = {resource["name"]: resource for resource in layout["resources"]}
            if shader["uuid"] in {
                "termin-engine-homogeneous-fog", "termin-engine-homogeneous-fog-scene",
                "termin-engine-atmosphere", "termin-engine-sunlit-atmosphere",
            }:
                # Integer fetches use textureLoad without a combined sampler.
                for name in ("scene_hdr", "scene_depth" if "scene_depth" in resources else "linear_depth"):
                    access = resources[name]["webgpu"]
                    assert access["sampler_kind"] == "none"
                    assert "sampler_binding" not in access
            if shader["uuid"] == "termin-engine-standard-deferred-lighting":
                assert resources["lighting"]["size"] == 16320
                assert resources["sky_visibility"]["webgpu"]["sampler_kind"] == "filtering"
                assert {"ibl_brdf_lut", "ibl_prefiltered_specular"} <= resources.keys()
                shadow = resources["single_shadow_map"]
                assert "shadow_maps" not in resources
                assert shadow["kind"] == "texture"
                assert shadow["scope"] == "pass"
                binding = shadow["webgpu"]
                assert binding == {
                    "group": shadow["set"],
                    "binding": shadow["binding"],
                    "sampler_binding": binding["sampler_binding"],
                    "sample_type": "depth",
                    "sampler_kind": "comparison",
                    "view_aspect": "depth_only",
                    "view_dimension": "2d",
                    "multisampled": False,
                }
                for slot, role, wgsl_type in [
                    (binding["binding"], "texture", "texture_depth_2d"),
                    (binding["sampler_binding"], "sampler", "sampler_comparison"),
                ]:
                    assert re.search(
                        rf"@binding\({slot}\)\s+@group\({binding['group']}\)\s+"
                        rf"var single_shadow_map_{role}_\d+\s*:\s*{wgsl_type}\s*;",
                        wgsl,
                    )
            for resource in layout["resources"]:
                binding = resource["webgpu"]
                assert (binding["group"], binding["binding"]) == (resource["set"], resource["binding"])
                placement = (binding["group"], binding["binding"], binding.get("sampler_binding"))
                previous = placements.setdefault(resource["name"], placement)
                assert previous == placement, resource["name"]
                for role in ("binding", "sampler_binding"):
                    if role in binding:
                        address = (binding["group"], binding[role])
                        owner = (resource["name"], role)
                        assert owners.setdefault(address, owner) == owner
                        reflected.append(address)
            assert sorted(reflected) == sorted(emitted)
            compiled += 1

    assert compiled == expected
