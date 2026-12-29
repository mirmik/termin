import json
import shutil
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest

from termin.project_build.runtime_package import shaders as runtime_shaders
from termin.project_build.runtime_package.pipelines import _pipeline_builtin_shaders, find_pipeline_source
from termin.project_build.runtime_package_validator import validate_runtime_package

from desktop_runtime_packager_test_support import (
    full_runtime_package_exporter,
    mesh_scene,
    read_json,
    write_json,
    write_project,
    write_rig,
)


SMOKE_PROJECT = Path(__file__).resolve().parents[3] / "tests/fixtures/android-project-build-smoke"
PBR_UUID = "00000000-0001-0000-0001-000000000001"
DEFERRED_UUID = "00000000-0000-0000-0004-000000000003"


def _material_ref(uuid, name):
    return {"uuid": uuid, "name": name, "type": "uuid", "kind": "tc_material"}


def _shader_specs(package, pattern="*.shader.json"):
    return [read_json(path) for path in (package / "shaders").glob(pattern)]


def _check_slang_artifacts(package, uuid):
    shader = read_json(package / "shaders" / f"{uuid}.shader.json")
    assert shader["uuid"] == uuid and shader["language"] == "slang"
    suffixes = {
        "vulkan": ("vert.spv", "frag.spv"),
        "opengl": ("vert.glsl", "frag.glsl"),
        "d3d11": ("vs.cso", "ps.cso"),
    }
    assert shader["artifacts"].keys() == suffixes.keys()
    for target, (vertex, fragment) in suffixes.items():
        paths = shader["artifacts"][target]
        assert paths == {
            "vertex": f"shaders/{target}/{uuid}.{vertex}",
            "fragment": f"shaders/{target}/{uuid}.{fragment}",
        }
        for stage, path in paths.items():
            assert (package / path).read_bytes() == f"ARTIFACT-{target}-{stage}".encode()
    return shader


@full_runtime_package_exporter
def test_export_runtime_package_writes_builtin_shader_catalog_artifacts(tmp_path: Path, export_project) -> None:
    result = export_project(write_project(tmp_path), default_shader_language="slang")
    assert result.diagnostics == []
    assert read_json(result.scene_path) == {"uuid": "root-scene", "entities": []}

    package = result.package_dir
    vulkan = package / "shaders/vulkan"
    builtin = package / "builtin_shaders"
    default = _check_slang_artifacts(package, "termin-runtime-default-color")
    assert default["vertex_source_path"] == default["fragment_source_path"] == (
        "shaders/vulkan/termin-runtime-default-color.slang"
    )
    for source, symbols in {
        "termin-runtime-default-color": ("POSITION", "COLOR0", "SV_Target0", "per_frame", "draw_data"),
        "termin-engine-fsq.vert": ("POSITION", "TEXCOORD0"),
        "termin-engine-shadow": ("PerFrame", "ShadowPushData", "shadow_draw"),
        "termin-engine-tonemap.frag": ("TonemapParams", "u_input"),
        "termin-engine-multiview-tonemap.frag": ("SV_ViewID", "Sampler2DArray"),
        "termin-engine-grayscale.frag": ("GrayscaleParams", "u_input"),
        "termin-engine-color-grading.frag": ('include "termin_color_grading.slang"',),
        "termin-engine-multiview-color-grading.frag": ('include "termin_color_grading.slang"',),
    }.items():
        text = (vulkan / f"{source}.slang").read_text(encoding="utf-8")
        for symbol in symbols:
            assert symbol in text, source
        if source in {"termin-runtime-default-color", "termin-engine-fsq.vert", "termin-engine-shadow"}:
            assert "vk::" not in text, source

    skybox = (vulkan / "termin-engine-skybox.vert.slang").read_text(encoding="utf-8")
    assert "MaterialParams" in skybox and "u_inv_view_projection" in skybox
    assert "far_world - near_world" in skybox and "u_view;" not in skybox
    assert "TerminTexel2D u_lut" in (builtin / "termin_color_grading.slang").read_text(encoding="utf-8")

    def resources(stage):
        return read_json(vulkan / f"termin-engine-{stage}.spv.layout.json")["resources"]

    for stage in ("tonemap.frag", "grayscale.frag"):
        assert {"name": "u_input", "kind": "texture", "scope": "transient"} in resources(stage)
    shadow = resources("shadow.vert")
    assert {"name": "per_frame", "kind": "constant_buffer", "scope": "frame"} in shadow
    assert {"name": "shadow_draw", "kind": "constant_buffer", "scope": "draw"} in shadow
    assert {"name": "material", "kind": "constant_buffer", "scope": "material"} in resources("skybox.frag")

    contract = read_json(result.manifest_path)["builtin_shader_contract"]
    assert contract["version"] == 1
    assert contract["catalog"] == "builtin_shaders/engine-shader-catalog.json"
    catalog = read_json(package / contract["catalog"])
    shaders = {entry["uuid"]: entry for entry in contract["shaders"]}
    assert shaders.keys() == {entry["uuid"] for entry in catalog["shaders"]}
    assert shaders.keys() == {shader.uuid for shader in runtime_shaders.default_pipeline_engine_shaders()}
    assert "termin-engine-line-default" in shaders
    assert "termin-engine-world-tube-line" not in shaders
    for uuid in (
        runtime_shaders.ENGINE_OUTPUT_TRANSFORM_SHADER_UUID,
        runtime_shaders.ENGINE_MULTIVIEW_OUTPUT_TRANSFORM_SHADER_UUID,
    ):
        assert shaders[uuid]["artifacts"]["opengl"] == {"fragment": f"shaders/opengl/{uuid}.frag.glsl"}
    for shader in shaders.values():
        for stages in shader["artifacts"].values():
            for path in stages.values():
                assert (package / path).is_file()
    for name in (
        "termin_world_tube_line_transform.slang", "termin_multiview_material_vertex_output_adapter.slang",
        "termin-engine-skybox.shader", "termin-engine-shadow.slang",
    ):
        assert (builtin / name).is_file()
    assert not (package / "shaders/layout").exists()


