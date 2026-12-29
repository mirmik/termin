import pytest

from termin.materials import (
    ShasderStage,
    ShaderMultyPhaseProgramm,
    ShaderPhase,
    SurfaceContractDescriptor,
    SurfaceContractKey,
    SurfaceContractRegistry,
    MaterialProperty,
    create_material_from_parsed,
    parse_shader_text,
    parse_property_directive,
    validate_bake_surface,
)


def _register_surface_contracts() -> None:
    assert SurfaceContractRegistry.register_builtins()


def _surface_shader(
    *,
    contract: str = "termin.surface.standard-pbr",
    version: int = 1,
    surface_type: str = "TerminStandardSurfaceV1",
    entry: str = "evaluate_surface",
    evaluator_name: str = "evaluate_surface",
) -> str:
    return "\n".join(
        [
            "@program surface-demo",
            "@language slang",
            '@property Texture2D albedo = "white" encoding(srgb)',
            "@property Float roughness = 0.5",
            "@phase opaque",
            (
                f"@surface contract={contract} version={version} "
                f"type={surface_type} entry={entry}"
            ),
            "@surfaceInput world_pos float3",
            "@surfaceInput normal_world float3",
            "@stage vertex vs_main",
            "struct VertexInput { float3 position : POSITION; };",
            "float4 vs_main(VertexInput input) : SV_Position {",
            "    return float4(input.position, 1.0);",
            "}",
            "@endstage",
            "@stage fragment",
            (
                f"{surface_type} {evaluator_name}(FragmentInput input) {{"
            ),
            f"    {surface_type} result;",
            "    result.base_color = albedo.Sample(albedo_sampler, float2(0.0)).rgb;",
            "    result.normal_world = input.normal_world;",
            "    result.metallic = 0.0;",
            "    result.perceptual_roughness = roughness;",
            "    result.occlusion = 1.0;",
            "    result.emission = float3(0.0);",
            "    result.opacity = 1.0;",
            "    return result;",
            "}",
            "@endstage",
            "@endphase",
        ]
    )


def test_render_state_directives_require_a_phase_and_a_value():
    for directive in ("@glDepthTest", "@glDepthMask", "@glBlend", "@glCull"):
        with pytest.raises(RuntimeError, match=f"{directive} outside @phase"):
            parse_shader_text(f"@language slang\n{directive} true\n")
        with pytest.raises(RuntimeError, match=f"{directive} without value"):
            parse_shader_text(f"@language slang\n@phase main\n{directive}\n@endphase")


def test_render_state_and_stages_are_local_to_each_phase():
    source = """@program composite
@language slang
@phase geometry
@priority 3
@glDepthTest on
@stage vertex
void main() {}
@endstage
@stage fragment
float4 main() : SV_Target0 { return float4(1.0); }
@endstage
@endphase
@phase overlay
@glDepthMask false
@glDepthTest off
@glBlend true
@glCull off
@stage vertex
// overlay vertex
@endstage
@endphase
"""
    parsed = parse_shader_text(source)
    program = ShaderMultyPhaseProgramm.from_tree(parsed)
    assert program.program == "composite"
    assert program.language == "slang"
    geometry, overlay = program.phases
    assert isinstance(geometry, ShaderPhase)
    assert geometry.phase_mark == "geometry"
    assert geometry.priority == 3
    assert geometry.gl_depth_test is True
    assert geometry.gl_depth_mask is geometry.gl_blend is geometry.gl_cull is None
    assert isinstance(geometry.stages["vertex"], ShasderStage)
    assert geometry.stages["vertex"].source == "void main() {}\n"
    assert geometry.stages["fragment"].source == "float4 main() : SV_Target0 { return float4(1.0); }\n"

    assert overlay.phase_mark == "overlay"
    assert overlay.priority == 0
    assert overlay.gl_depth_mask is False
    assert overlay.gl_depth_test is False
    assert overlay.gl_blend is True
    assert overlay.gl_cull is False
    assert set(overlay.stages) == {"vertex"}
    assert overlay.stages["vertex"].source == "// overlay vertex\n"


