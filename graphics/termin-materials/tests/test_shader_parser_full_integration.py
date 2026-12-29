import pytest

from termin.materials import SurfaceContractRegistry, parse_shader_text
from termin.stdlib import stdlib_root


def test_stdlib_blinn_phong_uses_slang_scope_model():
    shader_path = stdlib_root() / "shaders" / "BlinnPhong.shader"
    program = parse_shader_text(shader_path.read_text(encoding="utf-8"))

    phase = program.phases[0]
    properties = {prop.name: prop.property_type for prop in program.material_properties}
    assert properties["u_diffuse_color"] == "SrgbColor"
    assert properties["u_specular_color"] == "SrgbColor"
    vertex = phase.stages["vertex"].source
    assert "[[TerminScope(\"frame\")]]" in vertex
    assert "ConstantBuffer<PerFrame> per_frame;" in vertex
    assert "[[TerminScope(\"draw\")]]" in vertex
    assert "ConstantBuffer<DrawData> draw_data;" in vertex
    assert "#version" not in vertex
    assert "layout(" not in vertex

    fragment = phase.stages["fragment"].source
    assert "import termin_lighting;" in fragment
    assert "import termin_shadows;" in fragment
    assert "[[TerminScope(\"material\")]]" in fragment
    assert "ConstantBuffer<MaterialParams> material;" in fragment
    assert "Sampler2D u_diffuse_texture;" in fragment
    assert "#version" not in fragment
    assert "layout(" not in fragment


@pytest.mark.parametrize("name", ["SlangNormalColor", "SlangTexturedNormal"])
def test_stdlib_normal_material_uses_its_registered_shader(name):
    from termin.graphics import ShaderArtifactPolicy, ShaderLanguage
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.shader_asset import ShaderAsset
    from termin.default_assets.resource_manager import DefaultResourceManager

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    stdlib = stdlib_root()
    rm.register_shader_asset(name, ShaderAsset.from_file(stdlib / "shaders" / f"{name}.shader", name=name))
    material = MaterialAsset.from_file(stdlib / "materials" / f"{name}.material", name=name).material

    assert material is not None
    program = rm.get_shader(name)
    assert program is not None
    assert material.shader_program_uuid == program.uuid
    assert material.shader_program_version == program.version
    assert material.phase_count == 1
    phase = material.get_phase(0)
    shader = phase.shader
    assert shader.uuid == program.phases[0]["shader"].uuid
    assert shader.language == ShaderLanguage.SLANG
    assert shader.artifact_policy == ShaderArtifactPolicy.REQUIRED
    vertex = shader.vertex_source
    assert "import termin_prelude;" in vertex
    assert '[[TerminScope("frame")]]' in vertex
    assert '[[TerminScope("draw")]]' in vertex
    assert 'draw_data.u_model' in vertex
    for stage in (vertex, shader.fragment_source):
        assert "#version" not in stage
        assert "[[vk::" not in stage
        assert "register(" not in stage

    if name == "SlangTexturedNormal":
        assert phase.uniform_count == 1
        assert phase.uniforms["u_tint_color"].r == pytest.approx(1.0)
        assert phase.texture_count == 1
        assert set(material.textures) == {"u_tint_texture"}
        assert "Sampler2D u_tint_texture;" in shader.fragment_source
        assert "material.u_tint_color" in shader.fragment_source


def test_builtin_pbr_shader_uses_slang_scope_model():
    assert SurfaceContractRegistry.register_builtins()
    expected_material_textures = [
        "u_albedo_texture",
        "u_normal_texture",
        "u_metallic_roughness_texture",
        "u_occlusion_texture",
        "u_emissive_texture",
    ]

    stdlib = stdlib_root()
    program = parse_shader_text(
        (stdlib / "shaders" / "CookTorrancePBR.shader").read_text(encoding="utf-8")
    )
    assert program.program == "CookTorrancePBR"
    assert program.language == "slang"
    properties = {prop.name: prop.property_type for prop in program.material_properties}
    assert properties["u_color"] == "SrgbColor"
    assert properties["u_emission_color"] == "SrgbColor"
    assert "lighting_ubo" not in program.features
    assert len(program.phases) == 2

    phase = next(phase for phase in program.phases if phase.phase_mark == "opaque")
    assert phase.phase_mark == "opaque"
    assert phase.available_marks == ["opaque", "transparent"]
    assert not phase.material_ubo_layout.empty()
    assert phase.material_texture_resources == expected_material_textures

    vertex = phase.stages["vertex"].source
    assert "import termin_prelude;" in vertex
    assert "[[TerminScope(\"frame\")]]" in vertex
    assert "ConstantBuffer<PerFrame> per_frame;" in vertex
    assert "[[TerminScope(\"draw\")]]" in vertex
    assert "ConstantBuffer<DrawData> draw_data;" in vertex
    assert "#version" not in vertex
    assert "layout(" not in vertex

    fragment = phase.stages["fragment"].source
    assert "import termin_prelude;" in fragment
    assert "[[TerminScope(\"material\")]]" in fragment
    assert "ConstantBuffer<MaterialParams> material;" in fragment
    assert "Sampler2D u_albedo_texture;" in fragment
    assert "Sampler2D u_normal_texture;" in fragment
    assert "Sampler2D u_metallic_roughness_texture;" in fragment
    assert "import termin_lighting;" not in fragment
    assert "import termin_shadows;" not in fragment
    assert "struct LightingBlock" not in fragment
    assert "struct ShadowBlock" not in fragment
    assert "material.u_metallic" in fragment
    assert "material.u_subsurface" not in fragment
    assert "material.u_diffuse_mul" not in fragment
    assert phase.surface_producer is not None
    assert phase.surface_producer.contract_id == "termin.surface.standard-pbr"
    assert phase.surface_producer.contract_version == 1
    assert phase.surface_producer.evaluator_entry == "evaluate_standard_surface"
    assert "#version" not in fragment
    assert "layout(" not in fragment

    shadow_phase = next(phase for phase in program.phases if phase.phase_mark == "shadow")
    assert shadow_phase.phase_mark == "shadow"
    assert "[[TerminScope(\"frame\")]]" in shadow_phase.stages["vertex"].source
    assert "[[TerminScope(\"draw\")]]" in shadow_phase.stages["vertex"].source


def test_subsurface_pbr_preserves_the_artistic_final_color_model():
    stdlib = stdlib_root()
    program = parse_shader_text(
        (
            stdlib / "shaders" / "CookTorrancePBRSubsurface.shader"
        ).read_text(encoding="utf-8")
    )
    assert program.program == "CookTorrancePBRSubsurface"
    properties = {prop.name: prop.property_type for prop in program.material_properties}
    assert properties["u_color"] == "SrgbColor"
    assert properties["u_emission_color"] == "SrgbColor"
    assert "lighting_ubo" in program.features
    assert len(program.phases) == 2

    phase = next(phase for phase in program.phases if phase.phase_mark == "opaque")
    assert phase.surface_producer is None
    assert {prop.name for prop in program.material_properties} >= {
        "u_subsurface",
        "u_diffuse_mul",
    }
    fragment = phase.stages["fragment"].source
    assert "import termin_lighting;" in fragment
    assert "import termin_shadows;" in fragment
    assert "material.u_subsurface" in fragment
    assert "material.u_diffuse_mul" in fragment
    assert "wrap_diffuse" in fragment