@full_runtime_package_exporter
def test_export_runtime_package_compiles_default_pipeline_shadow_variants(tmp_path: Path, export_project) -> None:
    project = shutil.copytree(SMOKE_PROJECT, tmp_path / "ShadowCaster")
    material_uuid = "android-project-build-shadow-material"
    color = [0.8, 0.2, 0.1, 1.0]
    write_json(project / "Materials/ShadowCaster.material", {
        "uuid": material_uuid,
        "shader": "CookTorrancePBR",
        "uniforms": {"u_color": color, "u_roughness": 0.5},
    })
    scene_path = project / "Main.scene"
    document = read_json(scene_path)
    renderer = document["scene"]["entities"][0]["components"][1]
    renderer["data"].update(material=_material_ref(material_uuid, "ShadowCaster"), cast_shadow=True)
    write_json(scene_path, document)

    result = export_project(project, shader_targets=("vulkan",))
    variants = _shader_specs(result.package_dir, "shv_*.shader.json")
    shadow, = [
        spec for spec in variants
        if spec["name"] == "ShadowEngineFragmentSource_MaterialPipeline_static_shadow_shadow"
    ]
    vertex = result.package_dir / shadow["artifacts"]["vulkan"]["vertex"]
    assert vertex.read_bytes() == b"ARTIFACT-vulkan-vertex"
    registered = {
        resource["uuid"] for resource in read_json(result.manifest_path)["resources"] if resource["type"] == "shader"
    }
    assert registered.isdisjoint(spec["uuid"] for spec in variants)
    material = read_json(result.package_dir / "materials" / f"{material_uuid}.tmat.json")
    assert material["uniforms"]["u_color"] == pytest.approx(color)


