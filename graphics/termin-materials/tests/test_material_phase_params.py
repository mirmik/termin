from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
from uuid import uuid4

import numpy as np
import pytest

from termin.geombase import LinearColor, Mat44, Mat44f, SrgbColor, Vec2, Vec3, Vec4
from termin.graphics import ShaderLanguage, TcShader, TcTexture
from termin.materials import TcMaterial, TcRenderState
from termin.materials._materials_native import _publish_material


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


def _add_phase(material):
    return material.add_phase_from_sources(
        VERTEX,
        FRAGMENT,
        "",
        "TypedMatrixParamShader",
        "opaque",
        0,
        language=ShaderLanguage.GLSL.value,
    )


def _phase():
    material = TcMaterial.create("TypedMatrixParamMaterial", "")
    phase = _add_phase(material)
    assert phase is not None
    return phase


@pytest.mark.parametrize("accessor", ["add_phase_from_sources", "add_phase", "get_phase", "default_phase", "phases"])
def test_phase_keeps_material_alive_after_the_owner_leaves_scope(accessor) -> None:
    uuid = str(uuid4())

    def create_phase():
        material = TcMaterial.create("BorrowedPhaseMaterial", uuid)
        first = _add_phase(material)
        if accessor == "add_phase_from_sources":
            return first
        if accessor == "add_phase":
            return material.add_phase(first.shader)
        if accessor == "get_phase":
            return material.get_phase(0)
        if accessor == "default_phase":
            return material.default_phase()
        return material.phases[0]

    phase = create_phase()
    assert TcMaterial.from_uuid(uuid).is_valid
    phase.set_param("u_probe", 3.25)
    owner = TcMaterial.from_uuid(uuid)
    same_phase = owner.get_phase(1 if accessor == "add_phase" else 0)
    assert {phase, same_phase} == {phase}
    assert same_phase.uniforms["u_probe"] == pytest.approx(3.25)
    del same_phase, owner, phase
    assert not TcMaterial.from_uuid(uuid).is_valid


def test_phase_detects_removed_slot() -> None:
    material = TcMaterial.create("RemovedPhaseMaterial", "")
    phase = _add_phase(material)
    material.clear_phases()
    assert material.get_phase(0) is None
    with pytest.raises(RuntimeError, match="material phase is no longer available"):
        phase.set_param("u_probe", 4.0)


@pytest.mark.parametrize("matrix_type", [Mat44f, Mat44])
def test_set_param_accepts_typed_column_major_mat4(matrix_type) -> None:
    phase = _phase()
    matrix = matrix_type.zero()
    for column in range(4):
        for row in range(4):
            matrix[column, row] = column * 10 + row

    phase.set_param("u_transform", matrix)

    stored = phase.uniforms["u_transform"]
    assert isinstance(stored, Mat44f)
    for column in range(4):
        for row in range(4):
            assert stored[column, row] == pytest.approx(column * 10 + row)


def test_set_param_rejects_ambiguous_raw_mat4_buffer() -> None:
    phase = _phase()
    c_order_matrix = np.arange(16, dtype=np.float32).reshape(4, 4)

    with pytest.raises(RuntimeError, match="raw 16-element buffers"):
        phase.set_param("u_transform", c_order_matrix)

    assert "u_transform" not in phase.uniforms


def test_constructor_distinguishes_bool_and_int_uniforms() -> None:
    shader = TcShader.get_or_create(str(uuid4()))
    material = TcMaterial(name="Switch", shader=shader, uniforms={"u_on": True, "u_count": 1})
    assert material.uniforms["u_on"] is True
    assert type(material.uniforms["u_count"]) is int
    material.set_params({"u_on": False, "u_count": 0})
    assert material.uniforms["u_on"] is False
    assert type(material.uniforms["u_count"]) is int