def test_shader_phase_descriptors_survive_replacement_of_the_parsed_program():
    program = ShaderMultyPhaseProgramm("phase-descriptors", [ShaderPhase("opaque")])
    from_list = program.phases[0]
    from_lookup = program.get_phase("opaque")
    program.phases = [ShaderPhase("shadow")]
    assert program.get_phase("opaque") is None
    del program
    assert from_list.phase_mark == "opaque"
    assert from_lookup.phase_mark == "opaque"


@pytest.mark.parametrize(("declaration", "kind", "default", "bounds"), [
    ("Float value = 0.5", "Float", 0.5, (None, None)),
    ("Float value = 0.0 range(0.0, 1.0)", "Float", 0.0, (0.0, 1.0)),
    ("Vec3 value = Vec3(0, 1, 0)", "Vec3", (0, 1, 0), (None, None)),
    ("SrgbColor value = SrgbColor(1, 0.5, 0, 1)", "SrgbColor", (1, 0.5, 0, 1), (None, None)),
    ("LinearColor value", "LinearColor", (1, 1, 1, 1), (None, None)),
])
def test_property_preserves_declared_type_default_and_range(declaration, kind, default, bounds):
    prop = parse_property_directive(f"@property {declaration}")
    assert prop.name == "value"
    assert prop.property_type == kind
    assert prop.default == default
    assert (prop.range_min, prop.range_max) == bounds


@pytest.mark.parametrize(
    "directive",
    [
        "@property Color u_color = Color(1, 1, 1, 1)",
        "@property SrgbColor u_color = Color(1, 1, 1, 1)",
        "@property LinearColor u_color = SrgbColor(1, 1, 1, 1)",
    ],
)
def test_parse_property_directive_rejects_legacy_or_mismatched_color_constructor(directive):
    with pytest.raises(RuntimeError, match="SrgbColor|LinearColor"):
        parse_property_directive(directive)


@pytest.mark.parametrize(
    "directive",
    [
        "@property Float u_value = Color(1, 1, 1, 1)",
        "@property Vec4 u_value = Color(1, 1, 1, 1)",
    ],
)
def test_legacy_color_constructor_is_actionable_for_any_declared_type(directive):
    with pytest.raises(RuntimeError, match="SrgbColor.*LinearColor"):
        parse_property_directive(directive)


@pytest.mark.parametrize(
    "directive",
    [
        "@property Vec3 u_value = Vec3(1, 2)",
        "@property LinearColor u_value = LinearColor(1, 2, 3)",
        "@property SrgbColor u_value = SrgbColor(1, 2, 3, 4, 5)",
        "@property Vec2 u_value = [1, 2, 3]",
    ],
)
def test_parse_property_directive_rejects_wrong_component_count(directive):
    with pytest.raises(RuntimeError, match="exactly"):
        parse_property_directive(directive)


@pytest.mark.parametrize(
    "directive",
    [
        "@property Float u_value = 1.0junk",
        "@property Int u_value = 2.5",
        "@property SrgbColor u_value = SrgbColor(1, 0.5junk, 0, 1)",
    ],
)
def test_parse_property_directive_rejects_partial_numeric_defaults(directive):
    with pytest.raises(RuntimeError, match="Invalid"):
        parse_property_directive(directive)


def test_bool_uniform_preserves_type_across_live_and_transactional_writes():
    program = parse_shader_text("""@program BoolParams
@language slang
@property Bool u_on = true
@property Int u_count = 1
@phase opaque
@stage vertex
[shader("vertex")] float4 main(float3 position : POSITION) : SV_Position { return float4(position, 1.0); }
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 { return float4(material.u_on ? material.u_count : 0); }
@endstage
@endphase
""")
    material = create_material_from_parsed(program)
    held = material.read()
    phase = material.get_phase(0)
    assert held.uniforms["u_on"] is True
    assert type(held.uniforms["u_count"]) is int
    phase.set_param("u_on", False)
    assert held.get_phase(0).uniforms["u_on"] is False
    assert material.set_uniform_bool("u_on", True)
    assert held.uniforms["u_on"] is True
    phase.set_uniform_bool("u_on", False)
    assert material.read().version_key == held.version_key
    with pytest.raises(RuntimeError, match="u_count"):
        material.set_params({"u_on": True, "u_count": False})
    assert material.uniforms["u_on"] is False
    assert material.read().version_key == held.version_key
    with pytest.raises(RuntimeError, match="u_on"):
        phase.set_param("u_on", 1)
    material.set_params({"u_on": True, "u_count": 2})
    assert material.uniforms["u_on"] is True
    assert material.uniforms["u_count"] == 2
    assert held.uniforms["u_on"] is False
    version = material.version
    material.set_params({"u_on": True})
    assert material.version == version
    overridden = create_material_from_parsed(program, uniforms={"u_on": False})
    assert overridden.uniforms["u_on"] is False
    overridden.get_phase(0).set_param("u_on", True)
    assert overridden.uniforms["u_on"] is True
    with pytest.raises(RuntimeError, match="u_count"):
        create_material_from_parsed(program, uniforms={"u_count": True})