@pytest.mark.parametrize("mapped", [False, True])
@pytest.mark.parametrize("half", [False, True])
def test_atmosphere_selects_the_matching_reconstruction_shader(mapped, half) -> None:
    params = {"cloud_shadow_res": "cloud_map" if mapped else "", "half_resolution": half}
    template = SimpleNamespace(
        passes=[{"type": "SunlitAtmospherePass", "parameters": json.dumps(params)}],
        resource_views={}, resources=[],
    )
    expected = {
        runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_CLOUDS_SHADER_UUID
        if mapped else runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_SHADER_UUID
    }
    if half:
        expected.add(
            runtime_shaders.ENGINE_ATMOSPHERE_RECONSTRUCT_CLOUDS_SHADER_UUID
            if mapped else runtime_shaders.ENGINE_ATMOSPHERE_RECONSTRUCT_SHADER_UUID
        )
    assert _pipeline_builtin_shaders(template) == expected


def test_deferred_shader_selection_uses_attachment_views_and_rejects_mixed_samples() -> None:
    params = {name: name + ".view" for name in (
        "base_ao_res", "normal_rough_res", "metal_emit_res", "depth_res", "output_res", "background_res"
    )}
    template = SimpleNamespace(
        passes=[{"type": "StandardDeferredLightingPass", "name": "Lighting", "parameters": json.dumps(params)}],
        resource_views={view: {"parent": name} for name, view in params.items()},
        resources=[{"name": name, "samples": 1 if name == "background_res" else 4} for name in params],
    )
    assert _pipeline_builtin_shaders(template) == {runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_SHADER_UUID}
    template.resources[0]["samples"] = 1
    with pytest.raises(ValueError, match="matching 1x or 4x"):
        _pipeline_builtin_shaders(template)
    for resource in template.resources:
        resource["samples"] = 1
    assert _pipeline_builtin_shaders(template) == {runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_SHADER_UUID}


@pytest.fixture
def standard_scene():
    from termin.default_assets.builtin_uuids import BUILTIN_UUIDS

    scene = read_json(SMOKE_PROJECT / "Main.scene")["scene"]
    mesh, renderer = scene["entities"][0]["components"]
    mesh["data"]["mesh"].update(uuid=BUILTIN_UUIDS["Cube"], name="Cube")
    renderer["data"]["material"] = _material_ref(PBR_UUID, "CookTorrancePBR")
    return scene


def _export_stdlib_pipeline(project, export_project):
    result = export_project(project, shader_targets=("vulkan",))
    assert not [d for d in result.diagnostics if d.level == "error"]
    assert not [d for d in validate_runtime_package(result.package_dir) if d.level == "error"]
    return result, read_json(result.manifest_path)


@full_runtime_package_exporter
@pytest.mark.parametrize("stdlib_synced", [False, True])
def test_export_stdlib_deferred_prototype_routes_and_packages_shaders(
    tmp_path: Path, stdlib_synced: bool, standard_scene, export_project,
) -> None:
    from termin.stdlib import stdlib_root, sync_stdlib

    final_color = deepcopy(standard_scene["entities"][0])
    final_color.update(uuid="deferred-forward-opaque", name="Forward opaque")
    final_color["components"][1]["data"]["material"].update(
        uuid="00000000-0001-0000-0001-000000000002", name="BlinnPhong",
    )
    standard_scene["entities"].append(final_color)
    configs = standard_scene["extensions"]["render_mount"]["render_target_configs"]
    configs.append(dict(configs[0], name="Deferred Target", pipeline_name="DeferredPrototype"))
    project = write_project(tmp_path, {"scene": standard_scene})
    if stdlib_synced:
        sync_stdlib(project)
    asset_root = project / "stdlib" if stdlib_synced else stdlib_root()
    assert find_pipeline_source(project, DEFERRED_UUID, "DeferredPrototype", []) == (
        asset_root / "pipelines/DeferredPrototype.pipeline"
    )

    result, manifest = _export_stdlib_pipeline(project, export_project)
    template = next(resource for resource in manifest["resources"] if resource["uuid"] == DEFERRED_UUID)
    assert template["type"] == "pipeline"
    assert (result.package_dir / template["path"]).is_file()
    packaged_scene = read_json(result.scene_path)
    assert packaged_scene["extensions"]["render_mount"]["render_target_configs"][1]["pipeline_uuid"] == DEFERRED_UUID

    by_pipeline = {
        requirement["pipeline"]: [
            read_json(result.package_dir / item["path"])
            for item in requirement["variants"]
        ]
        for requirement in manifest["pipeline_shader_requirements"]
    }
    default_entries = {shader["fragment_entry"] for shader in by_pipeline["Default"]}
    deferred_entries = {shader["fragment_entry"] for shader in by_pipeline["DeferredPrototype"]}
    assert "termin_standard_pbr_forward" in default_entries
    assert "termin_standard_gbuffer_fs" in deferred_entries
    assert "termin_standard_pbr_forward" not in deferred_entries
    assert any("BlinnPhong" in shader["name"] for shader in by_pipeline["DeferredPrototype"])
    assert any(
        shader["uuid"] == runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_SHADER_UUID
        for shader in manifest["builtin_shader_contract"]["shaders"]
    )