def test_set_param_preserves_distinct_color_kinds() -> None:
    phase = _phase()

    phase.set_param("u_authored", SrgbColor(0.25, 0.5, 0.75, 1.0))
    phase.set_param("u_radiance", LinearColor(2.0, 1.5, 0.5, 0.75))
    phase.set_param("u_numeric", Vec4(0.25, 0.5, 0.75, 1.0))

    assert isinstance(phase.uniforms["u_authored"], SrgbColor)
    assert isinstance(phase.uniforms["u_radiance"], LinearColor)
    assert isinstance(phase.uniforms["u_numeric"], Vec4)
    assert phase.get_uniform_srgb_color("u_authored").g == pytest.approx(0.5)
    assert phase.get_uniform_linear_color("u_radiance").r == pytest.approx(2.0)


def test_color_uniform_kind_cannot_change_in_place() -> None:
    phase = _phase()
    phase.set_uniform_srgb_color("u_color", SrgbColor(0.1, 0.2, 0.3, 1.0))

    with pytest.raises(RuntimeError, match="linear color uniform"):
        phase.set_uniform_linear_color("u_color", LinearColor(0.1, 0.2, 0.3, 1.0))

    stored = phase.uniforms["u_color"]
    assert isinstance(stored, SrgbColor)
    assert stored.r == pytest.approx(0.1)


def test_read_sees_live_uniforms_and_outlives_slot_and_record() -> None:
    uuid = str(uuid4())
    material = TcMaterial.create("Snapshot", uuid)
    live = _add_phase(material)
    live.set_param("u_probe", 3.25)
    old = material.read()
    phase = old.get_phase(0)
    assert phase == old.phases[0]
    assert phase != live
    old_key = old.version_key
    shader_uuid = phase.shader.uuid

    material.set_uniform_float("u_probe", 4.5)
    assert phase.uniforms["u_probe"] == pytest.approx(4.5)
    live.set_param("u_probe", 7.5)
    assert live.uniforms["u_probe"] == pytest.approx(7.5)
    assert old.uniforms["u_probe"] == pytest.approx(7.5)
    assert material.read().version_key == old_key
    with pytest.raises(RuntimeError, match="read-only"):
        phase.set_param("u_probe", 9.0)
    material.clear_phases()
    with pytest.raises(RuntimeError, match="no longer available"):
        _ = live.uniforms
    del material, live, old
    assert not TcMaterial.from_uuid(uuid).is_valid

    replacement = TcMaterial.create("Reissued", uuid)
    assert replacement.read().version_key != old_key
    assert replacement.phase_count == 0
    assert phase.uniforms["u_probe"] == pytest.approx(7.5)
    assert phase.shader.is_valid and phase.shader.uuid == shader_uuid


def test_cull_override_is_atomic_and_survives_phase_selection() -> None:
    source = TcMaterial.create("Sidedness", "")
    surface = _add_phase(source)
    surface.set_available_marks(["opaque", "transparent"])
    source.add_phase(surface.shader, "shadow")
    material = source.copy("")
    previous = material.read()
    updated, = material.set_params({"u_gain": 0.5}, phase=surface.phase, cull=False,
                                   expected_version=previous.version)
    assert material.version == previous.version + 1
    assert not updated.state.cull and updated.uniforms["u_gain"] == 0.5
    assert material.get_phase(1).state.cull
    assert all(p.state.cull for p in previous.phases)
    assert all(p.state.cull for p in source.read_phases())
    material.set_params({}, phase=surface.phase, cull=False)
    assert material.version == previous.version + 1
    material.get_phase(0).set_phase_mark("transparent")
    assert not material.get_phase(0).state.cull
    material.set_params({}, cull=True)
    material.get_phase(0).set_phase_mark("opaque")
    assert material.get_phase(0).state.cull


