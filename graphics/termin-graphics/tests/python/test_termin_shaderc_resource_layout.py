import json
from pathlib import Path

import pytest

from shaderc_test_helpers import (
    _STRUCTURED_BUFFER,
    _TEXTURE_2D,
    _compile_reflected,
    _constant_buffer,
    _expected_scoped_binding,
    _expected_scoped_bindings,
    _parameter,
    _run_shaderc,
    _spirv_decoration_value,
    _spirv_fixture,
    _spirv_opcodes,
)


def _compile_layout(
    tmp_path: Path, *parameters: dict, stage: str = "fragment", default_scope: str | None = None,
    code: bytes | None = None, declarations: str = "",
):
    # Keep reflection independent of the source scanner. Only redeclare resources
    # when the test exercises the interaction between the two inputs.
    shader = tmp_path / "test.slang"
    shader.write_text(f'{declarations}\n[shader("{stage}")] void main() {{}}\n', encoding="utf-8")
    if code is None:
        code = _spirv_fixture(
            *(p["name"] for p in parameters),
            bindings=tuple(p["binding"]["index"] for p in parameters),
        )
    return _compile_reflected(
        shader, tmp_path / "out.spv", stage=stage, target="vulkan",
        parameters=parameters, code=code, default_scope=default_scope,
    )


def _layout(tmp_path: Path) -> dict:
    return json.loads((tmp_path / "out.spv.layout.json").read_text(encoding="utf-8"))


def test_termin_shaderc_writes_slang_resource_layout_sidecar(tmp_path: Path) -> None:
    params = _constant_buffer(16)
    params["elementVarLayout"]["type"] = {
        "kind": "struct",
        "fields": [{
            "name": "u_strength",
            "type": {"kind": "scalar", "scalarType": "float32"},
            "binding": {"kind": "uniform", "offset": 0, "size": 4},
        }],
    }
    result = _compile_layout(
        tmp_path, _parameter("custom_params", 1, params, binding="constantBuffer"),
        code=_spirv_fixture("custom_params", bindings=(1,), with_source=True),
    )
    assert result.returncode == 0, result.stderr
    assert not (tmp_path / "out.spv.reflection.json").exists()
    assert 3 not in _spirv_opcodes(tmp_path / "out.spv")
    layout = _layout(tmp_path)
    assert layout["version"] == 1
    assert layout["language"] == "slang"
    assert layout["target"] == "vulkan"
    assert layout["stage"] == "fragment"
    assert layout["resources"] == [{
        "name": "custom_params", "kind": "constant_buffer", "scope": "unscoped",
        "set": 0, "binding": 1, "stage_mask": 2, "size": 16,
        "fields": [{"name": "u_strength", "type": "Float", "offset": 0, "size": 4}],
    }]


def test_termin_shaderc_rejects_truncated_spirv_before_writing_a_layout(tmp_path: Path) -> None:
    header = bytes.fromhex("03022307 00050100 00000000 20000000 00000000")
    for marker, data in (
        ("header", b""),
        ("header", header[:4]),
        ("header", header[:16]),
        ("magic", bytes(20)),
        ("word", header + b"\x00"),
        ("instruction", header + bytes.fromhex("03000300 0b000000")),
    ):
        case = tmp_path / f"{marker}-{len(data)}"
        case.mkdir()
        result = _compile_layout(case, code=data)
        assert result.returncode == 1, (len(data), result.stderr)
        assert "SPIR-V" in result.stderr and marker in result.stderr, result.stderr
        assert not (case / "out.spv.layout.json").exists()
        assert not (case / "out.spv.reflection.json").exists()


def test_termin_shaderc_rejects_glsl_bone_block_without_explicit_scope(tmp_path: Path) -> None:
    shader = tmp_path / "skinned.vert.glsl"
    shader.write_text(
        "#version 450 core\n"
        "layout(location = 0) in vec3 a_position;\n"
        "layout(location = 6) in vec4 a_joints;\n"
        "layout(location = 7) in vec4 a_weights;\n"
        "layout(std140, binding = 16) uniform BoneBlock {\n"
        "    mat4 u_bone_matrices[128];\n"
        "    int u_bone_count;\n"
        "};\n"
        "void main() { gl_Position = vec4(a_position, 1.0); }\n",
        encoding="utf-8",
    )
    output = tmp_path / "skinned.vert.spv"

    result = _run_shaderc(
        [
            "compile",
            "--language",
            "glsl",
            "--target",
            "vulkan",
            "--stage",
            "vertex",
            "--input",
            str(shader),
            "--output",
            str(output),
        ]
    )

    assert result.returncode != 0
    assert (
        "shader ABI resource 'BoneBlock' has no explicit scope, expected 'draw'"
    ) in result.stderr