@full_runtime_package_exporter
@pytest.mark.parametrize(("pipeline", "fog_shader"), [
    ("HomogeneousFog", runtime_shaders.ENGINE_HOMOGENEOUS_FOG_SHADER_UUID),
    ("HomogeneousFogMSAA4", runtime_shaders.ENGINE_HOMOGENEOUS_FOG_SCENE_MSAA4_SHADER_UUID),
    ("HomogeneousFogDeferredMSAA4", runtime_shaders.ENGINE_HOMOGENEOUS_FOG_SCENE_MSAA4_SHADER_UUID),
    ("Atmosphere", runtime_shaders.ENGINE_ATMOSPHERE_SHADER_UUID),
    ("SunlitAtmosphere", runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_SHADER_UUID),
    ("CloudShadows", runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_CLOUDS_SHADER_UUID),
    ("CloudShadowsDeferred", runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_CLOUDS_SHADER_UUID),
    ("CloudShadowsDeferredMSAA4", runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_SCENE_MSAA4_SHADER_UUID),
])
def test_export_stdlib_fog_packages_depth_and_fog(
    tmp_path: Path, standard_scene, export_project, pipeline: str, fog_shader: str,
) -> None:
    uses_scene_depth = pipeline.endswith("MSAA4")
    if uses_scene_depth:
        renderer = standard_scene["entities"][0]["components"][1]
        renderer["data"].update(
            _override_material=True,
            _overridden_material_data={"phase_marks": ["", "transparent"]},
        )
    standard_scene["extensions"]["render_mount"]["render_target_configs"][0]["pipeline_name"] = pipeline
    project = write_project(tmp_path, {"scene": standard_scene})
    result, manifest = _export_stdlib_pipeline(project, export_project)
    shaders = {shader["uuid"] for shader in manifest["builtin_shader_contract"]["shaders"]}
    assert fog_shader in shaders
    assert (runtime_shaders.ENGINE_CLOUD_SHADOW_SHADER_UUID in shaders) == pipeline.startswith("CloudShadows")
    if pipeline == "CloudShadowsDeferred":
        assert runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_CLOUDS_SHADER_UUID in shaders
        assert runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_SHADER_UUID not in shaders
    assert (runtime_shaders.ENGINE_DEPTH_SHADER_UUID in shaders) == (not uses_scene_depth)
    if uses_scene_depth:
        assert runtime_shaders.ENGINE_HOMOGENEOUS_FOG_SHADER_UUID not in shaders
        assert runtime_shaders.ENGINE_HOMOGENEOUS_FOG_SCENE_SHADER_UUID not in shaders
    if pipeline == "HomogeneousFogDeferredMSAA4":
        assert runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_SHADER_UUID in shaders
    if pipeline == "CloudShadowsDeferredMSAA4":
        assert runtime_shaders.ENGINE_STANDARD_DEFERRED_LIGHTING_MSAA4_CLOUDS_SHADER_UUID in shaders
        assert runtime_shaders.ENGINE_SUNLIT_ATMOSPHERE_SCENE_SHADER_UUID not in shaders
    requirements = next(
        entry for entry in manifest["pipeline_shader_requirements"] if entry["pipeline"] == pipeline
    )
    assert any(item["uuid"] == fog_shader for item in requirements["variants"])
    if uses_scene_depth:
        assert all(item["uuid"] != runtime_shaders.ENGINE_HOMOGENEOUS_FOG_SCENE_SHADER_UUID
                   for item in requirements["variants"])
        variants = [item for item in requirements["variants"] if "MaterialPipeline_static_color" in item["name"]]
        assert len(variants) == 1
        shader = read_json(result.package_dir / variants[0]["path"])
        source_text = (result.package_dir / shader["fragment_source_path"]).read_text(encoding="utf-8")
        feature = "ATMOSPHERE" if pipeline == "CloudShadowsDeferredMSAA4" else "FOG"
        assert f"#define TERMIN_SURFACE_{feature} 1" in source_text


