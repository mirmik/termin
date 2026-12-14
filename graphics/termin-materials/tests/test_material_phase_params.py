from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
from uuid import uuid4

import numpy as np
import pytest

from termin.geombase import LinearColor, Mat44, Mat44f, SrgbColor, Vec4
from termin.materials import TcMaterial
from termin.graphics import ShaderLanguage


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


def test_stale_draft_cannot_publish_or_overwrite_a_live_slot() -> None:
    from termin.materials import TcRenderState
    from termin.materials._materials_native import _MaterialDraft

    material = TcMaterial.create("Current", "")
    live = _add_phase(material)
    draft = _MaterialDraft(material, material.version, "Staged", "", "", "", 0)
    draft.add_phase(live.shader, "transparent", 1, TcRenderState.transparent(), [])
    draft.set_param("u_staged", 1.0)
    assert live.phase_mark == "opaque"
    assert "u_staged" not in live.uniforms
    material.set_params({"u_current": 2.0})
    published = material.read()
    with pytest.raises(RuntimeError, match="publish"):
        draft.commit()
    assert material.read().version_key == published.version_key
    assert material.name == "Current"
    assert live.uniforms == {"u_current": 2.0}


def test_texture_and_parameters_publish_together_and_retain_previous_bindings() -> None:
    from termin.graphics import TcTexture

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
    assert updated.uniforms["u_enabled"] == 1
    assert updated.textures["u_texture"].uuid == replacement.uuid
    assert material.texture_sources == {}
    assert old.textures["u_texture"].uuid == original.uuid
    assert old.texture_sources["u_texture"]["channel"] == "depth"


def test_competing_drafts_publish_exactly_one_complete_material() -> None:
    from termin.materials import TcRenderState
    from termin.materials._materials_native import _MaterialDraft

    material = TcMaterial.create("Original", "")
    shader = _add_phase(material).shader
    expected = material.version
    ready = Barrier(3, timeout=10)

    def publish(epoch):
        draft = _MaterialDraft(material, expected, f"Draft {epoch}", "", "", "", 0)
        for mark in ("opaque", "transparent"):
            draft.add_phase(shader, mark, 0, TcRenderState.opaque(), [])
            draft.set_param("u_epoch", epoch)
        ready.wait()
        ready.wait()
        try:
            draft.commit()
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
    assert result.name == f"Draft {winner}"
    assert [phase.uniforms["u_epoch"] for phase in result.phases] == [winner, winner]