@pytest.mark.parametrize(("declaration", "default", "encoding"), [
    ("Texture tex encoding(srgb)", None, "srgb"),
    ('Texture2D tex = "normal" encoding(linear)', "normal", "linear"),
    ('Texture2D tex = "white"', "white", None),
    ('Texture2D tex = "normal"', "normal", None),
])
def test_texture_property_encoding_is_independent_of_default(declaration, default, encoding):
    prop = parse_property_directive(f"@property {declaration}")
    assert prop.name == "tex"
    assert prop.property_type == "Texture"
    assert prop.default == default
    assert prop.expected_encoding == encoding


def test_create_material_from_unconstrained_texture_property_uses_linear_default():
    from termin.graphics import TextureEncoding

    program = parse_shader_text("\n".join([
        "@program unconstrained-texture",
        "@language slang",
        '@property Texture2D u_input = "white"',
        "@phase opaque",
        "@stage vertex vs_main",
        "float4 vs_main(float3 position : POSITION) : SV_Position {",
        "    return float4(position, 1.0);",
        "}",
        "@endstage",
        "@stage fragment fs_main",
        "float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {",
        "    return u_input.Sample(uv);",
        "}",
        "@endstage",
        "@endphase",
    ]))

    material = create_material_from_parsed(program)
    texture = material.textures["u_input"]

    assert texture.is_valid
    assert texture.encoding == TextureEncoding.LINEAR

    phase = material.get_phase(0)
    version = material.version
    # The parser binds the default to the phase only. The first explicit
    # assignment also populates the inspector slot.
    assert material.set_texture("u_input", texture) == 1
    assert material.version == version + 1
    for _ in range(2):
        assert material.set_texture("u_input", texture) == 1
        pinned, = material.set_params({}, textures={"u_input": texture})
        assert phase.set_texture("u_input", texture)
        phase.state = phase.state
        assert material.version == version + 1
        with pytest.raises(RuntimeError, match="read-only"):
            pinned.set_texture("u_input", texture)
        with pytest.raises(RuntimeError, match="read-only"):
            pinned.state = pinned.state


@pytest.mark.parametrize(
    ("directive", "message"),
    [
        (
            '@property Texture2D u_albedo = "white" encoding(display-p3)',
            "Unknown texture encoding",
        ),
        (
            "@property Float u_value = 1.0 encoding(linear)",
            "only valid for Texture2D",
        ),
        (
            '@property Texture2D u_albedo = "white" encoding srgb',
            "Malformed encoding",
        ),
        (
            '@property Texture2D u_albedo = "white" '
            "encoding(srgb) encoding(linear)",
            "Duplicate encoding",
        ),
        (
            '@property Texture2D u_albedo = "checker" encoding(srgb)',
            "default must be",
        ),
        (
            '@property Texture2D u_normal = "normal" encoding(srgb)',
            "normal.*encoding\\(linear\\)",
        ),
    ],
)
def test_parse_property_directive_rejects_invalid_encoding_contract(
    directive: str,
    message: str,
) -> None:
    with pytest.raises(RuntimeError, match=message):
        parse_property_directive(directive)