def test_export_rejects_collision_with_stdlib_pipeline(tmp_path: Path) -> None:
    from termin.stdlib import sync_stdlib

    sync_stdlib(tmp_path)
    relative_path = "Assets/Custom.pipeline"
    write_json(tmp_path / relative_path, {"uuid": DEFERRED_UUID})
    diagnostics = []
    assert find_pipeline_source(tmp_path, DEFERRED_UUID, "DeferredPrototype", diagnostics) is None
    assert len(diagnostics) == 1
    assert diagnostics[0].level == "error"
    assert diagnostics[0].path == relative_path
    assert "stdlib/pipelines/DeferredPrototype.pipeline" in diagnostics[0].message
    assert DEFERRED_UUID in diagnostics[0].message


@pytest.mark.parametrize(("language", "message"), [
    ("glsl", "runtime default shader is Slang-only"),
    ("hlsl", "Unsupported default shader language"),
])
def test_export_rejects_invalid_default_shader_language(tmp_path: Path, export_project, language, message) -> None:
    with pytest.raises(ValueError, match=message):
        export_project(write_project(tmp_path), default_shader_language=language)


def test_builtin_shader_catalog_requires_explicit_language(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(
        runtime_shaders,
        "builtin_shader_catalog_entry",
        lambda _uuid: {"name": "MissingLanguage", "stages": {}},
    )

    with pytest.raises(ValueError, match="has no explicit language"):
        runtime_shaders.builtin_engine_shader_artifact("missing-language")


def _render_target(pipeline_uuid, name, kind="window"):
    return {"render_target_configs": [{
        "name": "MainTarget",
        "kind": kind,
        "pipeline_uuid": pipeline_uuid,
        "pipeline_name": name,
        "enabled": True,
    }]}


@full_runtime_package_exporter
@pytest.mark.parametrize("broken_meta", [False, True], ids=["by-uuid", "by-name-with-warning"])
def test_export_runtime_package_writes_render_target_pipeline_asset(
    tmp_path: Path, export_project, broken_meta: bool,
) -> None:
    pipeline_uuid = "pipeline-uuid"
    scene = {
        "uuid": "scene-uuid", "entities": [],
        "render_mount": _render_target(pipeline_uuid, "VrPipeline", "xr_stereo"),
    }
    project = write_project(tmp_path, {"scene": scene})
    source = project / ("VrPipeline.pipeline" if broken_meta else "Renamed.pipeline")
    write_json(source, {
        "name": "graph_pipeline",
        "nodes": [
            {"type": "RenderTargetInput", "node_type": "render_target_input"},
            {"type": "PipelineOutput", "node_type": "pipeline_output"},
        ],
        "connections": [
            {"from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "color"},
        ],
    })
    meta = source.with_suffix(".pipeline.meta")
    if broken_meta:
        meta.write_text("{", encoding="utf-8")
    else:
        write_json(meta, {"uuid": pipeline_uuid})

    result = export_project(project)
    assert not [d for d in result.diagnostics if d.level == "error"]
    relative_path = f"pipelines/{pipeline_uuid}.pipeline-template"
    data = (result.package_dir / relative_path).read_bytes()
    assert data.startswith(b"TPLT\x05\x00\x00\x00")
    assert b'"nodes"' not in data and b'"connections"' not in data
    assert {
        "type": "pipeline", "uuid": pipeline_uuid, "name": "VrPipeline", "path": relative_path,
    } in read_json(result.manifest_path)["resources"]

    diagnostics = [d for d in result.diagnostics if d.path == meta.name]
    if broken_meta:
        [warning] = diagnostics
        assert warning.level == "warning" and "failed to inspect pipeline metadata" in warning.message
    else:
        assert not diagnostics


def _write_pipeline_project(tmp_path, scene, name, uuid, pipeline):
    scene["uuid"] = "scene-uuid"
    scene["render_mount"] = _render_target(uuid, name)
    project = write_project(tmp_path, scene)
    write_json(project / f"{name}.pipeline", pipeline)
    write_json(project / f"{name}.pipeline.meta", {"uuid": uuid})
    return project


@full_runtime_package_exporter
@pytest.mark.parametrize("use_standard_pbr", [False, True])
def test_export_runtime_package_collects_pass_aware_line_shader_usages(
    tmp_path: Path, export_project, use_standard_pbr: bool,
) -> None:
    from termin.bootstrap import bootstrap_player
    from termin.geombase import Vec3
    from termin.render_components import LineRenderer
    from termin.render_framework import RenderPipeline
    from termin.render_passes import ColorPass
    from termin.scene import TcScene

    bootstrap_player()
    pipeline_uuid = "pipeline-shader-usage-uuid"
    scene = TcScene.create("pipeline-shader-usage-scene")
    pipeline = RenderPipeline("LinePipeline")
    try:
        entity = scene.create_entity("line")
        entity.add_component(LineRenderer(points=[Vec3(0, 0, 0), Vec3(1, 0, 0)]))
        scene_data = scene.serialize()
        if use_standard_pbr:
            renderer = scene_data["entities"][0]["components"][0]
            renderer["data"]["material"] = _material_ref(PBR_UUID, "CookTorrancePBR")
        pipeline.add_pass(ColorPass(phase_mark="opaque"))
        project = _write_pipeline_project(tmp_path, scene_data, "LinePipeline", pipeline_uuid, pipeline.serialize())
    finally:
        pipeline.destroy()
        scene.destroy()

    result = export_project(project)
    specs = _shader_specs(result.package_dir)
    variant, = [spec for spec in specs if spec["name"].endswith("_MaterialPipeline_world_tube_line_color")]
    assert variant["artifact_role"] == "pipeline_variant"
    assert "surface_contract" not in variant
    if use_standard_pbr:
        producer, = [spec for spec in specs if spec["artifact_role"] == "surface_producer"]
        assert producer["name"] == "CookTorrancePBR/opaque"
        assert "artifacts" not in producer
        contract = producer["surface_contract"]
        assert contract["id"] == "termin.surface.standard-pbr"
        assert contract["version"] == 1
        assert contract["interface_source_identity"]
        source = (result.package_dir / variant["fragment_source_path"]).read_text(encoding="utf-8")
        assert "struct TerminStandardSurfaceV1" in source
        assert "evaluate_standard_surface" in source
        assert variant["fragment_entry"] == "termin_standard_pbr_forward"
        assert variant["fragment_entry"] in source
        expected_names = {variant["name"]}
    else:
        expected_names = {"DefaultLineShader", "DefaultLineShader_MaterialPipeline_world_tube_line_color"}
        assert {spec["name"] for spec in specs} == expected_names
    requirement, = read_json(result.manifest_path)["pipeline_shader_requirements"]
    assert requirement["pipeline"] == "LinePipeline"
    assert requirement["pipeline_uuid"] == pipeline_uuid
    assert {item["name"] for item in requirement["variants"]} == expected_names
    assert all(item["source_identity"].startswith("sha256:") for item in requirement["variants"])
    assert validate_runtime_package(result.package_dir) == []
    assert not [d for d in result.diagnostics if d.level == "error"]


def _slang_material(material_uuid, shader_uuid, shader_name):
    from termin.graphics import ShaderArtifactPolicy, ShaderLanguage
    from termin.materials import TcMaterial

    material = TcMaterial.create(shader_name, material_uuid)
    material.add_phase_from_sources(
        '[shader("vertex")] void main() {}\n',
        '[shader("fragment")] void main() {}\n',
        shader_name=shader_name,
        shader_uuid=shader_uuid,
        language=ShaderLanguage.SLANG.value,
        artifact_policy=ShaderArtifactPolicy.REQUIRED.value,
    )
    return material


@full_runtime_package_exporter
def test_export_runtime_package_collects_non_color_skinned_pipeline_shader_usage(
    tmp_path: Path, export_project,
) -> None:
    from termin.bootstrap import bootstrap_player
    from termin.geombase import Mat44, Quat, Vec3
    from termin.mesh.components import MeshComponent
    from termin.render_components import SkinnedMeshRenderer
    from termin.scene import TcScene
    from termin.skeleton import TcSkeleton
    from termin.skeleton_components import SkeletonController
    from termin.mesh import TcAttribType, TcDrawMode, TcMesh, TcVertexLayout

    bootstrap_player()

    pipeline_uuid = "skinned-depth-pipeline-uuid"
    mesh_uuid = "skinned-depth-mesh-uuid"
    material_uuid = "skinned-depth-material-uuid"
    shader_uuid = "skinned-depth-shader-uuid"
    skeleton_uuid = "skinned-depth-skeleton-uuid"

    layout = TcVertexLayout()
    layout.add("position", 3, TcAttribType.FLOAT32, 0)
    layout.add("normal", 3, TcAttribType.FLOAT32, 1)
    layout.add("joints", 4, TcAttribType.FLOAT32, 4)
    layout.add("weights", 4, TcAttribType.FLOAT32, 5)
    # Each vertex uses the same normal, joint indices and root-bone weights.
    vertices = np.zeros((3, 14), dtype=np.float32)
    vertices[1, 0] = vertices[2, 1] = 1.0
    vertices[:, 5] = vertices[:, 10] = 1.0
    indices = np.array([0, 1, 2], dtype=np.uint32)
    mesh = TcMesh.from_interleaved(
        vertices.ravel(),
        3,
        indices,
        layout,
        "Skinned Depth Triangle",
        mesh_uuid,
        TcDrawMode.TRIANGLES,
    )
    assert mesh.is_valid

    material = _slang_material(material_uuid, shader_uuid, "SkinnedDepthShader")
    skeleton = TcSkeleton.create("Skinned Depth Skeleton", skeleton_uuid)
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

    scene = TcScene.create("skinned-depth-pipeline-scene")
    try:
        root = scene.create_entity("skinned")
        bone_entity = scene.create_entity("root_bone")
        controller = SkeletonController(skeleton, [bone_entity])
        root.add_component(controller)

        mesh_component = MeshComponent()
        mesh_component.set_mesh(mesh)
        root.add_component(mesh_component)
        root.add_component(SkinnedMeshRenderer(material, controller, True))

        scene_data = scene.serialize()
    finally:
        scene.destroy()

    pipeline = {
        "name": "SkinnedDepthPipeline",
        "passes": [{
            "type": "DepthPass", "pass_name": "Depth", "enabled": True,
            "passthrough": False, "viewport_name": "",
            "data": {
                "input_res": "empty_depth", "output_res": "depth", "camera_name": "",
                "phase_mark": "opaque", "depth_encoding": "linear", "clear": True,
            },
        }],
        "pipeline_specs": [],
    }
    project = _write_pipeline_project(tmp_path, scene_data, "SkinnedDepthPipeline", pipeline_uuid, pipeline)
    write_rig(project, skeleton_uuid)
    result = export_project(project)
    specs = _shader_specs(result.package_dir)
    assert "SkinnedDepthShader" in {spec["name"] for spec in specs}
    depth, = [spec for spec in specs if spec["name"].startswith("SkinnedDepthShader_Skinned_skinned_depth")]
    assert depth["language"] == "slang"
    artifact = result.package_dir / depth["artifacts"]["vulkan"]["vertex"]
    assert artifact.read_bytes() == b"ARTIFACT-vulkan-vertex"
    assert not [d for d in result.diagnostics if d.level == "error"]


@full_runtime_package_exporter
def test_export_runtime_package_includes_project_texture_referenced_by_material(
    tmp_path: Path, export_project,
) -> None:
    import termin.graphics
    from termin.image import write_png_rgba8_file
    from termin.materials import TcMaterial

    material_uuid = "textured-material-uuid"
    shader_uuid = "textured-material-shader-uuid"
    texture_uuid = "textured-albedo-uuid"
    project = write_project(tmp_path, mesh_scene(material=_material_ref(material_uuid, "Textured Material")))
    texture_path = project / "Textures" / "Albedo.png"
    texture_path.parent.mkdir()
    pixels = np.full((1, 1, 4), 255, dtype=np.uint8)
    write_png_rgba8_file(texture_path, pixels)
    write_json(Path(f"{texture_path}.meta"), {"uuid": texture_uuid, "transpose": True})

    material = TcMaterial.create("Textured Material", material_uuid)
    phase = material.add_phase_from_sources(
        "#version 450\nlayout(location=0) in vec3 in_position;\nvoid main(){gl_Position=vec4(in_position,1.0);}\n",
        "#version 450\nlayout(binding=0) uniform sampler2D u_albedo_texture;\n"
        "layout(location=0) out vec4 out_color;\nvoid main(){out_color=texture(u_albedo_texture,vec2(0.0));}\n",
        shader_name="TexturedMaterialShader",
        shader_uuid=shader_uuid,
        language=termin.graphics.ShaderLanguage.GLSL.value,
    )
    texture = termin.graphics.TcTexture.from_data(
        data=pixels, width=1, height=1, channels=4, transpose=True, name="Albedo", uuid=texture_uuid,
    )
    assert texture.is_valid
    phase.set_texture("u_albedo_texture", texture)
    assert material.textures["u_albedo_texture"].uuid == texture_uuid

    result = export_project(project)
    resources = {(r["type"], r["uuid"]): r for r in read_json(result.manifest_path)["resources"]}
    material_spec = read_json(result.package_dir / resources["material", material_uuid]["path"])
    reference = material_spec["textures"]["u_albedo_texture"]
    assert reference == {"kind": "asset", "uuid": texture_uuid, "name": "Albedo"}
    resource = resources["texture", reference["uuid"]]
    texture_spec = read_json(result.package_dir / resource["path"])
    assert texture_spec["uuid"] == texture_uuid
    assert texture_spec["import_settings"]["transpose"] is True
    assert (result.package_dir / texture_spec["source_path"]).read_bytes() == texture_path.read_bytes()
    assert result.diagnostics == []


@full_runtime_package_exporter
def test_export_runtime_package_records_slang_shader_artifacts(
    tmp_path: Path, export_project, shader_compiler_calls,
) -> None:
    shader_uuid = "live-slang-shader-uuid"
    material = _slang_material("live-slang-material-uuid", shader_uuid, "LiveSlangShader")
    project = write_project(tmp_path, mesh_scene(material=_material_ref(material.uuid, material.name)))

    targets = ("vulkan", "opengl", "d3d11")
    result = export_project(project, shader_targets=targets)
    assert result.diagnostics == []
    assert read_json(result.manifest_path)["target_requirements"]["backends"] == list(targets)

    shader = _check_slang_artifacts(result.package_dir, shader_uuid)
    assert shader["vertex_source_path"] == f"shaders/vulkan/{shader_uuid}.vert.slang"
    assert shader["fragment_source_path"] == f"shaders/vulkan/{shader_uuid}.frag.slang"
    assert {call[call.index("--target") + 1] for call in shader_compiler_calls} == set(targets)
    assert all("--layout-scheme" not in call for call in shader_compiler_calls)
