import json
import shutil
from copy import deepcopy
from pathlib import Path

import numpy as np
import pytest

from termin.project_build import export_runtime_package
import termin.project_build.runtime_package.shaders as runtime_shaders
from termin.project_build.runtime_package_validator import validate_runtime_package

from desktop_runtime_packager_test_support import (
    full_runtime_package_exporter,
    write_json as _write_json,
    write_rig,
    write_target_marking_shader_compiler as _write_target_marking_shader_compiler,
)


@full_runtime_package_exporter
def test_export_runtime_package_writes_builtin_shader_catalog_artifacts(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "BuiltinShaderCatalogGame"
    project.mkdir()
    _write_json(project / "Main.scene", {"uuid": "root-scene", "entities": []})

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=fake_shader_compiler,
    )

    fsq_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-engine-fsq.vert.slang"
    ).read_text(encoding="utf-8")
    assert "vk::" not in fsq_source
    assert "POSITION" in fsq_source
    assert "TEXCOORD0" in fsq_source

    skybox_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-engine-skybox.vert.slang"
    ).read_text(encoding="utf-8")
    assert "MaterialParams" in skybox_source
    assert "u_inv_view_projection" in skybox_source
    assert "float4 near_h = mul(" in skybox_source
    assert "float4 far_h = mul(" in skybox_source
    assert "output.dir = far_world - near_world" in skybox_source
    assert "u_view;" not in skybox_source

    shadow_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-engine-shadow.slang"
    ).read_text(encoding="utf-8")
    assert "vk::" not in shadow_source
    assert "PerFrame" in shadow_source
    assert "ShadowPushData" in shadow_source
    assert "shadow_draw" in shadow_source

    default_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.slang"
    ).read_text(encoding="utf-8")
    assert "vk::" not in default_source
    assert "per_frame" in default_source
    assert "draw_data" in default_source

    tonemap_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-engine-tonemap.frag.slang"
    ).read_text(encoding="utf-8")
    assert "TonemapParams" in tonemap_source
    assert "u_input" in tonemap_source

    multiview_tonemap_source = (
        result.package_dir
        / "shaders"
        / "vulkan"
        / "termin-engine-multiview-tonemap.frag.slang"
    ).read_text(encoding="utf-8")
    assert "SV_ViewID" in multiview_tonemap_source
    assert "Sampler2DArray" in multiview_tonemap_source

    grayscale_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-engine-grayscale.frag.slang"
    ).read_text(encoding="utf-8")
    assert "GrayscaleParams" in grayscale_source
    assert "u_input" in grayscale_source

    tonemap_layout = json.loads(
        (
            result.package_dir
            / "shaders"
            / "vulkan"
            / "termin-engine-tonemap.frag.spv.layout.json"
        ).read_text(encoding="utf-8")
    )
    assert {
        "name": "u_input",
        "kind": "texture",
        "scope": "transient",
    } in tonemap_layout["resources"]
    for mode in ("", "multiview-"):
        source = result.package_dir / "shaders" / "vulkan" / f"termin-engine-{mode}color-grading.frag.slang"
        assert 'include "termin_color_grading.slang"' in source.read_text(encoding="utf-8")
    grading_source = result.package_dir / "builtin_shaders" / "termin_color_grading.slang"
    assert "TerminTexel2D u_lut" in grading_source.read_text(encoding="utf-8")

    grayscale_layout = json.loads(
        (
            result.package_dir
            / "shaders"
            / "vulkan"
            / "termin-engine-grayscale.frag.spv.layout.json"
        ).read_text(encoding="utf-8")
    )
    assert {
        "name": "u_input",
        "kind": "texture",
        "scope": "transient",
    } in grayscale_layout["resources"]

    shadow_layout = json.loads(
        (
            result.package_dir
            / "shaders"
            / "vulkan"
            / "termin-engine-shadow.vert.spv.layout.json"
        ).read_text(encoding="utf-8")
    )
    assert {
        "name": "per_frame",
        "kind": "constant_buffer",
        "scope": "frame",
    } in shadow_layout["resources"]
    assert {
        "name": "shadow_draw",
        "kind": "constant_buffer",
        "scope": "draw",
    } in shadow_layout["resources"]

    skybox_layout = json.loads(
        (
            result.package_dir
            / "shaders"
            / "vulkan"
            / "termin-engine-skybox.frag.spv.layout.json"
        ).read_text(encoding="utf-8")
    )
    assert {
        "name": "material",
        "kind": "constant_buffer",
        "scope": "material",
    } in skybox_layout["resources"]
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    contract = manifest["builtin_shader_contract"]
    assert contract["version"] == 1
    assert contract["catalog"] == "builtin_shaders/engine-shader-catalog.json"
    assert {
        shader["uuid"]
        for shader in contract["shaders"]
    } == {
        shader.uuid
        for shader in runtime_shaders.default_pipeline_engine_shaders()
    }
    catalog = json.loads(
        (
            result.package_dir
            / "builtin_shaders"
            / "engine-shader-catalog.json"
        ).read_text(encoding="utf-8")
    )
    assert {entry["uuid"] for entry in catalog["shaders"]} == {
        shader["uuid"] for shader in contract["shaders"]
    }
    catalog_shader_uuids = {entry["uuid"] for entry in catalog["shaders"]}
    assert "termin-engine-line-default" in catalog_shader_uuids
    assert "termin-engine-world-tube-line" not in catalog_shader_uuids
    contract_shaders = {shader["uuid"]: shader for shader in contract["shaders"]}
    for shader_uuid in (
        runtime_shaders.ENGINE_OUTPUT_TRANSFORM_SHADER_UUID,
        runtime_shaders.ENGINE_MULTIVIEW_OUTPUT_TRANSFORM_SHADER_UUID,
    ):
        assert contract_shaders[shader_uuid]["artifacts"]["opengl"] == {
            "fragment": f"shaders/opengl/{shader_uuid}.frag.glsl",
        }
        assert (
            result.package_dir / "shaders" / "opengl" / f"{shader_uuid}.frag.glsl"
        ).is_file()
    assert (
        result.package_dir
        / "builtin_shaders"
        / "termin_world_tube_line_transform.slang"
    ).is_file()
    assert (
        result.package_dir
        / "builtin_shaders"
        / "termin_multiview_material_vertex_output_adapter.slang"
    ).is_file()
    assert (
        result.package_dir
        / "builtin_shaders"
        / "termin-engine-skybox.shader"
    ).is_file()
    assert (
        result.package_dir
        / "builtin_shaders"
        / "termin-engine-shadow.slang"
    ).is_file()
    assert not (result.package_dir / "shaders" / "layout").exists()


