from math import pi
from pathlib import Path
from uuid import uuid4

import pytest
from termin.graphics import ShaderLanguage

from termin.bootstrap import bootstrap_player

bootstrap_player()

from termin.geombase import Mat44, Quat, SrgbColor, Vec3, Vec4
from termin.materials import TcMaterial
from termin.render_components import (
    Camera,
    CameraComponent,
    CameraController,
    CameraProjection,
    DepthOnlyPass,
    DepthPass,
    LightComponent,
    LineRenderer,
    MaterialPass,
    MeshRenderer,
    NormalPass,
    OrbitCameraController,
    SkinnedMeshRenderer,
    WorldTextAnchor,
    WorldTextComponent,
    WorldTextOrientation,
    get_texture_inputs_for_material,
)
from termin.render_framework import RenderContext
from termin.render import (
    RENDER_PHASE_DEPTH,
    RENDER_PHASE_ID,
    RENDER_PHASE_OPAQUE,
    RENDER_PHASE_SHADOW,
    RENDER_PHASE_TRANSPARENT,
    configure_project_render_phases,
    find_render_phase,
)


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


def _render_context() -> RenderContext:
    return RenderContext()


def _line_points() -> list[Vec3]:
    return [Vec3(0, 0, 0), Vec3(1, 0, 0)]


def _skeleton_bone(
    name: str,
    parent_index: int = -1,
    *,
    inverse_bind_matrix: Mat44 | None = None,
    translation: Vec3 | None = None,
) -> dict[str, object]:
    return {
        "name": name,
        "parent_index": parent_index,
        "inverse_bind_matrix": Mat44.identity() if inverse_bind_matrix is None else inverse_bind_matrix,
        "bind_translation": Vec3.zero() if translation is None else translation,
        "bind_rotation": Quat.identity(),
        "bind_scale": Vec3(1.0, 1.0, 1.0),
    }


def create_line_test_material(extra_phase_marks: tuple[str, ...] = ()) -> TcMaterial:
    material = TcMaterial.create("LineRendererShadowPhaseTest", "")
    assert material.is_valid
    assert (
        material.add_phase_from_sources(
            VERTEX,
            FRAGMENT,
            "",
            "LineRendererShadowPhaseTestShader",
            "opaque",
            0,
            language=ShaderLanguage.GLSL.value,
        )
        is not None
    )
    assert (
        material.add_phase_from_sources(
            VERTEX,
            FRAGMENT,
            "",
            "LineRendererShadowPhaseTestShadowShader",
            "shadow",
            0,
            language=ShaderLanguage.GLSL.value,
        )
        is not None
    )
    for phase_mark in extra_phase_marks:
        assert (
            material.add_phase_from_sources(
                VERTEX,
                FRAGMENT,
                "",
                f"LineRendererShadowPhaseTest{phase_mark.title()}Shader",
                phase_mark,
                0,
                language=ShaderLanguage.GLSL.value,
            )
            is not None
        )
    return material


def create_unique_test_material(label: str) -> TcMaterial:
    material = TcMaterial.create(f"{label}-{uuid4()}", str(uuid4()))
    assert material.is_valid
    return material


def test_render_components_exports_camera_controller_and_material_pass_helpers():
    camera = Camera.perspective_deg(60.0, 16.0 / 9.0)

    assert camera.projection_type == CameraProjection.Perspective
    assert CameraController.__name__ == "CameraController"
    assert SkinnedMeshRenderer.__name__ == "SkinnedMeshRenderer"
    assert MaterialPass.inspect_fields["material"].kind == "tc_material"
    assert MaterialPass.get_texture_inputs_for_material is not None
    assert get_texture_inputs_for_material("(None)") == []


def test_orbit_camera_controller_exposes_target_as_vec3():
    controller = OrbitCameraController()

    assert isinstance(controller.target, Vec3)
    assert controller.orbit_mouse_button == 2
    assert controller.pan_mouse_button == 1

    controller.center_on(Vec3(1.0, 2.0, 3.0))
    assert controller.target == Vec3(1.0, 2.0, 3.0)

    controller._target = Vec3(4.0, 5.0, 6.0)
    assert controller._target == Vec3(4.0, 5.0, 6.0)


def test_orbit_camera_controller_keeps_scalar_python_fly_move_boundary():
    from termin.scene import TcScene

    scene = TcScene.create("orbit-camera-fly-move")
    try:
        entity = scene.create_entity("camera")
        entity.add_component(CameraComponent())
        controller = OrbitCameraController()
        entity.add_component(controller)

        controller.fly_move(1.0, 2.0, 3.0)

        assert tuple(entity.transform.global_position) == pytest.approx((1.0, 2.0, 3.0))
    finally:
        scene.destroy()


@pytest.mark.parametrize("horizon_lock", [True, False])
def test_orbit_camera_controller_horizon_lock_survives_scene_roundtrip(horizon_lock):
    from termin.scene import Entity, TcScene

    source_scene = TcScene.create("orbit-camera-horizon-lock-source")
    restored_scene = TcScene.create("orbit-camera-horizon-lock-restored")
    try:
        entity = source_scene.create_entity("camera")
        entity.add_component(CameraComponent())
        controller = OrbitCameraController()
        controller.horizon_lock = horizon_lock
        entity.add_component(controller)

        hierarchy = entity.serialize_hierarchy()
        component_data = next(
            item["data"] for item in hierarchy["components"] if item["type"] == "OrbitCameraController"
        )
        assert component_data["horizon_lock"] is horizon_lock

        restored_entity = Entity.deserialize_hierarchy(
            hierarchy,
            restored_scene,
            None,
        )
        restored = restored_entity.get_component(OrbitCameraController)
        assert restored is not None
        assert restored.horizon_lock is horizon_lock
    finally:
        source_scene.destroy()
        restored_scene.destroy()