def test_set_params_is_atomic_skips_unchanged_values_and_filters_phases() -> None:
    material = TcMaterial.create("BatchedParams", "")
    opaque = _add_phase(material)
    transparent = material.add_phase(opaque.shader, "transparent")
    params = {"u_gain": 0.25, "u_count": 3, "u_tint": SrgbColor(0.5, 0.0, 0.5, 1.0)}
    before = material.version
    first, = material.set_params(params, phase=opaque.phase)
    assert material.version == before + 1
    assert first.uniforms["u_count"] == 3
    assert transparent.uniforms == {}
    assert material.set_params(params, phase=opaque.phase) == [first]
    assert material.version == before + 1

    with pytest.raises(RuntimeError, match="u_count"):
        material.set_params({"u_gain": 0.9, "u_count": 3.5})
    assert material.version == before + 1
    assert opaque.uniforms["u_gain"] == pytest.approx(0.25)
    assert transparent.uniforms == {}

    updated = material.set_params({"u_gain": 0.5})
    assert material.version == before + 2
    assert updated == material.read_phases()
    assert [p.uniforms["u_gain"] for p in updated] == [0.5, 0.5]
    assert first.uniforms["u_gain"] == 0.25


def test_parallel_readers_keep_old_phases_after_unpublish_and_reuse() -> None:
    from termin.materials import tc_material_get_all_info

    uuid = str(uuid4())
    owner = TcMaterial.create("Reader lifetime", uuid)
    first = _add_phase(owner)
    owner.add_phase(first.shader, "transparent")
    del first
    owner.set_params({"u_epoch": 1})
    key = owner.read().version_key
    step = Barrier(3, timeout=10)

    def read_old_phases():
        view = TcMaterial.from_uuid(uuid).read()
        phases = view.phases
        assert view.version_key == key
        del view
        step.wait()
        step.wait()
        assert [p.phase_mark for p in phases] == ["opaque", "transparent"]
        assert [p.uniforms["u_epoch"] for p in phases] == [1, 1]
        assert all(p.shader.is_valid for p in phases)
        return phases

    with ThreadPoolExecutor(max_workers=2) as pool:
        readers = [pool.submit(read_old_phases) for _ in range(2)]
        step.wait()
        owner.set_params({"u_epoch": 2})
        assert [p.uniforms["u_epoch"] for p in owner.read_phases()] == [2, 2]
        assert owner._unpublish()
        del owner
        assert not any(info["uuid"] == uuid for info in tc_material_get_all_info())
        successor = TcMaterial.create("Reissued", uuid)
        assert successor.read().version_key != key
        step.wait()
        assert readers[0].result() == readers[1].result()


def test_stale_publication_cannot_overwrite_a_live_slot() -> None:
    material = TcMaterial.create("Current", "")
    live = _add_phase(material)
    expected = material.version
    phases = [(live.shader, "transparent", [("transparent", 1, TcRenderState.transparent())])]
    material.set_params({"u_current": 2.0})
    published = material.read()
    with pytest.raises(RuntimeError, match="publish"):
        _publish_material(material, expected, "Staged", "", "", "", 0, phases, {"u_staged": 1.0}, {}, {})
    assert material.read().version_key == published.version_key
    assert material.name == "Current"
    assert live.phase_mark == "opaque"
    assert live.uniforms == {"u_current": 2.0}


def _import_dependencies():
    shader = TcShader.get_or_create(str(uuid4()))
    assert shader.set_language(ShaderLanguage.GLSL)
    assert shader.set_sources(VERTEX, FRAGMENT)
    texture = TcTexture.from_data(np.array([[[1, 2, 3]]], dtype=np.uint8), 1, 1, 3, uuid=str(uuid4()))
    return shader, texture