@full_runtime_package_exporter
def test_export_runtime_package_compiles_default_pipeline_shadow_variants(
    tmp_path: Path,
    fake_shader_compiler: Path,
) -> None:
    source_project = (
        Path(__file__).resolve().parents[3]
        / "tests"
        / "fixtures"
        / "android-project-build-smoke"
    )
    project = tmp_path / "AndroidShadowSmoke"
    shutil.copytree(source_project, project)
    mesh_path = project / "Models" / "SmokeTriangle.obj"
    mesh_path.parent.mkdir(exist_ok=True)
    mesh_path.write_text(
        "v 0 0 0\n"
        "v 1 0 0\n"
        "v 0 1 0\n"
        "vn 0 0 1\n"
        "f 1//1 2//1 3//1\n",
        encoding="utf-8",
    )
    _write_json(
        Path(str(mesh_path) + ".meta"),
        {"uuid": "android-project-build-smoke-triangle"},
    )
    material_path = project / "Materials" / "ShadowCaster.material"
    material_path.parent.mkdir(exist_ok=True)
    _write_json(
        material_path,
        {
            "uuid": "android-project-build-shadow-material",
            "shader": "CookTorrancePBR",
            "uniforms": {
                "u_color": [0.8, 0.2, 0.1, 1.0],
                "u_roughness": 0.5,
            },
        },
    )
    scene_path = project / "Main.scene"
    scene_data = json.loads(scene_path.read_text(encoding="utf-8"))
    mesh_renderer = scene_data["scene"]["entities"][0]["components"][1]
    mesh_renderer["data"]["material"] = {
        "uuid": "android-project-build-shadow-material",
        "name": "ShadowCaster",
        "type": "uuid",
        "kind": "tc_material",
    }
    mesh_renderer["data"]["cast_shadow"] = True
    _write_json(scene_path, scene_data)

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=fake_shader_compiler,
        shader_targets=("vulkan",),
    )

    shader_specs = [
        (path, json.loads(path.read_text(encoding="utf-8")))
        for path in (result.package_dir / "shaders").glob("shv_*.shader.json")
    ]
    shadow_specs = [
        (path, document)
        for path, document in shader_specs
        if document.get("name") == "ShadowEngineFragmentSource_MaterialPipeline_static_shadow_shadow"
    ]
    assert len(shadow_specs) == 1
    _shadow_spec_path, shadow_spec = shadow_specs[0]
    shadow_vertex_artifact = (
        result.package_dir / shadow_spec["artifacts"]["vulkan"]["vertex"]
    )
    assert shadow_vertex_artifact.is_file()
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    registered_shader_uuids = {
        resource["uuid"]
        for resource in manifest["resources"]
        if resource["type"] == "shader"
    }
    assert not {
        document["uuid"]
        for _path, document in shader_specs
    } & registered_shader_uuids
    material_spec = json.loads(
        (
            result.package_dir
            / "materials"
            / "android-project-build-shadow-material.tmat.json"
        ).read_text(encoding="utf-8")
    )
    assert material_spec["uniforms"]["u_color"] == pytest.approx(
        [0.8, 0.2, 0.1, 1.0]
    )


@pytest.mark.parametrize("mapped", [False, True])
@pytest.mark.parametrize("half", [False, True])
def test_atmosphere_selects_the_matching_reconstruction_shader(mapped, half) -> None:
    from types import SimpleNamespace
    from termin.project_build.runtime_package.pipelines import _pipeline_builtin_shaders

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
    from types import SimpleNamespace
    from termin.project_build.runtime_package.pipelines import _pipeline_builtin_shaders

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