def test_skinned_mesh_renderer_computes_bones_in_renderer_space():
    from termin.scene import TcScene
    from termin.geombase import Vec3
    from termin.skeleton import TcSkeleton
    from termin.skeleton_components import SkeletonController

    skeleton = TcSkeleton.create("Renderer Space Skeleton", f"renderer-space-skeleton-{uuid4()}")
    skeleton.set_bones(
        [
            {
                "name": "root",
                "parent_index": -1,
                "inverse_bind_matrix": Mat44.from_column_major(
                    [
                        1.0,
                        0.0,
                        0.0,
                        0.0,
                        0.0,
                        1.0,
                        0.0,
                        0.0,
                        0.0,
                        0.0,
                        1.0,
                        0.0,
                        -1.0,
                        0.0,
                        0.0,
                        1.0,
                    ]
                ),
                "bind_translation": Vec3.zero(),
                "bind_rotation": Quat.identity(),
                "bind_scale": Vec3(1.0, 1.0, 1.0),
            }
        ]
    )

    scene = TcScene.create("skinned-renderer-space")
    try:
        armature = scene.create_entity("Armature")
        armature.transform.set_local_position(Vec3(10.0, 0.0, 0.0))

        bone_entity = scene.create_entity("root")
        bone_entity.transform.set_local_position(Vec3(5.0, 0.0, 0.0))
        bone_entity.set_parent(armature)

        mesh_entity = scene.create_entity("Body")
        mesh_entity.transform.set_local_position(Vec3(2.0, 0.0, 0.0))
        mesh_entity.set_parent(armature)

        controller = SkeletonController(skeleton, [bone_entity])
        armature.add_component(controller)
        renderer = SkinnedMeshRenderer(None, controller, True)
        mesh_entity.add_component(renderer)

        renderer.update_bone_matrices()

        matrix = renderer.get_bone_matrices_flat().reshape(-1)
        assert renderer._bone_count == 1
        # bone(5) relative to mesh(2), then inverse-bind translation(-1).
        # Translation at flat index 12 pins the column-major tc_bone ABI.
        assert matrix[12] == pytest.approx(2.0)
        assert matrix[13] == pytest.approx(0.0)
        assert matrix[14] == pytest.approx(0.0)

        pose = controller.skeleton_instance
        assert pose.get_bone_world_matrix(0)[0, 3] == pytest.approx(15.0)
        first = pose.get_bone_matrices()
        assert first[0, 0, 3] == pytest.approx(2.0)
        assert pose.get_bone_world_matrix(0)[0, 3] == pytest.approx(15.0)

        other = scene.create_entity("Other")
        other.transform.set_local_position(Vec3(3.0, 0.0, 0.0))
        other.set_parent(armature)
        second = SkinnedMeshRenderer(None, controller, True)
        other.add_component(second)
        second.update_bone_matrices()
        assert pose.get_bone_matrices()[0, 0, 3] == pytest.approx(1.0)
        assert pose.get_bone_world_matrix(0)[0, 3] == pytest.approx(15.0)
        assert second.get_bone_matrices_flat().reshape(-1)[12] == pytest.approx(1.0)
        assert renderer.get_bone_matrices_flat().reshape(-1)[12] == pytest.approx(2.0)
        assert first[0, 0, 3] == pytest.approx(2.0)

        pose.update()
        assert pose.get_bone_world_matrix(0)[0, 3] == pytest.approx(0.0)
        renderer.update_bone_matrices()
        assert pose.get_bone_matrices()[0, 0, 3] == pytest.approx(2.0)
    finally:
        scene.destroy()


def test_skinned_mesh_renderer_resolves_skeleton_controller_from_ancestor():
    from termin.scene import TcScene
    from termin.geombase import Vec3
    from termin.skeleton import TcSkeleton
    from termin.skeleton_components import SkeletonController

    skeleton = TcSkeleton.create("Ancestor Skeleton", f"ancestor-skeleton-{uuid4()}")
    skeleton.set_bones(
        [
            {
                "name": "root",
                "parent_index": -1,
                "inverse_bind_matrix": Mat44.identity(),
                "bind_translation": Vec3.zero(),
                "bind_rotation": Quat.identity(),
                "bind_scale": Vec3(1.0, 1.0, 1.0),
            }
        ]
    )

    scene = TcScene.create("skinned-renderer-ancestor-controller")
    try:
        model = scene.create_entity("Model")
        armature = scene.create_entity("Armature")
        armature.set_parent(model)

        bone_entity = scene.create_entity("root")
        bone_entity.transform.set_local_position(Vec3(5.0, 0.0, 0.0))
        bone_entity.set_parent(armature)

        mesh_entity = scene.create_entity("Body")
        mesh_entity.transform.set_local_position(Vec3(2.0, 0.0, 0.0))
        mesh_entity.set_parent(armature)

        controller = SkeletonController(skeleton, [bone_entity])
        model.add_component(controller)
        renderer = SkinnedMeshRenderer()
        mesh_entity.add_component(renderer)

        renderer.update_bone_matrices()

        matrix = renderer.get_bone_matrices_flat().reshape(-1)
        assert renderer.skeleton_controller is controller
        assert renderer._bone_count == 1
        assert matrix[12] == pytest.approx(3.0)
    finally:
        scene.destroy()


