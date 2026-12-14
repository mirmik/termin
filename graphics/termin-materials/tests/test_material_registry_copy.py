from uuid import uuid4

import pytest

from termin.graphics import ShaderLanguage
from termin.materials import TcMaterial, tc_material_get_all_info


VERTEX = """
#version 450
layout(location=0) in vec3 in_position;
void main() { gl_Position = vec4(in_position, 1.0); }
"""


FRAGMENT = """
#version 450
layout(location=0) out vec4 out_color;
void main() { out_color = vec4(1.0); }
"""


def test_add_phase_from_sources_requires_explicit_language() -> None:
    material = TcMaterial.create("ExplicitShaderLanguageMaterial", "")
    with pytest.raises(ValueError, match="requires an explicit shader language"):
        material.add_phase_from_sources(VERTEX, FRAGMENT)


def test_raw_glsl_phase_does_not_infer_engine_resource_layout() -> None:
    import termin.graphics  # noqa: F401  # Registers TcShader before TcMaterialPhase.shader casts it.

    material = TcMaterial.create("RawGlslEngineLayoutMaterial", "")
    phase = material.add_phase_from_sources(
        """
#version 450
layout(location=0) in vec3 in_position;
uniform mat4 u_model;
uniform mat4 u_view;
uniform mat4 u_projection;
void main() {
    gl_Position = u_projection * u_view * u_model * vec4(in_position, 1.0);
}
""",
        FRAGMENT,
        "",
        "RawGlslEngineLayoutShader",
        "opaque",
        0,
        language=ShaderLanguage.GLSL.value,
    )
    assert phase is not None

    shader = phase.shader
    assert shader.resource_binding_count == 0
    assert shader.find_resource_binding("per_frame") is None
    assert shader.find_resource_binding("draw_data") is None


def test_material_copy_survives_registry_growth() -> None:
    source = TcMaterial.create("PoolGrowthSource", "")
    assert source.is_valid
    phase = source.add_phase_from_sources(
        VERTEX,
        FRAGMENT,
        "",
        "PoolGrowthShader",
        "opaque",
        0,
        language=ShaderLanguage.GLSL.value,
    )
    assert phase is not None

    copies = []
    for index in range(160):
        copied = source.copy("")
        assert copied.is_valid
        assert copied.phase_count == 1
        assert copied.get_phase(0).phase_mark == "opaque"
        copied.name = f"PoolGrowthCopy_{index}"
        copies.append(copied)

    phase.set_uniform_float("u_after_growth", 10.0)
    assert source.get_phase(0).uniforms["u_after_growth"] == pytest.approx(10.0)


def test_replace_content_preserves_identity_and_shader_lifetime() -> None:
    destination = TcMaterial.create("LiveMaterial", "")
    identity = destination.uuid
    source = TcMaterial.create("AuthoredMaterial", "")
    source.source_path = "/authored/material.material"
    source.set_shader_program_dependency("authored-program", 4)
    phase = source.add_phase_from_sources(
        VERTEX, FRAGMENT, "", "ReplacementShader", "opaque", 0,
        language=ShaderLanguage.GLSL.value,
    )
    shader_uuid = phase.shader.uuid
    phase.declare_texture("u_input")
    source.set_texture_source("u_input", "render_target", "Panel", "color")
    destination_version = destination.version

    assert destination.replace_content(source)
    assert destination.uuid == identity
    assert destination.name == "AuthoredMaterial"
    assert destination.source_path == source.source_path
    assert destination.shader_program_uuid == "authored-program"
    assert destination.shader_program_version == 4
    assert destination.version > destination_version
    assert destination.phase_count == 1
    assert destination.texture_sources == source.texture_sources

    # The replacement owns its shader reference after the staged owner dies.
    del phase
    del source
    assert destination.get_phase(0).shader.is_valid
    assert destination.get_phase(0).shader.uuid == shader_uuid
    destination.get_phase(0).set_uniform_float("u_probe", 2.0)
    assert destination.uniforms["u_probe"] == pytest.approx(2.0)
    assert destination.replace_content(destination)
    assert not destination.replace_content(TcMaterial())
    assert destination.phase_count == 1


def test_declare_and_wrap_do_not_leak_strong_owners() -> None:
    uuid = str(uuid4())
    def owners():
        return [v["ref_count"] for v in tc_material_get_all_info() if v["uuid"] == uuid]

    declared = TcMaterial.declare(uuid, "Strong declaration")
    assert declared.is_valid and not declared.is_loaded
    assert owners() == [1]
    duplicate = TcMaterial.declare(uuid)
    loaded = TcMaterial.get_or_create(uuid, "Strong declaration")
    assert declared.is_loaded and loaded._same_record(duplicate)
    assert owners() == [3]
    retained = loaded.read()
    assert owners() == [3]
    copy = loaded.copy("")
    copy_uuid = copy.uuid
    del copy
    assert not TcMaterial.from_uuid(copy_uuid).is_valid
    del declared, duplicate, loaded
    assert not TcMaterial.from_uuid(uuid).is_valid
    assert owners() == []
    assert retained.uuid == uuid


def test_replace_rejects_stale_version_and_reissued_uuid() -> None:
    uuid = str(uuid4())
    original = TcMaterial.create("Original", uuid)
    expected = original.version
    staged = TcMaterial.create("Staged", "")
    original.name = "Concurrent update"
    assert not original.replace_content(staged, expected_version=expected)
    current = original.read()
    assert current.name == "Concurrent update"
    assert original._unpublish()
    assert not TcMaterial.from_uuid(uuid).is_valid
    successor = TcMaterial.create("Successor", uuid)
    assert successor.is_valid and not successor._same_record(original)
    assert not original.replace_content(staged, expected_version=current.version)
    assert successor.name == "Successor"
    assert current.name == "Concurrent update"


def test_stale_shader_metadata_update_preserves_changed_material() -> None:
    material = TcMaterial.create("Live", "")
    expected = material.version
    material.set_shader_program_dependency("current-program", 7, expected_version=expected)
    with pytest.raises(RuntimeError, match="changed before shader dependency update"):
        material.set_shader_program_dependency("stale-program", 8, expected_version=expected)
    assert material.shader_program_uuid == "current-program"
    assert material.shader_program_version == 7
    assert material.version == expected + 1