@full_runtime_package_exporter
@pytest.mark.parametrize("stdlib_synced", [False, True])
def test_export_stdlib_deferred_prototype_routes_and_packages_shaders(
    tmp_path: Path, stdlib_synced: bool,
    fake_shader_compiler: Path,
) -> None:
    from termin.default_assets.builtin_uuids import BUILTIN_UUIDS
    from termin.project_build.runtime_package.pipelines import find_pipeline_source
    from termin.stdlib import stdlib_root, sync_stdlib

    source_scene = Path(__file__).resolve().parents[3] / "tests/fixtures/android-project-build-smoke/Main.scene"
    scene_doc = json.loads(source_scene.read_text(encoding="utf-8"))
    scene = scene_doc["scene"]
    standard = scene["entities"][0]
    standard["components"][0]["data"]["mesh"].update(uuid=BUILTIN_UUIDS["Cube"], name="Cube")
    standard["components"][1]["data"]["material"].update(
        uuid="00000000-0001-0000-0001-000000000001", name="CookTorrancePBR",
    )
    final_color = deepcopy(standard)
    final_color.update(uuid="deferred-forward-opaque", name="Forward opaque")
    final_color["components"][1]["data"]["material"].update(
        uuid="00000000-0001-0000-0001-000000000002", name="BlinnPhong",
    )
    scene["entities"].append(final_color)
    configs = scene["extensions"]["render_mount"]["render_target_configs"]
    configs.append(dict(configs[0], name="Deferred Target", pipeline_name="DeferredPrototype"))
    project = tmp_path / "DeferredExport"
    project.mkdir()
    _write_json(project / "Main.scene", scene_doc)
    pipeline_uuid = "00000000-0000-0000-0004-000000000003"
    if stdlib_synced:
        sync_stdlib(project)
    asset_root = project / "stdlib" if stdlib_synced else stdlib_root()
    assert find_pipeline_source(project, pipeline_uuid, "DeferredPrototype", []) == (
        asset_root / "pipelines/DeferredPrototype.pipeline"
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=tmp_path / "package",
        shader_compiler=fake_shader_compiler,
        shader_targets=("vulkan",),
    )
    assert not [diagnostic for diagnostic in result.diagnostics if diagnostic.level == "error"]
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    template = next(resource for resource in manifest["resources"] if resource["uuid"] == pipeline_uuid)
    assert template["type"] == "pipeline"
    assert (result.package_dir / template["path"]).is_file()
    packaged_scene = json.loads(result.scene_path.read_text(encoding="utf-8"))
    assert packaged_scene["extensions"]["render_mount"]["render_target_configs"][1]["pipeline_uuid"] == pipeline_uuid

    by_pipeline = {
        requirement["pipeline"]: [
            json.loads((result.package_dir / item["path"]).read_text(encoding="utf-8"))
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
    assert not [diagnostic for diagnostic in validate_runtime_package(result.package_dir) if diagnostic.level == "error"]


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
    tmp_path: Path, fake_shader_compiler: Path, pipeline: str, fog_shader: str,
) -> None:
    from termin.default_assets.builtin_uuids import BUILTIN_UUIDS

    source = Path(__file__).resolve().parents[3] / "tests/fixtures/android-project-build-smoke/Main.scene"
    document = json.loads(source.read_text(encoding="utf-8"))
    scene = document["scene"]
    mesh, renderer = scene["entities"][0]["components"]
    mesh["data"]["mesh"].update(uuid=BUILTIN_UUIDS["Cube"], name="Cube")
    renderer["data"]["material"].update(uuid="00000000-0001-0000-0001-000000000001", name="CookTorrancePBR")
    uses_scene_depth = pipeline.endswith("MSAA4")
    if uses_scene_depth:
        renderer["data"].update(
            _override_material=True,
            _overridden_material_data={"phase_marks": ["", "transparent"]},
        )
    scene["extensions"]["render_mount"]["render_target_configs"][0]["pipeline_name"] = pipeline
    project = tmp_path / "FogExport"
    _write_json(project / "Main.scene", document)
    result = export_runtime_package(
        project_root=project, entry_scene="Main.scene", output_dir=tmp_path / "package",
        shader_compiler=fake_shader_compiler, shader_targets=("vulkan",),
    )
    assert not [d for d in result.diagnostics if d.level == "error"]
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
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
        shader = json.loads((result.package_dir / variants[0]["path"]).read_text(encoding="utf-8"))
        source_text = (result.package_dir / shader["fragment_source_path"]).read_text(encoding="utf-8")
        feature = "ATMOSPHERE" if pipeline == "CloudShadowsDeferredMSAA4" else "FOG"
        assert f"#define TERMIN_SURFACE_{feature} 1" in source_text
    assert not [d for d in validate_runtime_package(result.package_dir) if d.level == "error"]


@full_runtime_package_exporter
def test_export_rejects_collision_with_stdlib_pipeline(tmp_path: Path) -> None:
    from termin.project_build.runtime_package.pipelines import find_pipeline_source
    from termin.stdlib import sync_stdlib

    sync_stdlib(tmp_path)
    pipeline_uuid = "00000000-0000-0000-0004-000000000003"
    relative_path = "Assets/Custom.pipeline"
    _write_json(tmp_path / relative_path, {"uuid": pipeline_uuid})
    diagnostics = []
    assert find_pipeline_source(tmp_path, pipeline_uuid, "DeferredPrototype", diagnostics) is None
    assert len(diagnostics) == 1
    assert diagnostics[0].level == "error"
    assert diagnostics[0].path == relative_path
    assert "stdlib/pipelines/DeferredPrototype.pipeline" in diagnostics[0].message
    assert pipeline_uuid in diagnostics[0].message


@full_runtime_package_exporter
def test_export_runtime_package_accepts_root_scene_json(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "RootSceneGame"
    project.mkdir()
    scene_path = project / "Main.scene"
    _write_json(scene_path, {"uuid": "root-scene", "entities": []})

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "android" / "RootSceneGame" / "package",
        shader_compiler=fake_shader_compiler,
    )

    scene_data = json.loads(result.scene_path.read_text(encoding="utf-8"))
    assert scene_data == {"uuid": "root-scene", "entities": []}


@full_runtime_package_exporter
def test_export_runtime_package_can_use_slang_default_shader(tmp_path: Path) -> None:
    project = tmp_path / "SlangDefaultGame"
    project.mkdir()
    _write_json(project / "Main.scene", {"uuid": "root-scene", "entities": []})

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=_write_target_marking_shader_compiler(tmp_path),
        default_shader_language="slang",
    )

    shader_data = json.loads(
        (result.package_dir / "shaders" / "termin-runtime-default-color.shader.json").read_text(
            encoding="utf-8"
        )
    )
    assert shader_data["language"] == "slang"
    assert shader_data["vertex_source_path"] == (
        "shaders/vulkan/termin-runtime-default-color.slang"
    )
    assert shader_data["fragment_source_path"] == (
        "shaders/vulkan/termin-runtime-default-color.slang"
    )
    assert shader_data["artifacts"] == {
        "vulkan": {
            "vertex": "shaders/vulkan/termin-runtime-default-color.vert.spv",
            "fragment": "shaders/vulkan/termin-runtime-default-color.frag.spv",
        },
        "opengl": {
            "vertex": "shaders/opengl/termin-runtime-default-color.vert.glsl",
            "fragment": "shaders/opengl/termin-runtime-default-color.frag.glsl",
        },
        "d3d11": {
            "vertex": "shaders/d3d11/termin-runtime-default-color.vs.cso",
            "fragment": "shaders/d3d11/termin-runtime-default-color.ps.cso",
        },
    }
    assert (
        result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.vert.spv"
    ).read_bytes() == b"ARTIFACT-vulkan"
    assert (
        result.package_dir / "shaders" / "opengl" / "termin-runtime-default-color.frag.glsl"
    ).read_bytes() == b"ARTIFACT-opengl"
    slang_vertex_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.slang"
    ).read_text(encoding="utf-8")
    slang_fragment_source = (
        result.package_dir / "shaders" / "vulkan" / "termin-runtime-default-color.slang"
    ).read_text(encoding="utf-8")
    assert "vk::location" not in slang_vertex_source
    assert "vk::location" not in slang_fragment_source
    assert "POSITION" in slang_vertex_source
    assert "COLOR0" in slang_vertex_source
    assert "SV_Target0" in slang_fragment_source
    assert result.diagnostics == []