def test_phase_properties_are_exposed_on_the_program_and_only_used_values_enter_the_buffer():
    parsed = parse_shader_text("""@program Props
@language slang
@phase opaque
@property Float roughness = 0.5
@property SrgbColor color = SrgbColor(1, 0, 0, 1)
@property Float metallic = 0.0 range(0, 1)
@stage vertex
void main() {}
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 { return material.color; }
@endstage
@endphase
""")
    roughness, color, metallic = parsed.material_properties
    assert isinstance(roughness, MaterialProperty)
    assert (roughness.name, roughness.default) == ("roughness", 0.5)
    assert (color.name, color.property_type, color.default) == ("color", "SrgbColor", (1, 0, 0, 1))
    assert (metallic.name, metallic.range_min, metallic.range_max) == ("metallic", 0.0, 1.0)

    phase = ShaderPhase.from_tree(parsed.phases[0])
    assert [prop.name for prop in phase.uniforms] == ["color"]
    assert [entry.name for entry in phase.material_ubo_layout.entries] == ["color"]
    assert "import termin_prelude;" in phase.stages["fragment"].source
    assert "struct MaterialParams" not in phase.stages["vertex"].source


def test_property_outside_phase_accepted():
    """@property вне @phase принимается без ошибки (глобальное свойство)."""
    result = parse_shader_text("@language slang\n@property Float u_value = 0.5")
    assert len(result.phases) == 0
    assert len(result.material_properties) == 1
    assert result.material_properties[0].name == "u_value"


@pytest.mark.parametrize("structured", [True, False])
@pytest.mark.parametrize("textured", [True, False])
def test_slang_mesh_contract_only_uses_selected_vertex_entry_inputs(structured, textured):
    import termin.graphics  # noqa: F401

    fields = ["float3 position : POSITION"]
    if textured:
        fields.append("float2 uv : TEXCOORD0")
    declaration = "struct Input { " + "; ".join(fields) + "; };" if structured else ""
    params = "in Input v" if structured else ", ".join(fields)
    prefix = "v." if structured else ""
    coords = prefix + ("uv" if textured else "position.xy")
    source = f"""
@program MeshInputs_{structured}_{textured}
@language slang
@phase opaque
@stage vertex vs_main
{declaration}
// float4 ignored : TANGENT;
/* void vs_main(float3 ignored : NORMAL); */
struct Output {{ float4 position : SV_Position; float2 coords : TEXCOORD0; }};
float4 other(float4 color : COLOR0) {{ return color; }}
[shader("vertex")]
Output vs_main({params}, out float3 normal : NORMAL) {{
    Output result;
    result.position = float4({prefix}position, 1);
    result.coords = {coords};
    normal = float3(0, 0, 1);
    return result;
}}
@endstage
@stage fragment fs_main
[shader("fragment")]
float4 fs_main(float2 coords : TEXCOORD0) : SV_Target0 {{ return float4(coords, 0, 1); }}
@endstage
@endphase
"""
    material = create_material_from_parsed(parse_shader_text(source))
    shader = material.get_phase(0).shader
    inputs = shader.contract["vertex_inputs"]
    assert [item["semantic"] for item in inputs] == (["position", "uv"] if textured else ["position"])
    assert all(item["required"] for item in inputs)


@pytest.mark.parametrize(("field", "semantic"), [
    ("float3 normal : NORMAL;", "normal"),
    ("float2 uv : TEXCOORD0;", "uv"),
])
def test_slang_material_layout_sets_shader_contract_before_sidecar_reflection(field, semantic):
    import termin.graphics  # noqa: F401  # Registers TcShader before TcMaterialPhase.shader casts it.

    shader_text = "\n".join([
        f"@program SlangWithRuntimeLayout_{semantic}",
        "@language slang",
        "@property SrgbColor tint = SrgbColor(1, 1, 1, 1)",
        "@phase opaque",
        "@stage vertex",
        "struct VertexInput {",
        "    float3 position : POSITION;",
        f"    {field}",
        "};",
        "struct VertexOutput { float4 position : SV_Position; };",
        "[shader(\"vertex\")] VertexOutput main(VertexInput input) {",
        "    VertexOutput output;",
        "    output.position = float4(input.position, 1);",
        "    return output;",
        "}",
        "@endstage",
        "@stage fragment",
        "struct FragmentOutput { float4 color : SV_Target0; };",
        "[shader(\"fragment\")] FragmentOutput main() {",
        "    FragmentOutput output;",
        "    output.color = material.tint;",
        "    return output;",
        "}",
        "@endstage",
        "@endphase",
    ])

    material = create_material_from_parsed(parse_shader_text(shader_text))
    shader = material.get_phase(0).shader

    assert shader.material_ubo_entry_count == 1
    assert shader.material_ubo_block_size == 16
    assert shader.find_resource_binding("material") is None
    assert shader.has_contract

    contract = shader.contract
    assert contract["source_kind"] == 4  # TC_SHADER_CONTRACT_SOURCE_DECLARED
    assert "draw_kind" not in contract
    assert {
        input_desc["semantic"]
        for input_desc in contract["vertex_inputs"]
    } == {"position", semantic}
    resources = {resource["name"]: resource for resource in contract["resources"]}
    material_requirement = resources["material"]
    assert material_requirement["kind_name"] == "constant_buffer"
    assert material_requirement["scope_name"] == "material"
    assert material_requirement["size"] == 16
    assert material_requirement["fields"] == [
        {"name": "tint", "type": "SrgbColor", "offset": 0, "size": 16}
    ]

    shader.set_resource_layout([])
    assert shader.find_resource_binding("material") is None
    assert shader.contract == contract