_SHADOW_MAPS = {"kind": "array", "elementType": _TEXTURE_2D}


@pytest.mark.parametrize(
    ("stage", "resource", "diagnostic"),
    [
        ("vertex", _parameter("draw_data", 0, _constant_buffer(64), "material"),
         "shader ABI resource 'draw_data' has scope 'material', expected 'draw'"),
        ("vertex", _parameter("per_frame", 0, _constant_buffer(64), binding="constantBuffer"),
         "shader ABI resource 'per_frame' has no explicit scope, expected 'frame'"),
        ("fragment", _parameter("shadow_maps", 0, _SHADOW_MAPS),
         "shader ABI resource 'shadow_maps' has no explicit scope, expected 'pass'"),
        ("fragment", _parameter("material", 1, _constant_buffer(16), "materail"),
         "invalid TerminScope value 'materail'"),
    ],
    ids=["wrong-draw-scope", "missing-frame-scope", "missing-shadow-scope", "invalid-attribute"],
)
def test_termin_shaderc_rejects_bad_slang_scopes(tmp_path: Path, stage, resource, diagnostic):
    result = _compile_layout(tmp_path, resource, stage=stage)
    assert result.returncode == 1, result.stderr
    assert diagnostic in result.stderr
    for suffix in ("", ".layout.json", ".reflection.json"):
        assert not (tmp_path / f"out.spv{suffix}").exists()


def test_termin_shaderc_drops_dead_slang_reflection_resources(tmp_path: Path) -> None:
    result = _compile_layout(
        tmp_path,
        _parameter("u_per_frame", 2, _constant_buffer(64), binding="constantBuffer"),
        _parameter("u_push", 13, _constant_buffer(16), "draw", binding="constantBuffer"),
        declarations='ConstantBuffer<float4x4> u_per_frame;\n[[TerminScope("draw")]] ConstantBuffer<float4> u_push;',
        code=_spirv_fixture("u_push", bindings=(13,)),
    )
    assert result.returncode == 0, result.stderr
    resources = _layout(tmp_path)["resources"]
    binding = _expected_scoped_binding("u_push", "constant_buffer", "draw")
    assert [(r["name"], r["scope"], r["binding"]) for r in resources] == [("u_push", "draw", binding)]
    assert _spirv_decoration_value(tmp_path / "out.spv", 1, 33) == binding
    assert _spirv_decoration_value(tmp_path / "out.spv", 1, 34) == 0


@pytest.mark.parametrize("default_scope", [None, "material"])
def test_unscoped_material_resources_follow_default_scope(tmp_path: Path, default_scope):
    result = _compile_layout(
        tmp_path,
        _parameter("custom_params", 0, _constant_buffer(16)),
        _parameter("albedo_texture", 1, _TEXTURE_2D),
        default_scope=default_scope,
    )
    assert result.returncode == 0, result.stderr
    if default_scope is None:
        assert "resource 'albedo_texture' has no scope" in result.stderr
        bindings = {"custom_params": 0, "albedo_texture": 1}
    else:
        assert "has no scope" not in result.stderr
        bindings = _expected_scoped_bindings([
            ("custom_params", "constant_buffer", "material"), ("albedo_texture", "texture", "material"),
        ])
    assert _layout(tmp_path)["resources"] == [
        {"name": name, "kind": kind, "scope": default_scope or "unscoped", "set": 0,
         "binding": bindings[name], "stage_mask": 2, "size": size}
        for name, kind, size in (("custom_params", "constant_buffer", 16), ("albedo_texture", "texture", 0))
    ]


@pytest.mark.parametrize("default_scope", [None, "transient"])
def test_framebuffer_input_scope_is_not_inferred_from_names(tmp_path: Path, default_scope):
    names = ("u_input_tex", "u_depth_texture", "u_fov", "u_normal_texture")
    result = _compile_layout(
        tmp_path, *(_parameter(name, index, _TEXTURE_2D) for index, name in enumerate(names, 1)),
        default_scope=default_scope,
    )
    assert result.returncode == 0, result.stderr
    bindings = (
        _expected_scoped_bindings([(name, "texture", "transient") for name in names])
        if default_scope else {name: index for index, name in enumerate(names, 1)}
    )
    resources = _layout(tmp_path)["resources"]
    assert [(r["name"], r["scope"], r["binding"]) for r in resources] == [
        (name, default_scope or "unscoped", bindings[name]) for name in names
    ]