def test_skinned_mesh_renderer_reconciles_live_skeleton_mapping_changes():
    from termin.scene import TcScene
    from termin.skeleton import TcSkeleton
    from termin.skeleton_components import SkeletonController

    skeleton = TcSkeleton.create("Live Skeleton", f"live-skeleton-{uuid4()}")
    skeleton.set_bones([_skeleton_bone("root")])

    scene = TcScene.create("skinned-renderer-live-skeleton")
    try:
        armature = scene.create_entity("Armature")
        root_bone = scene.create_entity("root")
        root_bone.transform.set_local_position(Vec3(5.0, 0.0, 0.0))
        root_bone.set_parent(armature)

        mesh_entity = scene.create_entity("Body")
        mesh_entity.transform.set_local_position(Vec3(2.0, 0.0, 0.0))
        mesh_entity.set_parent(armature)

        controller = SkeletonController(skeleton, [root_bone])
        armature.add_component(controller)
        renderer = SkinnedMeshRenderer(None, controller, True)
        mesh_entity.add_component(renderer)

        retained_instance = controller.skeleton_instance
        renderer.update_bone_matrices()
        assert renderer._bone_count == 1
        assert renderer.get_bone_matrices_flat().reshape(-1)[12] == pytest.approx(3.0)

        inverse_bind = Mat44.identity()
        inverse_bind[3, 0] = -1.0
        skeleton.set_bones([_skeleton_bone("root", inverse_bind_matrix=inverse_bind)])

        renderer.update_bone_matrices()
        assert renderer._bone_count == 1
        assert renderer.get_bone_matrices_flat().reshape(-1)[12] == pytest.approx(2.0)
        assert retained_instance.skeleton.uuid == skeleton.uuid
        assert retained_instance.get_bone_matrices()[0, 0, 3] == pytest.approx(2.0)

        # Positional entity mappings cannot be reused when bone identity changes,
        # even if the count is unchanged.
        skeleton.set_bones([_skeleton_bone("renamed", inverse_bind_matrix=inverse_bind)])
        renderer.update_bone_matrices()
        assert renderer._bone_count == 0

        controller.bone_entities = [root_bone]
        renderer.update_bone_matrices()
        assert renderer._bone_count == 1

        child_bone = scene.create_entity("child")
        child_bone.transform.set_local_position(Vec3(0.0, 3.0, 0.0))
        child_bone.set_parent(root_bone)
        skeleton.set_bones(
            [
                _skeleton_bone("renamed", inverse_bind_matrix=inverse_bind),
                _skeleton_bone("child", 0),
            ]
        )

        renderer.update_bone_matrices()
        assert renderer._bone_count == 0

        controller.bone_entities = [root_bone, child_bone]
        renderer.update_bone_matrices()
        assert renderer._bone_count == 2
        assert retained_instance.bone_count() == 2
    finally:
        scene.destroy()


def test_skeleton_controller_rebinds_retained_instance_in_place():
    from termin.skeleton import TcSkeleton
    from termin.skeleton_components import SkeletonController

    first = TcSkeleton.create("First Skeleton", f"first-skeleton-{uuid4()}")
    first.set_bones([])
    second = TcSkeleton.create("Second Skeleton", f"second-skeleton-{uuid4()}")
    second.set_bones([])
    controller = SkeletonController(first, [])
    retained_instance = controller.skeleton_instance

    controller.skeleton = second

    assert retained_instance.skeleton is not None
    assert retained_instance.skeleton.uuid == second.uuid
    assert controller.skeleton_instance is retained_instance

    controller.skeleton = None
    assert retained_instance.skeleton is None
    assert retained_instance.bone_count() == 0


def test_depth_and_normal_passes_expose_explicit_phase_mark():
    from termin.inspect import InspectRegistry

    depth = DepthPass()
    depth_only = DepthOnlyPass()
    normal = NormalPass()

    assert depth.phase_mark == "depth"
    assert depth_only.phase_mark == "depth"
    assert normal.phase_mark == "normal"

    depth.phase_mark = "custom_depth"
    depth_only.phase_mark = "custom_depth_only"
    normal.phase_mark = "custom_normals"

    assert depth.phase_mark == "custom_depth"
    assert depth_only.phase_mark == "custom_depth_only"
    assert normal.phase_mark == "custom_normals"

    registry = InspectRegistry.instance()
    for type_name in ("DepthPass", "DepthOnlyPass", "NormalPass"):
        fields = {field.path: field for field in registry.all_fields(type_name)}
        assert fields["phase_mark"].label == "Phase Mark"
        assert fields["phase_mark"].kind == "string"