def test_export_runtime_package_rejects_glsl_default_shader(tmp_path: Path) -> None:
    project = tmp_path / "GlslDefaultGame"
    project.mkdir()
    _write_json(project / "Main.scene", {"uuid": "root-scene", "entities": []})

    with pytest.raises(ValueError, match="runtime default shader is Slang-only"):
        export_runtime_package(
            project_root=project,
            entry_scene="Main.scene",
            output_dir=project / "dist" / "package",
            shader_compiler=_write_target_marking_shader_compiler(tmp_path),
            default_shader_language="glsl",
        )


def test_export_runtime_package_rejects_unknown_default_shader_language(tmp_path: Path) -> None:
    project = tmp_path / "BadDefaultLanguageGame"
    project.mkdir()
    _write_json(project / "Main.scene", {"uuid": "root-scene", "entities": []})

    with pytest.raises(ValueError, match="Unsupported default shader language"):
        export_runtime_package(
            project_root=project,
            entry_scene="Main.scene",
            output_dir=project / "dist" / "package",
            shader_compiler=_write_target_marking_shader_compiler(tmp_path),
            default_shader_language="hlsl",
        )


def test_builtin_shader_catalog_requires_explicit_language(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(
        runtime_shaders,
        "builtin_shader_catalog_entry",
        lambda _uuid: {"name": "MissingLanguage", "stages": {}},
    )

    with pytest.raises(ValueError, match="has no explicit language"):
        runtime_shaders.builtin_engine_shader_artifact("missing-language")


@full_runtime_package_exporter
def test_export_runtime_package_writes_render_target_pipeline_asset(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "PipelineGame"
    project.mkdir()
    pipeline_uuid = "pipeline-uuid"

    _write_json(
        project / "Main.scene",
        {
            "scene": {
                "uuid": "scene-uuid",
                "entities": [],
                "render_mount": {
                    "render_target_configs": [
                        {
                            "name": "XRStereoTarget",
                            "kind": "xr_stereo",
                            "pipeline_uuid": pipeline_uuid,
                            "pipeline_name": "VrPipeline",
                            "enabled": True,
                        }
                    ],
                },
            },
        },
    )
    _write_json(
        project / "VrPipeline.pipeline",
        {
            "name": "graph_pipeline",
            "nodes": [
                {"type": "RenderTargetInput", "node_type": "render_target_input"},
                {"type": "PipelineOutput", "node_type": "pipeline_output"},
            ],
            "connections": [
                {
                    "from_node": 0,
                    "from_socket": "color",
                    "to_node": 1,
                    "to_socket": "color",
                }
            ],
        },
    )
    _write_json(project / "VrPipeline.pipeline.meta", {"uuid": pipeline_uuid})

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "quest_openxr" / "PipelineGame" / "package",
        shader_compiler=fake_shader_compiler,
    )

    pipeline_path = result.package_dir / "pipelines" / f"{pipeline_uuid}.pipeline-template"
    assert pipeline_path.exists()
    pipeline_data = pipeline_path.read_bytes()
    assert pipeline_data.startswith(b"TPLT\x05\x00\x00\x00")
    assert b'"nodes"' not in pipeline_data
    assert b'"connections"' not in pipeline_data

    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    assert {
        "type": "pipeline",
        "uuid": pipeline_uuid,
        "name": "VrPipeline",
        "path": f"pipelines/{pipeline_uuid}.pipeline-template",
    } in manifest["resources"]


@full_runtime_package_exporter
@pytest.mark.parametrize("use_standard_pbr", [False, True])
def test_export_runtime_package_collects_pass_aware_line_shader_usages(
    tmp_path: Path,
    use_standard_pbr: bool,
    fake_shader_compiler: Path,
) -> None:
    from termin.bootstrap import bootstrap_player
    from termin.geombase import Vec3
    from termin.render_components import LineRenderer
    from termin.render_framework import RenderPipeline
    from termin.render_passes import ColorPass
    from termin.scene import TcScene

    bootstrap_player()

    project = tmp_path / "PipelineShaderUsageGame"
    project.mkdir()
    pipeline_uuid = "pipeline-shader-usage-uuid"

    scene = TcScene.create("pipeline-shader-usage-scene")
    pipeline = RenderPipeline("LinePipeline")
    try:
        entity = scene.create_entity("line")
        entity.add_component(
            LineRenderer(points=[Vec3(0, 0, 0), Vec3(1, 0, 0)])
        )
        scene_data = scene.serialize()
        if use_standard_pbr:
            scene_data["entities"][0]["components"][0]["data"]["material"] = {
                "uuid": "00000000-0001-0000-0001-000000000001",
                "name": "CookTorrancePBR",
                "type": "uuid",
                "kind": "tc_material",
            }
        scene_data["uuid"] = "scene-uuid"
        scene_data["render_mount"] = {
            "render_target_configs": [
                {
                    "name": "MainTarget",
                    "kind": "window",
                    "pipeline_uuid": pipeline_uuid,
                    "pipeline_name": "LinePipeline",
                    "enabled": True,
                }
            ],
        }
        _write_json(project / "Main.scene", scene_data)

        pipeline.add_pass(ColorPass(phase_mark="opaque"))
        _write_json(project / "LinePipeline.pipeline", pipeline.serialize())
        _write_json(project / "LinePipeline.pipeline.meta", {"uuid": pipeline_uuid})
    finally:
        pipeline.destroy()
        scene.destroy()

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=fake_shader_compiler,
    )

    shader_specs = {
        shader_spec["name"]: shader_spec
        for shader_spec in (
            json.loads(path.read_text(encoding="utf-8"))
            for path in (result.package_dir / "shaders").glob("*.shader.json")
        )
    }
    line_pipeline_variant = "DefaultLineShader_MaterialPipeline_world_tube_line_color"
    if use_standard_pbr:
        surface_producers = {
            name: spec
            for name, spec in shader_specs.items()
            if spec["artifact_role"] == "surface_producer"
        }
        assert set(surface_producers) == {"CookTorrancePBR/opaque"}
        surface_producer_spec = surface_producers["CookTorrancePBR/opaque"]
        surface_contract = surface_producer_spec["surface_contract"]
        assert surface_contract["id"] == "termin.surface.standard-pbr"
        assert surface_contract["version"] == 1
        assert surface_contract["interface_source_identity"]
        assert "artifacts" not in surface_producer_spec

        line_variants = {
            name: spec
            for name, spec in shader_specs.items()
            if name.endswith("_MaterialPipeline_world_tube_line_color")
        }
        assert len(line_variants) == 1
        line_pipeline_variant, line_variant_spec = next(iter(line_variants.items()))
        assert line_variant_spec["artifact_role"] == "pipeline_variant"
        assert "surface_contract" not in line_variant_spec
        fragment_source_path = result.package_dir / line_variant_spec[
            "fragment_source_path"
        ]
        fragment_source = fragment_source_path.read_text(encoding="utf-8")
        assert "struct TerminStandardSurfaceV1" in fragment_source
        assert "evaluate_standard_surface" in fragment_source
        assert "Termin pass consumer" in fragment_source
    else:
        assert set(shader_specs) == {"DefaultLineShader", line_pipeline_variant}
        assert shader_specs[line_pipeline_variant]["artifact_role"] == "pipeline_variant"
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    requirements = manifest["pipeline_shader_requirements"]
    assert len(requirements) == 1
    assert requirements[0]["pipeline"] == "LinePipeline"
    assert requirements[0]["pipeline_uuid"] == pipeline_uuid
    requirement_names = {
        variant["name"] for variant in requirements[0]["variants"]
    }
    if use_standard_pbr:
        assert requirement_names == {line_pipeline_variant}
    else:
        assert requirement_names == {
            "DefaultLineShader",
            line_pipeline_variant,
        }
    assert all(
        variant["source_identity"].startswith("sha256:")
        for variant in requirements[0]["variants"]
    )
    assert validate_runtime_package(result.package_dir) == []
    assert not [diagnostic for diagnostic in result.diagnostics if diagnostic.level == "error"]