def test_slang_shader_synthesizes_engine_scope_blocks_for_compact_names():
    program = parse_shader_text("""@program SlangEngineScopes
@language slang
@phase opaque
@stage vertex
[shader("vertex")] float4 main(float3 pos : POSITION) : SV_Position {
    float4 world = mul(u_model, float4(pos, 1.0));
    return mul(u_projection, mul(u_view, world));
}
@endstage
@endphase
""")
    vertex = program.phases[0].stages["vertex"].source
    assert "import termin_prelude;" in vertex
    assert "[[TerminScope(\"frame\")]]" in vertex
    assert "#define u_view per_frame.u_view" in vertex
    assert "#define u_projection per_frame.u_projection" in vertex
    assert "[[TerminScope(\"draw\")]]" in vertex
    assert "#define u_model draw_data._u_model" in vertex
    assert vertex.count("ConstantBuffer<PerFrame> per_frame;") == 1
    assert vertex.count("ConstantBuffer<DrawData> draw_data;") == 1


def test_texture_properties_declare_each_used_sampler_once_before_the_entry():
    phase = parse_shader_text("""@program Textures
@language slang
@property Texture2D albedo = "white" encoding(srgb)
@property Texture2D mask = "white" encoding(linear)
@property Texture2D unused = "white"
@phase opaque
@stage fragment
Sampler2D mask;
[shader("fragment")] float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return albedo.Sample(uv) * mask.Sample(uv);
}
@endstage
@endphase
""").phases[0]
    assert [(prop.name, prop.property_type) for prop in phase.uniforms] == [
        ("albedo", "Texture"), ("mask", "Texture")
    ]
    assert phase.material_ubo_layout.entries == []
    fragment = phase.stages["fragment"].source
    assert "import termin_prelude;" in fragment
    assert '[[TerminScope("material")]]' in fragment
    assert "register(" not in fragment and "layout(" not in fragment
    for name in ("albedo", "mask"):
        declaration = f"Sampler2D {name};"
        assert fragment.count(declaration) == 1
        assert fragment.index(declaration) < fragment.index('[shader("fragment")]')
    assert "unused" not in fragment


@pytest.mark.parametrize(("expression", "roughness", "expected"), [
    ("material.roughness", "roughness", {"material": 3, "albedo": 2}),
    ("material.roughness", "0.5", {"material": 1, "albedo": 2}),
    ("0.01", "roughness", {"material": 2, "albedo": 2}),
])
def test_surface_deformation_declares_resources_per_stage(expression, roughness, expected):
    _register_surface_contracts()
    text = _surface_shader()
    start, end = text.index("@stage vertex"), text.index("@endstage")
    text = text[:start] + f"""@stage vertex termin_deform_world
TerminWorldVertex termin_deform_world(TerminWorldVertex world) {{
    world.position.x += {expression};
    return world;
}}
""" + text[end:]
    text = text.replace("result.perceptual_roughness = roughness;", f"result.perceptual_roughness = {roughness};")
    phase = parse_shader_text(text).phases[0]
    # TC_SHADER_STAGE_VERTEX = 1, TC_SHADER_STAGE_FRAGMENT = 2.
    assert {r.name: r.stage_mask for r in phase.surface_producer.resources} == expected