def test_publish_material_retains_records_until_the_last_phase_reader_leaves() -> None:
    material = TcMaterial.create("Pending", "")
    expected = material.version
    shader, texture = _import_dependencies()
    shader_uuid, texture_uuid = shader.uuid, texture.uuid
    marks = ["opaque", "transparent"]
    options = [("opaque", 2, TcRenderState.opaque()), ("transparent", 3, TcRenderState.transparent())]
    program_uuid = str(uuid4())
    matrix = Mat44f.zero()
    matrix[2, 3] = 4.5
    uniforms = {
        "u_gain": 0.125, "u_count": 2, "u_transform": matrix,
        "u_uv": Vec2(3.0, 4.0), "u_direction": Vec3(1.0, 0.5, 0.0), "u_vector": Vec4(0.0, 1.0, 2.0, 3.0),
        "u_tint": SrgbColor(0.5, 0.25, 0.0, 1.0), "u_radiance": LinearColor(2.0, 1.0, 0.0, 1.0),
    }
    sources = {"u_panel": {"kind": "render_target", "target": "Panel", "channel": "depth"}}
    assert _publish_material(
        material, expected, "Imported", "file.material", "TestShader", program_uuid, 7,
        [
            (shader.pinned(), "opaque", options),
            (shader.pinned(), "transparent", options),
        ],
        uniforms, {"u_albedo": texture, "u_custom": texture}, sources,
        texture_slots={"u_albedo": "linear", "u_panel": None},
    ) is None
    del shader, texture
    held = material.read()
    assert held.version == expected + 1
    assert (held.name, held.source_path, held.shader_name) == ("Imported", "file.material", "TestShader")
    assert (held.shader_program_uuid, held.shader_program_version) == (program_uuid, 7)
    assert held.texture_sources == sources
    assert [phase.priority for phase in held.phases] == [2, 3]
    assert [phase.state.blend for phase in held.phases] == [False, True]
    for phase in held.phases:
        assert phase.available_marks == marks
        assert phase.texture_count == 3
        assert phase.shader.uuid == shader_uuid
        assert phase.textures["u_custom"].uuid == phase.textures["u_albedo"].uuid == texture_uuid
        values = phase.uniforms
        assert values["u_gain"] == 0.125 and values["u_count"] == 2
        assert values["u_transform"][2, 3] == 4.5
        assert values["u_uv"] == (3.0, 4.0)
        assert values["u_direction"].y == 0.5 and values["u_vector"].w == 3
        assert isinstance(values["u_tint"], SrgbColor)
        assert isinstance(values["u_radiance"], LinearColor)
    del phase
    reader = held.get_phase(1)
    _publish_material(material, held.version, "Unknown", "", "Missing", "", 0, [], {}, {}, {})
    assert material.phase_count == 0 and material.shader_name == "Missing"
    del material, held
    assert reader.shader.is_valid and reader.textures["u_custom"].is_valid
    del reader
    assert not TcShader.from_uuid(shader_uuid).is_valid
    assert not TcTexture.from_uuid(texture_uuid).is_valid


def test_failed_import_releases_dependencies_and_preserves_every_live_field() -> None:
    material = TcMaterial.create("Current", "")
    live = _add_phase(material)
    live.set_param("u_original", 5)
    before = material.read()
    shader, texture = _import_dependencies()
    shader_uuid, texture_uuid = shader.uuid, texture.uuid
    source = {"kind": "render_target", "target": "Panel", "channel": "color"}
    with pytest.raises(RuntimeError, match="u_undeclared"):
        _publish_material(
            material, before.version, "Failed", "bad.material", "New", "", 0,
            [(shader, "transparent", [("transparent", 1, TcRenderState.transparent())])],
            {"u_pending": 1.5}, {"u_panel": texture}, {"u_panel": source, "u_undeclared": source},
            texture_slots={"u_panel": "linear"},
        )
    del shader, texture
    assert not TcShader.from_uuid(shader_uuid).is_valid
    assert not TcTexture.from_uuid(texture_uuid).is_valid
    assert material.read().version_key == before.version_key
    assert material.name == "Current"
    assert live.phase_mark == "opaque"
    assert live.uniforms == {"u_original": 5}
    assert material.textures == material.texture_sources == {}


def test_import_rejects_pinned_textures_and_stale_shader_records() -> None:
    material = TcMaterial.create("Live", "")
    before = material.read()
    shader, texture = _import_dependencies()
    phases = [(shader.pinned(), "opaque", [("opaque", 0, TcRenderState.opaque())])]
    with pytest.raises(ValueError, match="pinned"):
        _publish_material(
            material, before.version, "Invalid", "", "", "", 0, phases, {}, {"u_panel": texture.pinned()}, {}
        )
    del shader
    assert phases[0][0].is_valid
    with pytest.raises(RuntimeError, match="phase"):
        _publish_material(material, before.version, "Invalid", "", "", "", 0, phases, {}, {}, {})
    assert material.read().version_key == before.version_key


