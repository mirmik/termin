from __future__ import annotations

import json
from pathlib import Path

import pytest

from termin.default_assets.render.pipeline_plugin import PipelineImportPlugin
from termin.default_assets.resource_manager import DefaultResourceManager


def _write_graph_pipeline(path: Path, uuid: str) -> None:
    path.write_text(
        json.dumps({"uuid": uuid, "nodes": [], "connections": []}),
        encoding="utf-8",
    )


def test_pipeline_preload_uses_embedded_uuid_before_lazy_registration(tmp_path: Path) -> None:
    pipeline_path = tmp_path / "post.pipeline"
    _write_graph_pipeline(pipeline_path, "pipeline-uuid")

    result = PipelineImportPlugin().preload(str(pipeline_path))

    assert result is not None
    assert result.uuid == "pipeline-uuid"

    manager = DefaultResourceManager()
    try:
        manager.register_file(result)
        asset = manager.get_pipeline_asset("post")
        assert asset is not None
        assert asset.uuid == "pipeline-uuid"
        assert manager.get_runtime_asset_by_uuid("pipeline", "pipeline-uuid") is asset
        assert not asset.is_loaded
    finally:
        manager.clear_runtime_state()


@pytest.mark.parametrize(("group", "field"), [("nodes", "params"), ("passes", "data")])
def test_pipeline_collects_cold_material_by_uuid_and_refreshes_metadata(tmp_path, group, field):
    from termin.default_assets.render.material_plugin import MaterialImportPlugin
    from termin.engine import ResourceSet

    manager = DefaultResourceManager()
    path = tmp_path / "post.pipeline"
    plugin = PipelineImportPlugin()

    def scan(uuid):
        ref = {"uuid": uuid, "name": "other"}
        entry = {"type": "MaterialPass", field: {"material": ref}}
        path.write_text(json.dumps({"uuid": "post-uuid", group: [entry, entry]}))
        return plugin.preload(str(path))

    try:
        for name in ("effect", "other"):
            material = tmp_path / f"{name}.material"
            material.write_text(json.dumps({"uuid": f"{name}-uuid"}))
            manager.register_file(MaterialImportPlugin().preload(str(material)))
        manager.register_file(scan("effect-uuid"))
        asset = manager.get_pipeline_asset("post")
        path.unlink()
        roots = ResourceSet()
        asset.collect_materials(manager, roots)
        effect = manager.get_material_asset("effect")
        assert len(roots) == 1 and effect.cached_data in roots
        assert not effect.is_loaded and not asset.is_loaded
        assert manager.reload_file(scan("missing-uuid"))
        with pytest.raises(RuntimeError, match="missing-uuid"):
            asset.collect_materials(manager, roots)
    finally:
        manager.clear_runtime_state()


def test_pipeline_preload_rejects_mismatched_or_missing_identity(tmp_path: Path) -> None:
    pipeline_path = tmp_path / "post.pipeline"
    plugin = PipelineImportPlugin()

    _write_graph_pipeline(pipeline_path, "embedded-uuid")
    pipeline_path.with_suffix(".pipeline.meta").write_text(
        '{"uuid": "sidecar-uuid"}',
        encoding="utf-8",
    )
    assert plugin.preload(str(pipeline_path)) is None

    pipeline_path.with_suffix(".pipeline.meta").unlink()
    pipeline_path.write_text('{"nodes": [], "connections": []}', encoding="utf-8")
    assert plugin.preload(str(pipeline_path)) is None