def test_depth_and_normal_passes_deserialize_phase_mark():
    default_depth = DepthPass._deserialize_instance({"pass_name": "Depth", "data": {}}, None)
    default_depth_only = DepthOnlyPass._deserialize_instance(
        {"pass_name": "DepthOnly", "data": {}},
        None,
    )
    default_normal = NormalPass._deserialize_instance({"pass_name": "Normal", "data": {}}, None)

    assert default_depth.phase_mark == "depth"
    assert default_depth_only.phase_mark == "depth"
    assert default_normal.phase_mark == "normal"

    depth = DepthPass._deserialize_instance(
        {"pass_name": "Depth", "data": {"phase_mark": "custom_depth"}},
        None,
    )
    depth_only = DepthOnlyPass._deserialize_instance(
        {"pass_name": "DepthOnly", "data": {"phase_mark": "custom_depth_only"}},
        None,
    )
    normal = NormalPass._deserialize_instance(
        {"pass_name": "Normal", "data": {"phase_mark": "custom_normals"}},
        None,
    )

    assert depth.phase_mark == "custom_depth"
    assert depth_only.phase_mark == "custom_depth_only"
    assert normal.phase_mark == "custom_normals"


def test_depth_and_normal_passes_deserialize_legacy_material_phase_mark():
    depth = DepthPass._deserialize_instance(
        {"pass_name": "Depth", "data": {"material_phase_mark": "custom_depth"}},
        None,
    )
    depth_only = DepthOnlyPass._deserialize_instance(
        {"pass_name": "DepthOnly", "data": {"material_phase_mark": "custom_depth_only"}},
        None,
    )
    normal = NormalPass._deserialize_instance(
        {"pass_name": "Normal", "data": {"material_phase_mark": "custom_normals"}},
        None,
    )

    assert depth.phase_mark == "custom_depth"
    assert depth_only.phase_mark == "custom_depth_only"
    assert normal.phase_mark == "custom_normals"


def test_line_renderer_defaults_to_canonical_world_tube():
    renderer = LineRenderer(points=_line_points())

    assert renderer.tube_sides == 6
    assert renderer.phase_mask == RENDER_PHASE_OPAQUE | RENDER_PHASE_DEPTH | RENDER_PHASE_ID


def test_pipeline_shader_usage_collection_uses_pass_phase_mark():
    from termin.graphics import ShaderVariantOp
    from termin.render_framework import RenderPipeline, collect_shader_usages_for_pipeline
    from termin.render_passes import ColorPass
    from termin.scene import TcScene

    scene = TcScene.create("pipeline-shader-usage-test")
    pipeline = RenderPipeline("pipeline-shader-usage-test")
    empty_phase_pipeline = RenderPipeline("pipeline-shader-usage-empty-phase-test")
    try:
        entity = scene.create_entity("line")
        entity.add_component(LineRenderer(points=_line_points()))

        pipeline.add_pass(ColorPass(phase_mark="opaque"))
        shaders = collect_shader_usages_for_pipeline(scene.scene_handle(), pipeline)
        shader_uuids = {shader.uuid for shader in shaders}

        assert "termin-engine-line-default" in shader_uuids
        assert len(shader_uuids) == len(shaders)
        variant_ops = {shader.variant_op for shader in shaders}
        assert ShaderVariantOp.LINE_TUBE in variant_ops

        empty_phase_pipeline.add_pass(ColorPass(phase_mark=""))
        assert len(collect_shader_usages_for_pipeline(scene.scene_handle(), empty_phase_pipeline)) == 0
    finally:
        empty_phase_pipeline.destroy()
        pipeline.destroy()
        scene.destroy()


def test_line_renderer_skips_shadow_material_phase_by_default():
    material = create_line_test_material()

    renderer = LineRenderer(points=_line_points(), material=material)

    assert renderer.phase_mask == RENDER_PHASE_OPAQUE | RENDER_PHASE_DEPTH | RENDER_PHASE_ID


def test_line_renderer_includes_builtin_id_phase():
    material = create_line_test_material(extra_phase_marks=("id",))

    renderer = LineRenderer(
        points=_line_points(),
        material=material,
    )

    assert renderer.phase_mask == RENDER_PHASE_OPAQUE | RENDER_PHASE_DEPTH | RENDER_PHASE_ID


def test_line_renderer_cast_shadow_enables_shadow_material_phase():
    material = create_line_test_material()

    renderer = LineRenderer(
        points=_line_points(),
        material=material,
        cast_shadow=True,
    )
    expected = RENDER_PHASE_OPAQUE | RENDER_PHASE_DEPTH | RENDER_PHASE_ID | RENDER_PHASE_SHADOW
    assert renderer.phase_mask == expected


def test_line_renderer_cast_shadow_uses_default_shadow_phase_when_material_lacks_one():
    renderer = LineRenderer(points=_line_points(), cast_shadow=True)

    assert renderer.phase_mask == (RENDER_PHASE_OPAQUE | RENDER_PHASE_DEPTH | RENDER_PHASE_ID | RENDER_PHASE_SHADOW)


def test_mesh_renderer_returned_phases_keep_their_owning_material():
    material = create_line_test_material()
    renderer = MeshRenderer(material=material)

    opaque = renderer.get_phases_for_mark("opaque")
    shadow = renderer.get_phases_for_mark("shadow")

    assert [phase.phase_mark for phase in opaque] == ["opaque"]
    assert [phase.phase_mark for phase in shadow] == ["shadow"]
    assert material.phases[0].phase_mark == "opaque"
    renderer.material = TcMaterial()
    del material
    assert opaque[0].phase_mark == "opaque"
    assert shadow[0].phase_mark == "shadow"