@full_runtime_package_exporter
def test_export_runtime_package_collects_non_color_skinned_pipeline_shader_usage(
    tmp_path: Path,
    fake_shader_compiler: Path,
) -> None:
    import termin.graphics
    from termin.bootstrap import bootstrap_player
    from termin.geombase import Mat44, Quat, Vec3
    from termin.materials import TcMaterial
    from termin.mesh.components import MeshComponent
    from termin.render_components import SkinnedMeshRenderer
    from termin.scene import TcScene
    from termin.skeleton import TcSkeleton
    from termin.skeleton_components import SkeletonController
    from termin.mesh import TcAttribType, TcDrawMode, TcMesh, TcVertexLayout

    bootstrap_player()

    project = tmp_path / "SkinnedDepthPipelineGame"
    project.mkdir()
    pipeline_uuid = "skinned-depth-pipeline-uuid"
    mesh_uuid = "skinned-depth-mesh-uuid"
    material_uuid = "skinned-depth-material-uuid"
    shader_uuid = "skinned-depth-shader-uuid"
    skeleton_uuid = "skinned-depth-skeleton-uuid"
    write_rig(project, skeleton_uuid)

    layout = TcVertexLayout()
    layout.add("position", 3, TcAttribType.FLOAT32, 0)
    layout.add("normal", 3, TcAttribType.FLOAT32, 1)
    layout.add("joints", 4, TcAttribType.FLOAT32, 4)
    layout.add("weights", 4, TcAttribType.FLOAT32, 5)
    vertices = np.array(
        [
            0.0,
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
            0.0,
            0.0,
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
            0.0,
            0.0,
            0.0,
            1.0,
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
            0.0,
            0.0,
        ],
        dtype=np.float32,
    )
    indices = np.array([0, 1, 2], dtype=np.uint32)
    mesh = TcMesh.from_interleaved(
        vertices,
        3,
        indices,
        layout,
        "Skinned Depth Triangle",
        mesh_uuid,
        TcDrawMode.TRIANGLES,
    )
    assert mesh.is_valid

    material = TcMaterial.create("Skinned Depth Material", material_uuid)
    assert material.is_valid
    phase = material.add_phase_from_sources(
        '[shader("vertex")] void main() {}\n',
        '[shader("fragment")] void main() {}\n',
        "",
        "SkinnedDepthShader",
        "opaque",
        0,
        shader_uuid=shader_uuid,
        language=termin.graphics.ShaderLanguage.SLANG.value,
        artifact_policy=termin.graphics.ShaderArtifactPolicy.REQUIRED.value,
    )
    assert phase is not None
    shader = termin.graphics.TcShader.from_uuid(shader_uuid)
    assert shader.is_valid
    shader.set_language(termin.graphics.ShaderLanguage.SLANG)
    shader.set_artifact_policy(termin.graphics.ShaderArtifactPolicy.REQUIRED)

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
        scene_data["uuid"] = "scene-uuid"
        components = scene_data["entities"][0]["components"]
        assert components[1]["data"]["mesh"]["kind"] == "tc_mesh"
        assert components[2]["data"]["material"]["kind"] == "tc_material"
        scene_data["render_mount"] = {
            "render_target_configs": [
                {
                    "name": "MainTarget",
                    "kind": "window",
                    "pipeline_uuid": pipeline_uuid,
                    "pipeline_name": "SkinnedDepthPipeline",
                    "enabled": True,
                }
            ],
        }
        _write_json(project / "Main.scene", scene_data)

        _write_json(
            project / "SkinnedDepthPipeline.pipeline",
            {
                "name": "SkinnedDepthPipeline",
                "passes": [
                    {
                        "type": "DepthPass",
                        "pass_name": "Depth",
                        "enabled": True,
                        "passthrough": False,
                        "viewport_name": "",
                        "data": {
                            "input_res": "empty_depth",
                            "output_res": "depth",
                            "camera_name": "",
                            "phase_mark": "opaque",
                            "depth_encoding": "linear",
                            "clear": True,
                        },
                    }
                ],
                "pipeline_specs": [],
            },
        )
        _write_json(project / "SkinnedDepthPipeline.pipeline.meta", {"uuid": pipeline_uuid})
    finally:
        scene.destroy()

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=fake_shader_compiler,
    )

    shader_specs = [
        json.loads(path.read_text(encoding="utf-8"))
        for path in (result.package_dir / "shaders").glob("*.shader.json")
    ]
    shader_names = {spec["name"] for spec in shader_specs}
    assert "SkinnedDepthShader" in shader_names
    skinned_depth_spec = next(
        (
            spec
            for spec in shader_specs
            if spec["name"].startswith("SkinnedDepthShader_Skinned_skinned_depth")
        ),
        None,
    )
    assert skinned_depth_spec is not None
    assert skinned_depth_spec["language"] == "slang"
    assert (
        result.package_dir / skinned_depth_spec["artifacts"]["vulkan"]["vertex"]
    ).read_bytes() == b"SPIRV"
    assert not [diagnostic for diagnostic in result.diagnostics if diagnostic.level == "error"]