def test_pipeline_graph_reload_compiles_new_pipeline_with_stable_uuid(tmp_path: Path) -> None:
    pipeline_path = tmp_path / "post.pipeline"
    _write_graph_pipeline(pipeline_path, "pipeline-uuid")
    plugin = PipelineImportPlugin()
    initial_result = plugin.preload(str(pipeline_path))
    assert initial_result is not None

    manager = DefaultResourceManager()
    try:
        manager.register_file(initial_result)
        asset = manager.get_pipeline_asset("post")
        assert asset is not None
        initial_pipeline = asset.pipeline
        assert initial_pipeline is not None
        initial_resource = asset.canonical_resource
        assert initial_resource is not None
        assert initial_resource.uuid == "pipeline-uuid"
        initial_resource_version = initial_resource.version

        _write_graph_pipeline(pipeline_path, "pipeline-uuid")
        reload_result = plugin.preload(str(pipeline_path))
        assert reload_result is not None
        assert manager.reload_file(reload_result)

        assert asset.uuid == "pipeline-uuid"
        assert asset.version == 1
        assert asset.cached_data.uuid == "pipeline-uuid"
        assert asset.cached_data.version > initial_resource_version
        replacement_instance = asset.pipeline
        assert replacement_instance is not initial_pipeline
        assert replacement_instance.pipeline_template.uuid == "pipeline-uuid"
        assert replacement_instance.pipeline_template.version == asset.cached_data.version
        initial_pipeline.destroy()
        replacement_instance.destroy()
    finally:
        manager.clear_runtime_state()


def test_pipeline_reload_keeps_live_resource_on_failure_and_commits_atomically(tmp_path: Path) -> None:
    pipeline_path = tmp_path / "post.pipeline"
    _write_graph_pipeline(pipeline_path, "pipeline-uuid")
    plugin = PipelineImportPlugin()
    result = plugin.preload(str(pipeline_path))
    assert result is not None
    manager = DefaultResourceManager()
    try:
        manager.register_file(result)
        asset = manager.get_pipeline_asset("post")
        assert asset is not None
        assert asset.ensure_loaded()
        resource = asset.cached_data
        live_version = resource.version

        pipeline_path.write_text("not json", encoding="utf-8")
        assert not asset.reload()
        assert asset.cached_data is resource
        assert resource.version == live_version
        assert asset.version == 0

        pipeline_path.write_text(
            json.dumps(
                {
                    "uuid": "pipeline-uuid",
                    "passes": [],
                    "pipeline_specs": [
                        {"resource": "scene-fbo", "resource_type": "external"}
                    ],
                    "resource_views": {
                        "scene-color": {
                            "parent": "scene-fbo",
                            "attachment": "colour",
                        }
                    },
                }
            ),
            encoding="utf-8",
        )
        assert not asset.reload()
        assert asset.cached_data is resource
        assert resource.version == live_version
        assert asset.version == 0

        pipeline_path.write_text(
            json.dumps(
                {
                    "uuid": "pipeline-uuid",
                    "passes": [],
                    "resource_views": {
                        "orphan.color": {
                            "parent": "missing-parent",
                            "attachment": "color",
                        }
                    },
                }
            ),
            encoding="utf-8",
        )
        assert not asset.reload()
        assert asset.cached_data is resource
        assert resource.version == live_version
        assert asset.version == 0

        pipeline_path.write_text(
            json.dumps({"uuid": "pipeline-uuid", "passes": []}),
            encoding="utf-8",
        )
        assert asset.reload()
        assert asset.cached_data is resource
        assert resource.version > live_version
        assert asset.source_format == "pass-list"
        assert asset.version == 1
    finally:
        manager.clear_runtime_state()


def test_pipeline_rejects_mixed_or_unknown_authored_format(tmp_path: Path) -> None:
    pipeline_path = tmp_path / "post.pipeline"
    _write_graph_pipeline(pipeline_path, "pipeline-uuid")
    plugin = PipelineImportPlugin()
    result = plugin.preload(str(pipeline_path))
    assert result is not None
    manager = DefaultResourceManager()
    try:
        manager.register_file(result)
        asset = manager.get_pipeline_asset("post")
        assert asset is not None
        assert asset.ensure_loaded()
        version = asset.cached_data.version

        pipeline_path.write_text(
            json.dumps({"uuid": "pipeline-uuid", "passes": [], "nodes": []}),
            encoding="utf-8",
        )
        assert not asset.reload()
        assert asset.cached_data.version == version

        pipeline_path.write_text(json.dumps({"uuid": "pipeline-uuid"}), encoding="utf-8")
        assert not asset.reload()
        assert asset.cached_data.version == version
    finally:
        manager.clear_runtime_state()