def test_surface_producer_metadata_parses_and_publishes_to_tc_shader():
    _register_surface_contracts()

    program = parse_shader_text(_surface_shader())
    producer = program.phases[0].surface_producer
    assert producer is not None
    assert producer.contract_id == "termin.surface.standard-pbr"
    assert producer.contract_version == 1
    assert producer.surface_type_name == "TerminStandardSurfaceV1"
    assert producer.evaluator_entry == "evaluate_surface"
    assert "evaluate_surface(FragmentInput input)" in producer.evaluator_source
    assert producer.source_identity.startswith(
        "termin.surface.standard-pbr@1:evaluator-fnv1a64:"
    )
    assert [
        (item.semantic, item.value_type)
        for item in producer.required_fragment_inputs
    ] == [
        ("world_pos", "float3"),
        ("normal_world", "float3"),
    ]
    assert {resource.name for resource in producer.resources} == {
        "material",
        "albedo",
    }

    material = create_material_from_parsed(program)
    shader = material.phases[0].shader
    assert shader.is_executable is False
    assert shader.program_role.name == "SURFACE_PRODUCER"
    runtime = shader.surface_producer
    assert runtime["contract_id"] == "termin.surface.standard-pbr"
    assert runtime["contract_version"] == 1
    assert runtime["surface_type_name"] == "TerminStandardSurfaceV1"
    assert runtime["evaluator_entry"] == "evaluate_surface"
    assert [item["semantic"] for item in runtime["fragment_inputs"]] == [
        "world_pos",
        "normal_world",
    ]
    assert {resource["name"] for resource in runtime["resources"]} == {
        "material",
        "albedo",
    }


@pytest.mark.parametrize(("label", "expression", "error"), [
    ("comment", "float3(0) /* get_camera_position() */", None),
    ("camera", "get_camera_position() - input.world_pos", "camera and lighting"),
    ("screen", "input.pixel.xyz", "screen position"),
    ("lighting", "termin_lighting.get_ambient_color()", "camera and lighting"),
    ("lightmap", "termin_lightmap.lightmap_diffuse(input.uv, float3(1), 0, 1)", "camera and lighting"),
    ("specular", "termin_ibl_specular.sample_ibl_prefiltered_specular(input.normal_world, 0)", "camera and lighting"),
])
def test_bake_surface_rejects_view_dependent_evaluators(label, expression, error):
    _register_surface_contracts()
    text = _surface_shader().replace("surface-demo", f"bake-surface-{label}").replace(
        "@stage fragment", "@stage fragment\nstruct FragmentInput { float4 pixel : SV_Position; };"
    ).replace("result.emission = float3(0.0)", f"result.emission = {expression}")
    material = create_material_from_parsed(parse_shader_text(text))
    shader = material.phases[0].shader
    if error is None:
        validate_bake_surface(shader)
    else:
        with pytest.raises(ValueError, match=error):
            validate_bake_surface(shader)


def test_surface_fingerprint_follows_transitive_imports_without_a_device(tmp_path, monkeypatch):
    _register_surface_contracts()
    monkeypatch.setenv("TERMIN_BUILTIN_SHADER_ROOT", str(tmp_path))
    (tmp_path / "outer.slang").write_text("import inner;", encoding="utf-8")
    inner = tmp_path / "inner.slang"
    inner.write_text("public float light() { return 1.0; }", encoding="utf-8")
    source = _surface_shader().replace("surface-demo", "bake-imports").replace(
        "@stage fragment", "@stage fragment\nimport outer;"
    )
    material = create_material_from_parsed(parse_shader_text(source))
    shader = material.phases[0].shader
    first = shader.surface_dependency_fingerprint()
    assert first and first == shader.surface_dependency_fingerprint()
    inner.write_text("public float light() { return 2.0; }", encoding="utf-8")
    assert first != shader.surface_dependency_fingerprint()