@full_runtime_package_exporter
def test_export_runtime_package_reports_malformed_pipeline_meta(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "MalformedPipelineMetaGame"
    project.mkdir()
    pipeline_uuid = "pipeline-with-broken-meta"

    _write_json(
        project / "Main.scene",
        {
            "scene": {
                "uuid": "scene-uuid",
                "entities": [],
                "render_mount": {
                    "render_target_configs": [
                        {
                            "name": "XRStereoTarget",
                            "kind": "xr_stereo",
                            "pipeline_uuid": pipeline_uuid,
                            "pipeline_name": "VrPipeline",
                            "enabled": True,
                        }
                    ],
                },
            },
        },
    )
    _write_json(
        project / "VrPipeline.pipeline",
        {
            "name": "graph_pipeline",
            "nodes": [
                {"type": "RenderTargetInput", "node_type": "render_target_input"},
                {"type": "PipelineOutput", "node_type": "pipeline_output"},
            ],
            "connections": [
                {
                    "from_node": 0,
                    "from_socket": "color",
                    "to_node": 1,
                    "to_socket": "color",
                }
            ],
        },
    )
    (project / "VrPipeline.pipeline.meta").write_text("{", encoding="utf-8")

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "quest_openxr" / "MalformedPipelineMetaGame" / "package",
        shader_compiler=fake_shader_compiler,
    )

    assert (result.package_dir / "pipelines" / f"{pipeline_uuid}.pipeline-template").exists()
    assert any(
        diagnostic.path == "VrPipeline.pipeline.meta"
        and diagnostic.message.startswith("Runtime exporter failed to inspect pipeline metadata:")
        for diagnostic in result.diagnostics
    )