@pytest.mark.parametrize("renderer_type", [MeshRenderer, SkinnedMeshRenderer])
def test_mesh_renderer_cutaway_keeps_only_enabled_shadows(renderer_type):
    renderer = renderer_type(material=create_line_test_material(), visible_in_camera=False)
    assert renderer.bake_static is False
    assert renderer.lightmap_scale == 1
    assert renderer.phase_mask == RENDER_PHASE_SHADOW
    assert not renderer.get_phases_for_mark("opaque")
    assert len(renderer.get_phases_for_mark("shadow")) == 1
    renderer.cast_shadow = False
    assert renderer.phase_mask == 0
    assert not renderer.get_phases_for_mark("shadow")
    renderer.visible_in_camera = True
    assert renderer.phase_mask == RENDER_PHASE_OPAQUE


def test_mesh_renderer_lighting_fields_are_inspectable():
    from termin.inspect import InspectRegistry

    fields = {field.path: field for field in InspectRegistry.instance().all_fields("MeshRenderer")}
    assert fields["visible_in_camera"].kind == "bool"
    assert fields["bake_static"].kind == "bool"
    assert fields["lightmap_scale"].kind == "float"


def test_light_component_bake_defaults_and_direct_api():
    light = LightComponent()
    light.deserialize_data({"light_type": "point", "intensity": 2.0})
    assert light.bake_mode == "dynamic"
    assert light.range is None and light.to_light().range is None
    assert light.attenuation == (1, 0, 0)
    assert light.inner_angle == pytest.approx(pi / 12)
    assert light.outer_angle == pytest.approx(pi / 6)
    light.bake_mode = "baked"
    light.attenuation = (0, 0, 1)
    light.range = 2.0
    light.inner_angle = 0.1
    light.outer_angle = 0.5
    sample = light.to_light()
    assert sample.range == 2.0
    assert (sample.inner_angle, sample.outer_angle) == (0.1, 0.5)
    assert sample.sample(Vec3(0, 0, 1)).attenuation == pytest.approx(1.0)
    assert sample.sample(Vec3(0, 0, 1.8)).attenuation == pytest.approx(0.5 / 1.8**2)
    assert sample.sample(Vec3(0, 0, 2)).attenuation == 0.0
    assert sample.sample(Vec3(0, 0, 3)).attenuation == 0.0
    light.range = None
    assert light.to_light().range is None
    assert light.serialize_data()["range"] == 0
    with pytest.raises(ValueError, match="bake_mode"):
        light.bake_mode = "Baked"
    assert light.bake_mode == "baked"
    with pytest.raises(ValueError, match="attenuation"):
        light.attenuation = (0, -1, 2)
    with pytest.raises(ValueError, match="range"):
        light.range = float("nan")
    with pytest.raises(ValueError, match="outer_angle"):
        light.outer_angle = 90


@pytest.mark.parametrize("mode", ["dynamic", "mixed", "baked"])
def test_light_component_inspector_and_scene_roundtrip(mode):
    from termin.inspect import InspectRegistry
    from termin.scene import Entity, TcScene

    fields = {field.path: field for field in InspectRegistry.instance().all_fields("LightComponent")}
    assert fields["bake_mode"].kind == "string"
    assert [choice.value for choice in fields["bake_mode"].choices] == ["dynamic", "mixed", "baked"]
    assert fields["attenuation"].kind == "vec3"
    source = TcScene.create("light-source")
    destination = TcScene.create("light-destination")
    try:
        entity = source.create_entity("lamp")
        ref = entity.add_component_by_name("LightComponent")
        for field, value in {
            "light_type": "spot", "bake_mode": mode, "range": 12,
            "inner_angle": 0.2, "outer_angle": 0.6, "attenuation": [1, 0.3, 0.04],
            "shadows_bias": 0.012, "shadows_normal_bias": 0.035,
        }.items():
            ref.set_field_checked(field, value)
        for invalid in ("", "static", "Baked", 2, None):
            with pytest.raises(ValueError, match="bake_mode"):
                ref.set_field_checked("bake_mode", invalid)
        assert ref.require_field("bake_mode") == mode
        with pytest.raises(ValueError, match="attenuation"):
            ref.set_field_checked("attenuation", [1, 0])
        hierarchy = entity.serialize_hierarchy()
        data = next(item["data"] for item in hierarchy["components"] if item["type"] == "LightComponent")
        assert data["bake_mode"] == mode
        assert data["attenuation"] == pytest.approx((1, 0.3, 0.04))
        assert data["shadows_bias"] == pytest.approx(0.012)
        assert data["shadows_normal_bias"] == pytest.approx(0.035)
        restored = Entity.deserialize_hierarchy(hierarchy, destination, None).get_component(LightComponent)
        assert restored.bake_mode == mode and restored.light_type == "spot"
        assert restored.attenuation == pytest.approx((1, 0.3, 0.04))
        light = restored.to_light()
        assert light.range == 12
        assert light.inner_angle == pytest.approx(0.2)
        assert light.outer_angle == pytest.approx(0.6)
        assert light.attenuation.linear == pytest.approx(0.3)
        assert light.attenuation.quadratic == pytest.approx(0.04)
        assert light.shadows.bias == pytest.approx(0.012)
        assert light.shadows.normal_bias == pytest.approx(0.035)
    finally:
        source.destroy()
        destination.destroy()