def test_texture_and_parameters_publish_together_and_retain_previous_bindings() -> None:
    material = TcMaterial.create("Texture update", "")
    phase = _add_phase(material)
    phase.declare_texture("u_texture")
    original = TcTexture.white_1x1()
    assert material.set_texture("u_texture", original, render_target="Panel", channel="depth") == 1
    old = material.read()

    with pytest.raises(RuntimeError, match="missing"):
        material.set_params({"u_enabled": True}, textures={"missing": original})
    assert material.version == old.version
    assert "u_enabled" not in material.uniforms
    replacement = TcTexture.normal_1x1()
    updated, = material.set_params(
        {"u_enabled": True}, textures={"u_texture": replacement}, expected_version=old.version
    )
    assert material.version == old.version + 1
    assert updated.uniforms["u_enabled"] is True
    assert updated.textures["u_texture"].uuid == replacement.uuid
    assert material.texture_sources == {}
    assert old.textures["u_texture"].uuid == original.uuid
    assert old.texture_sources["u_texture"]["channel"] == "depth"


def test_same_texture_must_match_all_phases_inspector_and_symbolic_source() -> None:
    material = TcMaterial.create("Shared binding", "")
    first = _add_phase(material)
    second = material.add_phase(first.shader, "transparent")
    first.declare_texture("u_texture")
    tex = TcTexture.white_1x1()
    other = TcTexture.normal_1x1()
    assert material.set_texture("u_texture", tex, render_target="Panel") == 2
    original = material.read()
    material.set_params({}, textures={"u_texture": tex})
    assert material.version == original.version + 1
    assert original.texture_sources["u_texture"]["target"] == "Panel"
    assert material.texture_sources == {}
    assert second.set_texture("u_texture", other)
    divergent = material.read()
    assert material.set_texture("u_texture", tex) == 2
    assert material.version == divergent.version + 1
    assert divergent.get_phase(1).textures["u_texture"].uuid == other.uuid
    assert second.textures["u_texture"].uuid == tex.uuid
    version = material.version
    result = material.set_params({"u_float": 0.5}, textures={"u_texture": tex})
    assert material.version == version + 1
    assert len(result) == 2 and result[1].uniforms["u_float"] == 0.5
    with pytest.raises(RuntimeError, match="changed"):
        material.set_params({}, textures={"u_texture": tex}, expected_version=version)
    first.state = TcRenderState.transparent()
    assert first.state.blend
    assert material.version == version + 2
    assert material._unpublish()
    assert not material.set_texture("u_texture", tex)
    with pytest.raises(RuntimeError):
        first.state = first.state
    with pytest.raises(RuntimeError):
        second.set_texture("u_texture", tex)


def test_competing_imports_publish_exactly_one_complete_material() -> None:
    material = TcMaterial.create("Original", "")
    shader = _add_phase(material).shader
    expected = material.version
    ready = Barrier(3, timeout=10)

    def publish(epoch):
        phases = [(shader, mark, [(mark, 0, TcRenderState.opaque())]) for mark in ("opaque", "transparent")]
        ready.wait()
        ready.wait()
        try:
            _publish_material(material, expected, f"Import {epoch}", "", "", "", 0, phases, {"u_epoch": epoch}, {}, {})
        except RuntimeError as error:
            assert "publish" in str(error)
            return None
        return epoch

    with ThreadPoolExecutor(max_workers=2) as pool:
        writers = [pool.submit(publish, epoch) for epoch in (1, 2)]
        ready.wait()
        before = material.read()
        ready.wait()
        winner, = [value for writer in writers if (value := writer.result()) is not None]
    assert before.name == "Original"
    assert before.phase_count == 1
    assert before.uniforms == {}
    result = material.read()
    assert result.version == expected + 1
    assert result.name == f"Import {winner}"
    assert [phase.uniforms["u_epoch"] for phase in result.phases] == [winner, winner]