@full_runtime_package_exporter
def test_export_runtime_package_includes_project_texture_referenced_by_material(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    import termin.graphics
    from termin.image import write_png_rgba8_file
    from termin.materials import TcMaterial

    project = tmp_path / "TexturedMaterialGame"
    project.mkdir()
    material_uuid = "textured-material-uuid"
    shader_uuid = "textured-material-shader-uuid"
    texture_uuid = "textured-albedo-uuid"
    texture_path = project / "Textures" / "Albedo.png"
    texture_path.parent.mkdir()
    write_png_rgba8_file(texture_path, np.full((1, 1, 4), 255, dtype=np.uint8))
    _write_json(
        Path(f"{texture_path}.meta"),
        {"uuid": texture_uuid, "flip_x": True, "flip_y": False, "transpose": True},
    )

    material = TcMaterial.create("Textured Material", material_uuid)
    phase = material.add_phase_from_sources(
        "#version 450\nlayout(location=0) in vec3 in_position;\nvoid main(){gl_Position=vec4(in_position,1.0);}\n",
        "#version 450\nlayout(binding=0) uniform sampler2D u_albedo_texture;\n"
        "layout(location=0) out vec4 out_color;\nvoid main(){out_color=texture(u_albedo_texture,vec2(0.0));}\n",
        "",
        "TexturedMaterialShader",
        "opaque",
        0,
        shader_uuid=shader_uuid,
        language=termin.graphics.ShaderLanguage.GLSL.value,
    )
    assert phase is not None
    texture = termin.graphics.TcTexture.from_data(
        data=np.full((1, 1, 4), 255, dtype=np.uint8),
        width=1,
        height=1,
        channels=4,
        flip_x=True,
        flip_y=False,
        transpose=True,
        name="Albedo",
        uuid=texture_uuid,
    )
    assert texture.is_valid
    phase.set_texture("u_albedo_texture", texture)
    assert material.textures["u_albedo_texture"].uuid == texture_uuid

    _write_json(
        project / "Main.scene",
        {
            "uuid": "scene-uuid",
            "entities": [
                {
                    "uuid": "entity-uuid",
                    "components": [
                        {
                            "type": "MeshRenderer",
                            "data": {
                                "material": {
                                    "uuid": material_uuid,
                                    "name": "Textured Material",
                                    "type": "uuid",
                                    "kind": "tc_material",
                                }
                            },
                        }
                    ],
                }
            ],
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "desktop" / "TexturedMaterialGame" / "package",
        shader_compiler=fake_shader_compiler,
    )

    material_spec = json.loads(
        (result.package_dir / "materials" / f"{material_uuid}.tmat.json").read_text(encoding="utf-8")
    )
    texture_spec = json.loads(
        (result.package_dir / "textures" / f"{texture_uuid}.texture.json").read_text(encoding="utf-8")
    )
    manifest = json.loads(result.manifest_path.read_text(encoding="utf-8"))
    assert material_spec["textures"] == {
        "u_albedo_texture": {"kind": "asset", "uuid": texture_uuid, "name": "Albedo"}
    }
    assert texture_spec == {
        "uuid": texture_uuid,
        "name": "Albedo",
        "source_path": f"textures/{texture_uuid}.png",
        "import_settings": {
            "flip_x": True,
            "flip_y": False,
            "transpose": True,
            "filter": "linear",
            "mipmaps": False,
            "wrap": "clamp",
            "encoding": "srgb",
            "alpha_mode": "straight",
        },
    }
    assert (result.package_dir / "textures" / f"{texture_uuid}.png").read_bytes() == texture_path.read_bytes()
    assert {
        "type": "texture",
        "uuid": texture_uuid,
        "name": "Albedo",
        "path": f"textures/{texture_uuid}.texture.json",
    } in manifest["resources"]
    assert result.diagnostics == []


@full_runtime_package_exporter
def test_export_runtime_package_records_slang_shader_artifacts(tmp_path: Path) -> None:
    import termin.graphics
    from termin.materials import TcMaterial

    project = tmp_path / "SlangRuntimeGame"
    project.mkdir()
    material_uuid = "live-slang-material-uuid"
    shader_uuid = "live-slang-shader-uuid"

    material = TcMaterial.create("Live Slang Material", material_uuid)
    phase = material.add_phase_from_sources(
        "[shader(\"vertex\")] void main() {}\n",
        "[shader(\"fragment\")] void main() {}\n",
        "",
        "LiveSlangShader",
        "opaque",
        3,
        shader_uuid=shader_uuid,
        language=termin.graphics.ShaderLanguage.SLANG.value,
        artifact_policy=termin.graphics.ShaderArtifactPolicy.REQUIRED.value,
    )
    assert phase is not None

    shader = termin.graphics.TcShader.from_uuid(shader_uuid)
    assert shader.is_valid
    shader.set_language(termin.graphics.ShaderLanguage.SLANG)
    shader.set_artifact_policy(termin.graphics.ShaderArtifactPolicy.REQUIRED)

    _write_json(
        project / "Main.scene",
        {
            "uuid": "scene-uuid",
            "entities": [
                {
                    "uuid": "entity-uuid",
                    "components": [
                        {
                            "type": "MeshRenderer",
                            "data": {
                                "material": {
                                    "uuid": material_uuid,
                                    "name": "Live Slang Material",
                                    "type": "uuid",
                                    "kind": "tc_material",
                                },
                            },
                        }
                    ],
                }
            ],
        },
    )

    result = export_runtime_package(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "package",
        shader_compiler=_write_target_marking_shader_compiler(tmp_path),
    )

    shader_data = json.loads((result.package_dir / "shaders" / f"{shader_uuid}.shader.json").read_text(encoding="utf-8"))
    assert shader_data["uuid"] == shader_uuid
    assert shader_data["language"] == "slang"
    assert shader_data["vertex_source_path"] == f"shaders/vulkan/{shader_uuid}.vert.slang"
    assert shader_data["fragment_source_path"] == f"shaders/vulkan/{shader_uuid}.frag.slang"
    assert shader_data["artifacts"] == {
        "vulkan": {
            "vertex": f"shaders/vulkan/{shader_uuid}.vert.spv",
            "fragment": f"shaders/vulkan/{shader_uuid}.frag.spv",
        },
        "opengl": {
            "vertex": f"shaders/opengl/{shader_uuid}.vert.glsl",
            "fragment": f"shaders/opengl/{shader_uuid}.frag.glsl",
        },
        "d3d11": {
            "vertex": f"shaders/d3d11/{shader_uuid}.vs.cso",
            "fragment": f"shaders/d3d11/{shader_uuid}.ps.cso",
        },
    }
    assert (result.package_dir / "shaders" / "vulkan" / f"{shader_uuid}.vert.spv").read_bytes() == b"ARTIFACT-vulkan"
    assert (result.package_dir / "shaders" / "opengl" / f"{shader_uuid}.frag.glsl").read_bytes() == b"ARTIFACT-opengl"
    assert (result.package_dir / "shaders" / "d3d11" / f"{shader_uuid}.ps.cso").read_bytes() == b"ARTIFACT-d3d11"
    calls = [
        json.loads(line)
        for line in (tmp_path / "target_shaderc_calls.jsonl").read_text(encoding="utf-8").splitlines()
    ]
    assert {call[call.index("--target") + 1] for call in calls} == {"vulkan", "opengl", "d3d11"}
    assert all("--layout-scheme" not in call for call in calls)
    assert result.diagnostics == []