def test_python_draw_call_and_render_item_own_their_phase():
    from termin.mesh import TcMesh
    from termin.render import PhaseDrawCall, RenderItem

    material = create_line_test_material()
    uuid = material.uuid
    draw = PhaseDrawCall()
    draw.phase = material.get_phase(0)
    item = RenderItem.mesh(TcMesh(), draw.phase)
    del material

    assert TcMaterial.from_uuid(uuid).is_valid
    assert draw.phase.phase_mark == "opaque"
    draw.phase = None
    assert draw.phase is None
    assert TcMaterial.from_uuid(uuid).is_valid
    del item
    assert not TcMaterial.from_uuid(uuid).is_valid


def test_python_render_item_pins_the_collected_phase_after_reload():
    from termin.mesh import TcMesh
    from termin.render import PhaseDrawCall, RenderItem

    material = create_line_test_material()
    uuid = material.uuid
    live = material.get_phase(1)
    live.set_param("u_frame", 1.0)
    item = RenderItem.mesh(TcMesh(), live)
    frame_phase = item.phase
    assert frame_phase == material.read().get_phase(1)
    live.set_param("u_frame", 2.0)
    assert item.phase.uniforms["u_frame"] == 2.0
    material.set_params({"u_frame": 4.0})
    assert live.uniforms["u_frame"] == 4.0
    material.clear_phases()
    assert item.phase.uniforms["u_frame"] == 2.0
    with pytest.raises(RuntimeError, match="read-only"):
        frame_phase.set_param("u_frame", 3.0)
    with pytest.raises(RuntimeError, match="live material phase"):
        PhaseDrawCall().phase = frame_phase

    del item, material, live
    assert not TcMaterial.from_uuid(uuid).is_valid
    detached = RenderItem.mesh(TcMesh(), frame_phase)
    assert detached.phase.phase_mark == "shadow"
    assert detached.phase.uniforms["u_frame"] == 2.0


def test_mesh_renderer_missing_slot_uses_effective_material_even_with_explicit_slot_zero():
    base = create_unique_test_material("MeshRendererBase")
    first = create_unique_test_material("MeshRendererFirst")
    renderer = MeshRenderer(material=base)
    renderer.set_material_slot(0, first)

    assert renderer.get_material_for_slot(0).uuid == first.uuid
    assert renderer.get_material_for_slot(1).uuid == base.uuid

    renderer.override_material = True
    local = renderer.get_material()
    assert local.is_valid and local.uuid != base.uuid
    assert renderer.get_material_for_slot(0).uuid == first.uuid
    assert renderer.get_material_for_slot(1).uuid == local.uuid


def test_mesh_renderer_material_slots_serialize_data_roundtrip():
    legacy_material = create_unique_test_material("MeshRendererSlotLegacy")
    slot0_material = create_unique_test_material("MeshRendererSlot0")
    slot2_material = create_unique_test_material("MeshRendererSlot2")

    renderer = MeshRenderer(material=legacy_material)
    renderer.set_material_slot(0, slot0_material)
    renderer.set_material_slot(2, slot2_material)

    data = renderer.serialize_data()

    assert data["material"]["uuid"] == legacy_material.uuid
    assert [slot["type"] for slot in data["materials"]] == ["uuid", "none", "uuid"]
    assert data["materials"][0]["uuid"] == slot0_material.uuid
    assert data["materials"][2]["uuid"] == slot2_material.uuid

    restored = MeshRenderer()
    restored.deserialize_data(data)

    assert restored.material.uuid == legacy_material.uuid
    assert restored.material_slot_count == 3
    assert restored.materials[0].uuid == slot0_material.uuid
    assert restored.materials[1].is_valid is False
    assert restored.materials[2].uuid == slot2_material.uuid


def test_mesh_renderer_replacing_material_slot_discards_pending_and_resolved_instances():
    source = create_line_test_material()
    renderer = MeshRenderer()
    local = renderer.create_material_slot_instance(1, source, "local")
    local.set_params({}, cull=False)
    renderer.set_material_slot(2, source)
    data = renderer.serialize_data()
    ref = data["materials"][2]
    assert ref["uuid"] == source.uuid and "instance" not in ref
    for resolve in (False, True):
        restored = MeshRenderer()
        restored.deserialize_data(data)
        if resolve:
            copy = restored.get_material_for_slot(1)
            assert copy.uuid not in (source.uuid, local.uuid)
            assert all(not phase.state.cull for phase in copy.read_phases())
        restored.set_material_slot(1, source)
        assert restored.get_material_for_slot(1).uuid == source.uuid
        assert restored.serialize_data()["materials"] == [{"type": "none"}, ref, ref]


def test_mesh_renderer_material_slots_survive_entity_hierarchy_roundtrip():
    from termin.scene import Entity, TcScene

    legacy_material = create_unique_test_material("MeshRendererHierarchyLegacy")
    slot0_material = create_unique_test_material("MeshRendererHierarchySlot0")
    slot2_material = create_unique_test_material("MeshRendererHierarchySlot2")

    source_scene = TcScene.create("mesh-renderer-material-slots-source")
    restored_scene = TcScene.create("mesh-renderer-material-slots-restored")
    try:
        entity = source_scene.create_entity("mesh")
        renderer = entity.add_component_by_name("MeshRenderer").to_python()
        renderer.set_material(legacy_material)
        renderer.set_material_slot(0, slot0_material)
        renderer.set_material_slot(2, slot2_material)

        restored_entity = Entity.deserialize_hierarchy(
            entity.serialize_hierarchy(),
            restored_scene,
            None,
        )
        restored = restored_entity.get_component(MeshRenderer)

        assert restored.material.uuid == legacy_material.uuid
        assert restored.material_slot_count == 3
        assert restored.materials[0].uuid == slot0_material.uuid
        assert restored.materials[1].is_valid is False
        assert restored.materials[2].uuid == slot2_material.uuid
    finally:
        source_scene.destroy()
        restored_scene.destroy()