def test_surface_producer_accepts_project_owned_exact_contract():
    descriptor = SurfaceContractDescriptor()
    descriptor.key = SurfaceContractKey("game.surface.weathered", 3)
    descriptor.debug_name = "Weathered Surface v3"
    descriptor.surface_type_name = "GameWeatheredSurfaceV3"
    descriptor.interface_source = (
        "struct GameWeatheredSurfaceV3 { float wetness; };"
    )
    descriptor.source_identity = "game-weathered-v3-a"
    assert SurfaceContractRegistry.register_contract(
        descriptor,
        "shader-parser-project-test",
    )
    try:
        program = parse_shader_text(
            "\n".join(
                [
                    "@program project-surface",
                    "@language slang",
                    "@phase opaque",
                    (
                        "@surface contract=game.surface.weathered version=3 "
                        "type=GameWeatheredSurfaceV3 entry=evaluate_weathered"
                    ),
                    "@surfaceInput world_pos float3",
                    "@stage vertex vs_main",
                    "float4 vs_main(float3 position : POSITION) : SV_Position {",
                    "    return float4(position, 1.0);",
                    "}",
                    "@endstage",
                    "@stage fragment",
                    (
                        "GameWeatheredSurfaceV3 "
                        "evaluate_weathered(FragmentInput input) {"
                    ),
                    "    GameWeatheredSurfaceV3 result;",
                    "    result.wetness = input.world_pos.y;",
                    "    return result;",
                    "}",
                    "@endstage",
                    "@endphase",
                ]
            )
        )
        producer = program.phases[0].surface_producer
        assert producer is not None
        assert producer.contract_id == "game.surface.weathered"
        assert producer.contract_version == 3
    finally:
        assert SurfaceContractRegistry.unregister_contract(
            SurfaceContractKey("game.surface.weathered", 3),
            "shader-parser-project-test",
        )


@pytest.mark.parametrize(
    ("shader_text", "message"),
    [
        (
            _surface_shader(contract="missing.surface.contract"),
            "Unknown surface contract",
        ),
        (
            _surface_shader(surface_type="WrongSurfaceType"),
            "Surface contract type mismatch",
        ),
        (
            _surface_shader(evaluator_name="not_the_declared_entry"),
            "Surface evaluator entry",
        ),
    ],
)
def test_surface_producer_rejects_invalid_contract_or_evaluator(
    shader_text: str,
    message: str,
):
    _register_surface_contracts()
    with pytest.raises(RuntimeError, match=message):
        parse_shader_text(shader_text)


def test_surface_evaluator_rejects_engine_uniforms():
    _register_surface_contracts()
    shader_text = _surface_shader().replace(
        "result.normal_world = input.normal_world;",
        (
            "result.normal_world = input.normal_world;\n"
            "    result.emission = mul(u_model, float4(input.world_pos, 1.0)).xyz;"
        ),
    )
    with pytest.raises(
        RuntimeError,
        match="must receive world/pass data through @surfaceInput",
    ):
        parse_shader_text(shader_text)


def test_surface_input_requires_surface_declaration():
    with pytest.raises(RuntimeError, match="must follow @surface"):
        parse_shader_text(
            "\n".join(
                [
                    "@language slang",
                    "@phase opaque",
                    "@surfaceInput world_pos float3",
                    "@endphase",
                ]
            )
        )


def test_final_color_shader_remains_executable_without_surface_metadata():
    program = parse_shader_text(
        "\n".join(
            [
                "@program final-color",
                "@language slang",
                "@phase opaque",
                "@stage vertex vs_main",
                "float4 vs_main(float3 position : POSITION) : SV_Position {",
                "    return float4(position, 1.0);",
                "}",
                "@endstage",
                "@stage fragment fs_main",
                "float4 fs_main() : SV_Target0 { return float4(1.0); }",
                "@endstage",
                "@endphase",
            ]
        )
    )
    assert program.phases[0].surface_producer is None
    material = create_material_from_parsed(program)
    shader = material.phases[0].shader
    assert shader.is_executable is True
    assert shader.program_role.name == "EXECUTABLE"
    assert shader.surface_producer is None


def test_parsed_material_failure_keeps_an_existing_declaration_unloaded():
    from uuid import uuid4

    from termin.materials import TcMaterial

    _register_surface_contracts()
    program = parse_shader_text(_surface_shader())
    uuid = str(uuid4())
    declared = TcMaterial.declare(uuid, "Lazy")
    with pytest.raises(ValueError, match="expects SrgbColor"):
        create_material_from_parsed(program, shader_uuid=uuid, color=(1.0, 0.0, 0.0, 1.0))
    assert not declared.is_loaded
    assert declared.name == "Lazy"
    material = create_material_from_parsed(program, shader_uuid=uuid)
    assert declared._same_record(material)
    assert material.version == 1
    assert material.phase_count == 1