@pytest.mark.parametrize("kind,field,value", [
    ("TonemapPass", "exposure", 0.5),
    ("ColorGradingPass", "exposure_ev", -1.0),
])
def test_pipeline_preserves_authored_pass_type_and_exposure(tmp_path, kind, field, value):
    from termin.bootstrap import bootstrap_player, shutdown_player

    method = 1
    bootstrap_player()
    path = tmp_path / "legacy.pipeline"
    path.write_text(json.dumps({
        "uuid": f"authored-type-{kind}",
        "nodes": [
            {"type": "FBO", "node_type": "resource", "name": "hdr"},
            {"type": kind, "name": "Snow", "params": {field: value, "method": method}},
            {"type": "PipelineOutput", "node_type": "pipeline_output"},
        ],
        "connections": [
            {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
            {"from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "color"},
        ],
    }))
    manager = DefaultResourceManager()
    try:
        manager.register_file(PipelineImportPlugin().preload(str(path)))
        asset = manager.get_pipeline_asset("legacy")
        assert asset.ensure_loaded()
        desc = next(p for p in asset.canonical_resource.passes if p["name"] == "Snow")
        assert desc["type"] == kind
        assert json.loads(desc["parameters"])[field] == value
        pipeline = asset.pipeline
        try:
            restored = next(p for p in pipeline.serialize()["passes"] if p["pass_name"] == "Snow")
            assert restored["type"] == kind
            assert restored["data"]["method"] == method
            assert restored["data"][field] == value
        finally:
            pipeline.destroy()
    finally:
        manager.clear_runtime_state()
        shutdown_player()


@pytest.mark.parametrize("prefix", ["", "Multiview"])
@pytest.mark.parametrize("name,params", [
    ("Tonemap", {"exposure": 4}),
    ("ColorGrading", {
        "exposure_ev": -2, "temperature": 0.25, "tint": -0.5,
        "lift": [0.125, 0, 0.25], "gamma": [1, 2, 1], "gain": [1, 1, 0.5],
        "contrast": 1.25, "saturation": 0.5, "lut_weight": 0.75,
        "lut": "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n",
    }),
])
def test_pass_list_preserves_type_default_curve_and_parameters(prefix, name, params):
    from termin.bootstrap import bootstrap_player, shutdown_player
    from termin.render_framework import RenderPipeline

    bootstrap_player()
    manager = DefaultResourceManager()
    original = {"type": f"{prefix}{name}Pass", "data": dict(params)}
    try:
        pipeline = RenderPipeline.deserialize({"passes": [original]}, manager)
        try:
            restored, = pipeline.serialize()["passes"]
            assert restored["type"] == f"{prefix}{name}Pass"
            assert restored["pass_name"] == f"{prefix}{name}"
            assert restored["data"]["method"] == 0
            for key, value in params.items():
                assert restored["data"][key] == value
            assert original["data"] == params
        finally:
            pipeline.destroy()
    finally:
        manager.clear_runtime_state()
        shutdown_player()


def test_pass_list_resource_instantiates_independent_execution_passes(tmp_path: Path) -> None:
    from termin.bootstrap import bootstrap_player, shutdown_player

    bootstrap_player()
    pipeline_path = tmp_path / "debug.pipeline"
    pipeline_path.write_text(
        json.dumps(
            {
                "uuid": "debug-pipeline-uuid",
                "passes": [
                    {
                        "type": "MissingDebugPass",
                        "pass_name": "debug",
                        "data": {"value": 7},
                    }
                ],
                "pipeline_specs": [],
            }
        ),
        encoding="utf-8",
    )
    plugin = PipelineImportPlugin()
    result = plugin.preload(str(pipeline_path))
    assert result is not None
    manager = DefaultResourceManager()
    try:
        manager.register_file(result)
        asset = manager.get_pipeline_asset("debug")
        assert asset is not None
        first = asset.pipeline
        second = asset.pipeline
        assert first is not None and second is not None
        assert first is not second
        assert first.pass_count == second.pass_count == 1
        assert first.pipeline_template.uuid == "debug-pipeline-uuid"
        assert second.pipeline_template.uuid == "debug-pipeline-uuid"
        first.destroy()
        second.destroy()
    finally:
        manager.clear_runtime_state()
        shutdown_player()


def test_graph_and_its_lowered_pass_list_publish_equivalent_descriptors(tmp_path: Path) -> None:
    from termin.bootstrap import bootstrap_player, shutdown_player
    from termin.render_framework import compile_graph_from_json

    bootstrap_player()
    graph_data = {
        "uuid": "graph-equivalence-uuid",
        "name": "Equivalent",
        "execution_model": "xr_multiview",
        "nodes": [
            {"type": "RenderTargetInput", "node_type": "render_target_input", "x": 10, "y": 10},
            {"type": "FBO Split", "node_type": "fbo_split", "x": 160, "y": 10},
            {"type": "FBO Join", "node_type": "fbo_join", "name": "Joined", "x": 310, "y": 10},
            {
                "type": "FBO Join",
                "node_type": "fbo_join",
                "name": "JoinedParallel",
                "x": 310,
                "y": 160,
            },
            {"type": "PipelineOutput", "node_type": "pipeline_output", "x": 460, "y": 10},
        ],
        "connections": [
            {"from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo"},
            {"from_node": 1, "from_socket": "color", "to_node": 2, "to_socket": "color"},
            {"from_node": 1, "from_socket": "depth", "to_node": 2, "to_socket": "depth"},
            {"from_node": 1, "from_socket": "color", "to_node": 3, "to_socket": "color"},
            {"from_node": 1, "from_socket": "depth", "to_node": 3, "to_socket": "depth"},
            {"from_node": 2, "from_socket": "fbo", "to_node": 4, "to_socket": "color"},
        ],
        "viewport_frames": [
            {
                "viewport_name": "main",
                "x": 0,
                "y": 0,
                "width": 600,
                "height": 300,
                "target_width": 1920,
                "target_height": 1080,
            }
        ],
    }
    graph_path = tmp_path / "graph.pipeline"
    graph_path.write_text(json.dumps(graph_data), encoding="utf-8")

    lowered_pipeline = compile_graph_from_json(json.dumps(graph_data))
    try:
        pass_list_data = lowered_pipeline.serialize()
        pass_list_data["execution_model"] = graph_data["execution_model"]
    finally:
        lowered_pipeline.destroy()
    pass_list_data["uuid"] = "pass-list-equivalence-uuid"
    pass_list_data["targets"] = [
        {
            "viewport_name": "main",
            "export_name": pass_list_data["targets"][0]["export_name"],
            "color_content": pass_list_data["targets"][0]["color_content"],
            "width": 1920,
            "height": 1080,
        }
    ]
    pass_list_path = tmp_path / "pass-list.pipeline"
    pass_list_path.write_text(json.dumps(pass_list_data), encoding="utf-8")

    plugin = PipelineImportPlugin()
    manager = DefaultResourceManager()
    try:
        for path in (graph_path, pass_list_path):
            result = plugin.preload(str(path))
            assert result is not None
            manager.register_file(result)
        graph_resource = manager.get_pipeline_asset("graph").canonical_resource
        pass_list_resource = manager.get_pipeline_asset("pass-list").canonical_resource
        assert graph_resource.execution_model == "xr_multiview"
        assert pass_list_resource.execution_model == "xr_multiview"
        assert graph_resource.passes == pass_list_resource.passes
        assert graph_resource.resources == pass_list_resource.resources
        def dependency_key(item):
            return item["pass_index"], item["resource"], item["access"]

        assert sorted(map(dependency_key, graph_resource.dependencies)) == sorted(
            map(dependency_key, pass_list_resource.dependencies)
        )
        assert graph_resource.targets == pass_list_resource.targets
        assert graph_resource.resource_views == pass_list_resource.resource_views
        assert graph_resource.fbo_compositions == pass_list_resource.fbo_compositions
        assert graph_resource.fbo_compositions["Joined"] == {
            "color": "RT_COLOR.color",
            "depth": "RT_COLOR.depth",
        }
        assert graph_resource.fbo_compositions["JoinedParallel"] == {
            "color": "RT_COLOR.color",
            "depth": "RT_COLOR.depth",
        }
        graph_instance = manager.get_pipeline("graph")
        pass_list_instance = manager.get_pipeline("pass-list")
        try:
            graph_recipe = graph_instance.serialize()
            pass_list_recipe = pass_list_instance.serialize()
            assert graph_recipe["resource_views"] == pass_list_recipe["resource_views"]
            assert graph_recipe["fbo_compositions"] == pass_list_recipe["fbo_compositions"]
            assert graph_recipe["fbo_compositions"]["Joined"] == {
                "color": "RT_COLOR.color",
                "depth": "RT_COLOR.depth",
            }
        finally:
            graph_instance.destroy()
            pass_list_instance.destroy()
    finally:
        manager.clear_runtime_state()
        shutdown_player()


def test_resource_scale_survives_graph_lowering(tmp_path: Path) -> None:
    """A supersampled attachment must track the viewport through the pass-list boundary."""
    from termin.bootstrap import bootstrap_player, shutdown_player

    bootstrap_player()
    path = tmp_path / "supersampled.pipeline"
    graph = {
        "uuid": "supersampled-attachment",
        "nodes": [
            {"type": "FBO", "node_type": "resource", "name": "detail", "params": {"scale": 2.0}},
            {"type": "ColorPass", "params": {"phase_mark": "opaque"}},
            {"type": "PipelineOutput", "node_type": "pipeline_output"},
        ],
        "connections": [
            {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
            {"from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "color"},
        ],
    }
    path.write_text(json.dumps(graph), encoding="utf-8")
    manager = DefaultResourceManager()
    try:
        result = PipelineImportPlugin().preload(str(path))
        assert result is not None
        manager.register_file(result)
        resource = manager.get_pipeline_asset("supersampled").canonical_resource
        detail = next(item for item in resource.resources if item["name"] == "detail")
        assert detail["scale"] == 2.0
        # A graph without viewport frames still exports its PipelineOutput.
        target, = resource.targets
        assert target["viewport_name"] is None
        assert target["export_name"]
    finally:
        manager.clear_runtime_state()
        shutdown_player()


def test_color_overlay_after_postprocess_keeps_composed_input(tmp_path: Path) -> None:
    """A ColorPass input spec must not allocate over a generated FBO recipe."""
    from termin.bootstrap import bootstrap_player, shutdown_player

    bootstrap_player()
    path = tmp_path / "overlay.pipeline"
    path.write_text(json.dumps({
        "uuid": "postprocess-overlay-regression",
        "nodes": [
            {"type": "FBO", "params": {"samples": "1"}},
            {"type": "ColorPass", "params": {"phase_mark": "opaque"}},
            {"type": "BloomPass"},
            {"type": "FBO", "params": {"samples": "1"}},
            {"type": "ColorPass", "params": {"phase_mark": "ui"}},
            {"type": "PipelineOutput", "node_type": "pipeline_output"},
        ],
        "connections": [
            {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
            {"from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "input_res"},
            {"from_node": 3, "from_socket": "fbo", "to_node": 2, "to_socket": "output_res_target"},
            {"from_node": 2, "from_socket": "output_res", "to_node": 4, "to_socket": "input_res"},
            {"from_node": 4, "from_socket": "output_res", "to_node": 5, "to_socket": "color"},
        ],
    }), encoding="utf-8")
    manager = DefaultResourceManager()
    try:
        result = PipelineImportPlugin().preload(str(path))
        assert result is not None
        manager.register_file(result)
        asset = manager.get_pipeline_asset("overlay")
        assert asset.ensure_loaded()
        resource = asset.canonical_resource
        assert "BloomPass_2_output_res" in resource.fbo_compositions
        assert all(item["name"] != "BloomPass_2_output_res" for item in resource.resources)
        instance = asset.pipeline
        try:
            assert instance.serialize()["fbo_compositions"] == resource.fbo_compositions
        finally:
            instance.destroy()
    finally:
        manager.clear_runtime_state()
        shutdown_player()