def test_mesh_renderer_preconfigured_component_survives_entity_add_component():
    from termin.scene import Entity, TcScene

    legacy_material = create_unique_test_material("MeshRendererPreconfiguredLegacy")
    slot0_material = create_unique_test_material("MeshRendererPreconfiguredSlot0")
    slot2_material = create_unique_test_material("MeshRendererPreconfiguredSlot2")

    source_scene = TcScene.create("mesh-renderer-preconfigured-source")
    restored_scene = TcScene.create("mesh-renderer-preconfigured-restored")
    try:
        entity = source_scene.create_entity("mesh")
        renderer = MeshRenderer(material=legacy_material, cast_shadow=False, visible_in_camera=False, bake_static=True,
                                lightmap_scale=2.5)
        assert renderer.static_batching is False
        renderer.static_batching = True
        renderer.set_material_slot(0, slot0_material)
        renderer.set_material_slot(2, slot2_material)

        entity.add_component(renderer)
        hierarchy = entity.serialize_hierarchy()
        component_data = next(item["data"] for item in hierarchy["components"] if item["type"] == "MeshRenderer")

        assert component_data["material"]["uuid"] == legacy_material.uuid
        assert component_data["cast_shadow"] is False
        assert component_data["visible_in_camera"] is False
        assert component_data["bake_static"] is True
        assert component_data["lightmap_scale"] == 2.5
        assert component_data["static_batching"] is True
        assert [slot["type"] for slot in component_data["materials"]] == ["uuid", "none", "uuid"]
        assert component_data["materials"][0]["uuid"] == slot0_material.uuid
        assert component_data["materials"][2]["uuid"] == slot2_material.uuid

        restored_entity = Entity.deserialize_hierarchy(
            hierarchy,
            restored_scene,
            None,
        )
        restored = restored_entity.get_component(MeshRenderer)

        assert restored.material.uuid == legacy_material.uuid
        assert restored.cast_shadow is False
        assert restored.visible_in_camera is False
        assert restored.bake_static is True
        assert restored.lightmap_scale == 2.5
        assert restored.static_batching is True
        assert restored.material_slot_count == 3
        assert restored.materials[0].uuid == slot0_material.uuid
        assert restored.materials[1].is_valid is False
        assert restored.materials[2].uuid == slot2_material.uuid
    finally:
        source_scene.destroy()
        restored_scene.destroy()


def test_mesh_renderer_legacy_single_material_data_clears_material_slots():
    legacy_material = create_unique_test_material("MeshRendererLegacySingleMaterial")
    stale_slot_material = create_unique_test_material("MeshRendererStaleSlot")

    renderer = MeshRenderer()
    renderer.set_material_slot(0, stale_slot_material)
    renderer.deserialize_data(
        {
            "material": {
                "uuid": legacy_material.uuid,
                "name": legacy_material.name,
                "type": "uuid",
            },
            "cast_shadow": True,
        }
    )

    assert renderer.material.uuid == legacy_material.uuid
    assert renderer.material_slot_count == 0
    assert renderer.visible_in_camera is True
    assert renderer.bake_static is False
    assert renderer.get_material_for_slot(0).uuid == legacy_material.uuid


def test_line_renderer_skips_shadow_when_cast_shadow_is_disabled():
    material = create_line_test_material()

    renderer = LineRenderer(
        points=_line_points(),
        material=material,
    )

    assert renderer.phase_mask == RENDER_PHASE_OPAQUE | RENDER_PHASE_DEPTH | RENDER_PHASE_ID


def test_line_renderer_exposes_world_tube_quality():
    renderer = LineRenderer(
        points=_line_points(),
        tube_sides=6,
    )

    assert renderer.tube_sides == 6


def test_line_renderer_rejects_removed_legacy_raw_lines_constructor_position():
    with pytest.raises(TypeError, match="material"):
        LineRenderer(_line_points(), 0.25, True)


def test_line_renderer_points_are_inspectable():
    from termin.inspect import InspectRegistry
    from termin.scene import Entity

    registry = InspectRegistry.instance()
    fields = {field.path: field for field in registry.all_fields("LineRenderer")}

    assert fields["points"].label == "Positions"
    assert fields["points"].kind == "list[vec3]"
    assert fields["cast_shadow"].label == "Cast Shadow"
    assert fields["cast_shadow"].kind == "bool"
    assert fields["tube_sides"].label == "Tube Sides"
    assert fields["tube_sides"].kind == "int"
    assert "render_mode" not in fields
    assert "raw_lines" not in fields
    assert "up_hint" not in fields

    entity = Entity(name="line")
    component = entity.add_component_by_name("LineRenderer")
    component.set_field("points", [[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]])

    assert component.get_field("points") == [[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]]
    points = component.to_python().points
    assert [(p.x, p.y, p.z) for p in points] == [(1.0, 2.0, 3.0), (4.0, 5.0, 6.0)]