def test_termin_shaderc_reads_slang_scope_user_attributes(tmp_path: Path) -> None:
    result = _compile_layout(
        tmp_path,
        _parameter("albedo_texture", 3, _TEXTURE_2D, "transient"),
        _parameter("custom_params", 4, _constant_buffer(16), "material", attribute="Scope"),
    )
    assert result.returncode == 0, result.stderr
    bindings = _expected_scoped_bindings([
        ("albedo_texture", "texture", "transient"), ("custom_params", "constant_buffer", "material"),
    ])
    assert _layout(tmp_path)["resources"] == [
        {"name": "albedo_texture", "kind": "texture", "scope": "transient", "set": 0,
         "binding": bindings["albedo_texture"], "stage_mask": 2, "size": 0},
        {"name": "custom_params", "kind": "constant_buffer", "scope": "material", "set": 0,
         "binding": bindings["custom_params"], "stage_mask": 2, "size": 16},
    ]


@pytest.mark.parametrize(
    ("texture", "scope", "buffer_index"),
    [("u_input_tex", "transient", 1), ("albedo_texture", "material", 0)],
)
def test_material_and_texture_use_independent_scoped_bindings(tmp_path: Path, texture, scope, buffer_index):
    result = _compile_layout(
        tmp_path,
        _parameter("material", buffer_index, _constant_buffer(16), "material"),
        _parameter(texture, 1, _TEXTURE_2D, scope),
    )
    assert result.returncode == 0, result.stderr
    bindings = _expected_scoped_bindings([
        ("material", "constant_buffer", "material"), (texture, "texture", scope),
    ])
    resources = _layout(tmp_path)["resources"]
    assert [(r["name"], r["scope"], r["binding"]) for r in resources] == [
        ("material", "material", bindings["material"]), (texture, scope, bindings[texture]),
    ]


@pytest.mark.parametrize(
    ("name", "index", "resource_type", "scope"),
    [
        ("albedo_texture", 0, _TEXTURE_2D, None),
        ("u_normal_texture", 9, _TEXTURE_2D, "material"),
        ("shadow_maps", 3, _SHADOW_MAPS, "pass"),
    ],
    ids=["unscoped", "material-normal", "pass-shadow-array"],
)
def test_texture_reflection_preserves_explicit_scope(tmp_path: Path, name, index, resource_type, scope):
    result = _compile_layout(tmp_path, _parameter(name, index, resource_type, scope))
    assert result.returncode == 0, result.stderr
    binding = _expected_scoped_binding(name, "texture", scope) if scope else index
    assert _layout(tmp_path)["resources"] == [{
        "name": name, "kind": "texture", "scope": scope or "unscoped",
        "set": 0, "binding": binding, "stage_mask": 2, "size": 0,
    }]


def test_termin_shaderc_preserves_slang_draw_storage_buffer_reflection_placement(tmp_path: Path) -> None:
    result = _compile_layout(tmp_path, _parameter("foliage_instances", 0, _STRUCTURED_BUFFER, "draw"), stage="vertex")
    assert result.returncode == 0, result.stderr
    assert _layout(tmp_path)["resources"] == [{
        "name": "foliage_instances", "kind": "storage_buffer", "scope": "draw", "set": 0,
        "binding": _expected_scoped_binding("foliage_instances", "storage_buffer", "draw"),
        "stage_mask": 1, "size": 0,
    }]


@pytest.mark.parametrize(
    ("binding_kind", "buffers"),
    [
        ("constantBuffer", (("per_frame", "frame", 1, 64), ("draw_data", "draw", 2, 64))),
        ("descriptorTableSlot", (("draw_data", "draw", 3, 64), ("bone_block", "draw", 4, 8208))),
    ],
    ids=["frame-and-draw", "draw-and-bones"],
)
def test_vertex_constant_buffers_use_scoped_slots(tmp_path: Path, binding_kind, buffers):
    result = _compile_layout(
        tmp_path,
        *(_parameter(name, slot, _constant_buffer(size), scope, binding=binding_kind)
          for name, scope, slot, size in buffers),
        stage="vertex",
    )
    assert result.returncode == 0, result.stderr
    bindings = _expected_scoped_bindings([
        (name, "constant_buffer", scope) for name, scope, _, _ in buffers
    ])
    assert _layout(tmp_path)["resources"] == [
        {"name": name, "kind": "constant_buffer", "scope": scope, "set": 0,
         "binding": bindings[name], "stage_mask": 1, "size": size}
        for name, scope, _, size in buffers
    ]