def test_world_text_component_defaults_to_transparent_direct_draw():
    authored = SrgbColor(0.5, 0.25, 0.75, 0.6)
    text = WorldTextComponent("e4", size=0.5, color=authored)

    assert text.text == "e4"
    assert text.size == 0.5
    assert text.anchor == WorldTextAnchor.Center
    assert text.anchor_name == "center"
    assert text.orientation == WorldTextOrientation.Billboard
    assert text.orientation_name == "billboard"
    assert (text.plane_normal.x, text.plane_normal.y, text.plane_normal.z) == (0.0, 0.0, 1.0)
    assert (text.text_up.x, text.text_up.y, text.text_up.z) == (0.0, 1.0, 0.0)
    assert text.depth_test is True
    assert text.depth_write is False
    assert text.blend is True
    assert text.phase_mask == RENDER_PHASE_TRANSPARENT | RENDER_PHASE_ID
    assert isinstance(text.color, SrgbColor)
    assert tuple(text.color) == pytest.approx((0.5, 0.25, 0.75, 0.6))

    with pytest.raises(TypeError):
        text.color = Vec4(0.5, 0.25, 0.75, 0.6)


def test_world_text_component_hides_empty_text_from_draw_contract():
    text = WorldTextComponent()

    assert text.phase_mask == 0

    names = [""] * 48
    names[0] = "overlay"
    configure_project_render_phases(names)
    try:
        text.text = "A"
        text.phase_mark = "overlay"
        assert text.phase_mask == find_render_phase("overlay") | RENDER_PHASE_ID
    finally:
        configure_project_render_phases([""] * 48)


def test_long_phase_names_never_route_world_text_to_a_shared_prefix():
    mark = "pier." + "a" * 26
    configure_project_render_phases([mark] + [""] * 47)
    try:
        text = WorldTextComponent(text="Pier", phase_mark=mark)
        assert text.phase_mark == mark
        assert text.phase_mask == (1 << 16) | RENDER_PHASE_ID
        for invalid in (mark + "b", mark + "c", "opaque\x00extra"):
            with pytest.raises(ValueError, match="31"):
                configure_project_render_phases(["replacement"] + [""] * 46 + [invalid])
            assert find_render_phase("replacement") == 0
            assert find_render_phase(mark) == 1 << 16
            with pytest.raises(ValueError, match="31"):
                WorldTextComponent(text="Pier", phase_mark=invalid)
            with pytest.raises(ValueError, match="31"):
                text.phase_mark = invalid
            assert text.phase_mark == mark
            assert text.phase_mask == (1 << 16) | RENDER_PHASE_ID
        with pytest.raises(ValueError):
            configure_project_render_phases(["duplicate"] * 48)
        assert find_render_phase(mark) == 1 << 16
        text.phase_mark = ""
        assert text.phase_mark == "transparent"
    finally:
        configure_project_render_phases([""] * 48)


def test_world_text_component_is_inspectable():
    from termin.inspect import InspectRegistry
    from termin.scene import Entity

    registry = InspectRegistry.instance()
    fields = {field.path: field for field in registry.all_fields("WorldTextComponent")}

    assert fields["text"].label == "Text"
    assert fields["text"].kind == "string"
    assert fields["local_offset"].label == "Local Offset"
    assert fields["local_offset"].kind == "vec3"
    assert fields["color"].label == "Color"
    assert fields["color"].kind == "color"
    assert fields["anchor"].label == "Anchor"
    assert fields["anchor"].kind == "enum"
    assert [(choice.value, choice.label) for choice in fields["anchor"].choices] == [
        ("0", "Left"),
        ("1", "Center"),
        ("2", "Right"),
    ]
    assert fields["orientation"].label == "Orientation"
    assert fields["orientation"].kind == "enum"
    assert [(choice.value, choice.label) for choice in fields["orientation"].choices] == [
        ("0", "Billboard"),
        ("1", "Fixed"),
    ]
    assert fields["plane_normal"].label == "Plane Normal"
    assert fields["plane_normal"].kind == "vec3"
    assert fields["text_up"].label == "Text Up"
    assert fields["text_up"].kind == "vec3"

    entity = Entity(name="world text")
    component = entity.add_component_by_name("WorldTextComponent")
    component.set_field("text", "Nf3")
    component.set_field("phase_mark", "shadow")
    component.set_field("phase_mark", "a" * 32)
    assert component.get_field("phase_mark") == "shadow"
    component.set_field("phase_mark", "")
    assert component.get_field("phase_mark") == "transparent"
    component.set_field("anchor", "2")
    component.set_field("orientation", "1")
    component.set_field("plane_normal", [0.0, 0.0, 1.0])
    component.set_field("text_up", [0.0, 1.0, 0.0])
    component.set_field("size", 0.75)

    assert component.get_field("text") == "Nf3"
    assert component.get_field("anchor") == 2
    assert component.get_field("orientation") == 1
    assert component.get_field("plane_normal") == [0.0, 0.0, 1.0]
    assert component.get_field("text_up") == [0.0, 1.0, 0.0]
    assert component.get_field("size") == 0.75
    assert component.to_python().anchor == WorldTextAnchor.Right
    assert component.to_python().anchor_name == "right"
    assert component.to_python().orientation == WorldTextOrientation.Fixed
    assert component.to_python().orientation_name == "fixed"


def test_depth_conversion_passes_bind_textures_by_reflected_name():
    source = (Path(__file__).resolve().parents[2] / "src" / "depth_pass.cpp").read_text(encoding="utf-8")

    assert 'bind_texture("u_depth_tex", depth_tex)' in source
    assert 'bind_texture("u_color_tex", color_tex)' in source
    assert "bind_sampled_texture(9" not in source
