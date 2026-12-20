from pathlib import Path
import gc

import pytest


def _shader_source(
    color_expr: str,
    property_source: str = "",
    *,
    include_shadow_phase: bool = False,
) -> str:
    shadow_phase = """
@phase shadow
@priority 10
@stage vertex
[shader("vertex")]
float4 main(float3 position : POSITION) : SV_Position
{
    return float4(position, 1.0);
}
@endstage
@stage fragment
[shader("fragment")]
float4 main() : SV_Target0
{
    return float4(1.0);
}
@endstage
@endphase
""" if include_shadow_phase else ""
    return f"""@program HotReload
@language slang
{property_source}

@phase opaque
@priority 0

@stage vertex
struct VertexInput
{{
    float3 position : POSITION;
}};

struct VertexOutput
{{
    float4 position : SV_Position;
}};

[shader("vertex")]
VertexOutput main(VertexInput input)
{{
    VertexOutput output;
    output.position = float4(input.position, 1.0);
    return output;
}}
@endstage

@stage fragment
struct FragmentInput
{{
    float4 screen_pos : SV_Position;
}};

struct FragmentOutput
{{
    float4 color : SV_Target0;
}};

[shader("fragment")]
FragmentOutput main(FragmentInput input)
{{
    FragmentOutput output;
    output.color = {color_expr};
    return output;
}}
@endstage
@endphase
{shadow_phase}
"""


def test_shared_phase_settings_survive_material_and_shader_reload(tmp_path: Path) -> None:
    import json
    from uuid import uuid4

    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.shader_asset import ShaderAsset, update_material_shader
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.materials import SurfaceContractRegistry, create_material_from_parsed, parse_shader_text
    from termin.stdlib import stdlib_root

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    assert SurfaceContractRegistry.register_builtins()
    source = (stdlib_root() / "shaders" / "CookTorrancePBR.shader").read_text(encoding="utf-8")
    direct = create_material_from_parsed(parse_shader_text(source))
    surface = direct.get_phase(1)
    assert surface.phase_mark == "opaque"
    assert not surface.state.blend and surface.state.depth_write
    surface.set_available_marks(["transparent", "opaque"])
    surface.set_phase_mark("transparent")
    assert surface.state.blend and not surface.state.depth_write
    assert surface.priority == 1000
    surface.set_available_marks(["opaque", "transparent"])
    surface.set_phase_mark("opaque")
    assert not surface.state.blend and surface.state.depth_write
    assert surface.priority == 0

    plugin = ShaderImportPlugin()
    shader_uuid = str(uuid4())
    shader_path = tmp_path / "CookTorrancePBR.shader"
    shader_path.write_text(source, encoding="utf-8")
    shader_path.with_suffix(".shader.meta").write_text(json.dumps({"uuid": shader_uuid}), encoding="utf-8")
    rm.register_file(plugin.preload(str(shader_path)))
    material_path = tmp_path / "Glass.material"
    payload = {
        "uuid": str(uuid4()), "shader": "CookTorrancePBR", "shader_uuid": shader_uuid,
        "phase_marks": ["", "transparent"],
    }
    material_path.write_text(json.dumps(payload), encoding="utf-8")
    asset = MaterialAsset.from_file(material_path, name="Glass")
    rm.register_material_asset("Glass", asset)
    material = asset.material
    shadow, surface = material.get_phase(0), material.get_phase(1)
    assert shadow.available_marks == ["shadow"]
    assert surface.available_marks == ["opaque", "transparent"]
    assert surface.phase_mark == "transparent"
    assert surface.state.blend and not surface.state.depth_write
    assert surface.priority == 1000
    version = material.version
    with pytest.raises(ValueError):
        shadow.set_phase_mark("transparent")
    assert material.version == version
    assert asset.save_to_file()
    assert json.loads(material_path.read_text(encoding="utf-8"))["phase_marks"] == ["", "transparent"]
    surface.set_phase_mark("opaque")
    assert not surface.state.blend and surface.state.depth_write
    assert surface.priority == 0
    assert asset.reload()
    assert surface.phase_mark == "transparent" and surface.state.blend
    before = material.read()
    changed = source.replace("@settings transparent", "@settings transparent\n@priority 0")
    shader_path.write_text(changed.replace("@glCull true", "@glCull false", 1), encoding="utf-8")
    rm.reload_file(plugin.preload(str(shader_path)))
    assert surface.phase_mark == "transparent"
    assert surface.priority == 0 and not surface.state.cull
    assert before.get_phase(1).priority == 1000 and before.get_phase(1).state.cull
    surface.set_phase_mark("opaque")
    assert asset.save_to_file()
    assert "phase_marks" not in json.loads(material_path.read_text(encoding="utf-8"))
    material_path.write_text(json.dumps(dict(payload, phase_marks=["transparent", ""])), encoding="utf-8")
    version = material.version
    assert not asset.reload()
    assert material.version == version and shadow.phase_mark == "shadow"

    surface.set_phase_mark("transparent")
    other = ShaderAsset.from_program(parse_shader_text(source), uuid=str(uuid4()))
    update_material_shader(material, other.program, "Other", other.uuid)
    assert surface.phase_mark == "opaque" and not surface.state.blend
    surface.set_phase_mark("transparent")
    assert surface.priority == 1000 and surface.state.cull
    DefaultResourceManager._reset_for_testing()


def test_shader_runtime_reload_updates_existing_phase_tc_shader(tmp_path: Path) -> None:
    import termin.graphics
    from termin.default_assets.render.shader_asset import make_phase_uuid
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    plugin = ShaderImportPlugin()

    shader_path = tmp_path / "HotReload.shader"
    shader_path.write_text(_shader_source("float4(1.0, 0.0, 0.0, 1.0)"), encoding="utf-8")
    shader_path.with_suffix(".shader.meta").write_text(
        '{"uuid": "hot-reload-shader"}\n',
        encoding="utf-8",
    )

    result = plugin.preload(str(shader_path))
    assert result is not None
    rm.register_file(result)
    program = rm.get_shader("HotReload")
    assert program is not None
    assert program.uuid == "hot-reload-shader"
    old_program_version = program.version
    before_reload = program.pinned()
    before_phase = before_reload.find_phase("opaque")["shader"]

    from termin.default_assets.render.material_asset import MaterialAsset

    material_path = tmp_path / "HotReload.material"
    material_path.write_text(
        '{"uuid": "hot-reload-material", "shader": "HotReload", '
        '"shader_uuid": "hot-reload-shader"}\n',
        encoding="utf-8",
    )
    material_asset = MaterialAsset.from_file(material_path, name="HotReloadMaterial")
    rm.register_material_asset("HotReloadMaterial", material_asset)
    material = material_asset.material
    assert material is not None
    assert material.shader_program_version == old_program_version

    phase_uuid = make_phase_uuid("hot-reload-shader", "opaque")
    tc_shader = termin.graphics.TcShader.from_uuid(phase_uuid)
    assert tc_shader.is_valid
    old_version = tc_shader.version
    old_hash = tc_shader.source_hash
    assert "float4(1.0, 0.0, 0.0, 1.0)" in tc_shader.fragment_source

    shader_path.write_text(_shader_source("float4(0.0, 1.0, 0.0, 1.0)"), encoding="utf-8")
    reload_result = plugin.preload(str(shader_path))
    assert reload_result is not None
    rm.reload_file(reload_result)

    reloaded = termin.graphics.TcShader.from_uuid(phase_uuid)
    assert reloaded.is_valid
    assert reloaded.uuid == phase_uuid
    assert reloaded.version > old_version
    assert reloaded.source_hash != old_hash
    assert "float4(0.0, 1.0, 0.0, 1.0)" in reloaded.fragment_source
    assert tc_shader.version == reloaded.version == old_version + 1
    assert before_reload.version == old_program_version
    assert before_reload.phases[0]["shader"].source_hash == old_hash
    assert before_phase.source_hash == old_hash
    assert before_phase.version == old_version
    assert before_phase.is_pinned
    assert "float4(1.0, 0.0, 0.0, 1.0)" in before_phase.fragment_source
    assert program.find_phase("opaque")["shader"].source_hash == reloaded.source_hash
    same_program = rm.get_shader("HotReload")
    assert same_program is not None
    assert same_program.uuid == program.uuid
    assert same_program.version > old_program_version
    assert rm.get_shader_asset("HotReload").program.uuid == program.uuid
    assert material.shader_program_version == same_program.version

    shader_path.write_text(
        _shader_source(
            "float4(0.0, 0.0, material.u_factor, 1.0)",
            "@property Float u_factor = 0.25",
        ),
        encoding="utf-8",
    )
    interface_result = plugin.preload(str(shader_path))
    assert interface_result is not None
    rm.reload_file(interface_result)
    after_interface_change = rm.get_shader("HotReload")
    assert after_interface_change is not None
    assert material.shader_program_version == after_interface_change.version
    assert material.default_phase().uniforms["u_factor"] == 0.25
    assert before_reload.properties == []
    assert before_phase.contract == before_reload.find_phase("opaque")["shader"].contract
    assert before_phase.material_ubo_entry_count == 0
    assert after_interface_change.find_phase("opaque")["shader"].material_ubo_entry_count == 1

    shader_path.write_text(
        _shader_source(
            "float4(0.0, 0.0, material.u_factor, 1.0)",
            "@property Float u_factor = 0.25",
            include_shadow_phase=True,
        ),
        encoding="utf-8",
    )
    phase_add_result = plugin.preload(str(shader_path))
    assert phase_add_result is not None
    rm.reload_file(phase_add_result)
    with_shadow = rm.get_shader("HotReload")
    assert with_shadow is not None
    shadow_uuid = make_phase_uuid("hot-reload-shader", "shadow")
    assert with_shadow.find_phase("shadow")["shader"].uuid == shadow_uuid
    shadow_shader = termin.graphics.TcShader.from_uuid(shadow_uuid)
    assert shadow_shader.is_valid
    previous = material.read()
    with_shadow_version = with_shadow.version
    retained_shadow = next(p for p in previous.phases if p.phase_mark == "shadow")

    shader_path.write_text(
        _shader_source(
            "float4(0.0, 0.0, material.u_factor, 1.0)",
            "@property Float u_factor = 0.25",
        ),
        encoding="utf-8",
    )
    phase_remove_result = plugin.preload(str(shader_path))
    assert phase_remove_result is not None
    rm.reload_file(phase_remove_result)
    without_shadow = rm.get_shader("HotReload")
    assert without_shadow is not None
    assert without_shadow.find_phase("shadow") is None
    assert shadow_shader.is_valid
    assert material.version == previous.version + 1
    assert all(p.phase_mark != "shadow" for p in material.read_phases())
    assert retained_shadow.shader.uuid == shadow_uuid
    assert previous.shader_program_version == with_shadow_version

    published_version = without_shadow.version
    published_hash = termin.graphics.TcShader.from_uuid(phase_uuid).source_hash
    shader_path.write_text("@program Broken\n@language slang\n", encoding="utf-8")
    failed_result = plugin.preload(str(shader_path))
    assert failed_result is not None
    rm.reload_file(failed_result)

    after_failure = rm.get_shader("HotReload")
    assert after_failure is not None
    assert after_failure.version == published_version
    assert termin.graphics.TcShader.from_uuid(phase_uuid).source_hash == published_hash


def test_shader_import_discards_all_phases_on_late_failure() -> None:
    from termin.default_assets.render.shader_asset import ShaderAsset, make_phase_uuid
    from termin.graphics import TcShader
    from termin.materials import parse_shader_text

    original = _shader_source("float4(0.0)")
    asset = ShaderAsset.from_program(parse_shader_text(original), uuid="shader-late-rejection")
    previous = asset.program.pinned()
    live = TcShader.from_uuid(make_phase_uuid(asset.uuid, "opaque"))
    old_shader = previous.phases[0]["shader"]
    # Bypass the importer's early stage-pair check. The native parser must
    # discard the already prepared opaque edit when it reaches the bad phase.
    broken = _shader_source(
        "float4(0.5)", "@property Float u_new = 1.0", include_shadow_phase=True
    )
    broken = broken[:broken.rindex("@stage fragment")] + "@endphase\n"
    assert not asset.publish_import_ir(parse_shader_text(broken))
    assert asset.program.version == previous.version
    assert asset.program.properties == previous.properties
    assert asset.program.find_phase("shadow") is None
    assert not TcShader.from_uuid(make_phase_uuid(asset.uuid, "shadow")).is_valid
    assert live.version == old_shader.version
    assert live.source_hash == old_shader.source_hash
    assert live.contract == old_shader.contract
    recovered = parse_shader_text(_shader_source("float4(0.75)", include_shadow_phase=True))
    assert asset.publish_import_ir(recovered)
    assert asset.program.version == previous.version + 1
    assert asset.program.find_phase("shadow") is not None
    assert "float4(0.0)" in old_shader.fragment_source
    assert "float4(0.75)" in live.fragment_source


def test_stale_shader_import_cannot_replace_newer_program_or_phase() -> None:
    from termin.default_assets.render.shader_asset import ShaderAsset, make_phase_uuid
    from termin.graphics import TcShader
    from termin.materials import configure_shader_from_parsed, parse_shader_text

    asset = ShaderAsset.from_program(
        parse_shader_text(_shader_source("float4(0.0)")), uuid="shader-import-compare-version"
    )
    program = asset.program
    expected = program.version
    candidate = parse_shader_text(_shader_source("float4(0.25)"))
    assert asset.publish_import_ir(parse_shader_text(_shader_source("float4(0.75)")))
    winner = program.pinned()
    with pytest.raises(RuntimeError):
        configure_shader_from_parsed(program, expected, candidate, name="Loser")
    assert program.version == winner.version
    assert program.name == winner.name
    live = TcShader.from_uuid(make_phase_uuid(asset.uuid, "opaque"))
    assert live.version == winner.phases[0]["shader"].version
    assert "float4(0.75)" in live.fragment_source

    asset.unpublish()
    replacement = ShaderAsset.from_program(candidate, uuid=program.uuid)
    assert replacement.program.version == expected
    with pytest.raises(RuntimeError):
        configure_shader_from_parsed(program, program.version, candidate, name="Retired")
    assert replacement.program.version == expected
    assert replacement.program.name == "HotReload"
    assert "float4(0.75)" in winner.phases[0]["shader"].fragment_source


def test_shader_import_checks_version_from_before_file_read(tmp_path, monkeypatch):
    from termin.default_assets.render.shader_asset import ShaderAsset
    from termin.materials import parse_shader_text

    path = tmp_path / "Racing.shader"
    path.write_text(_shader_source("float4(0.25)"), encoding="utf-8")
    asset = ShaderAsset.from_file(path)
    previous = asset.program.pinned()
    read = asset._read_file

    def competing_read():
        assert asset.publish_import_ir(parse_shader_text(_shader_source("float4(0.75)")))
        return read()

    monkeypatch.setattr(asset, "_read_file", competing_read)
    assert not asset._load_from_file()
    assert asset.program.version == previous.version + 1
    assert "float4(0.75)" in asset.program.phases[0]["shader"].fragment_source
    assert "float4(0.25)" in previous.phases[0]["shader"].fragment_source


@pytest.mark.parametrize("standalone", [False, True])
def test_shader_reload_recovers_material_after_initial_shader_parse_failure(
    tmp_path: Path, standalone: bool,
) -> None:
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.material_plugin import MaterialImportPlugin
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.materials._materials_native import tc_material_get_all_info

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    plugin = ShaderImportPlugin()

    shader_path = tmp_path / "Recoverable.shader"
    shader_path.write_text("@program Recoverable\n@language slang\n", encoding="utf-8")
    shader_path.with_suffix(".shader.meta").write_text(
        '{"uuid": "recoverable-shader"}\n',
        encoding="utf-8",
    )
    initial_shader = plugin.preload(str(shader_path))
    assert initial_shader is not None
    rm.register_file(initial_shader)
    assert rm.get_shader("Recoverable") is None

    material_path = tmp_path / "Recoverable.material"
    material_path.write_text(
        '{"uuid": "recoverable-material", "shader": "Recoverable", '
        '"shader_uuid": "recoverable-shader"}\n',
        encoding="utf-8",
    )
    if standalone:
        material_asset = MaterialAsset.from_file(material_path, name="RecoverableMaterial")
        rm.register_material_asset("RecoverableMaterial", material_asset)
        assert material_asset.material.phase_count == 0
    else:
        assert rm.register_file(MaterialImportPlugin().preload(str(material_path)))
        material_asset = rm.get_material_asset_by_uuid("recoverable-material")
        assert material_asset.material is None
        assert not material_asset.is_loaded and not material_asset.cached_data.is_loaded
    material = material_asset.cached_data
    version = material.version
    assert version == int(standalone)
    info = next(item for item in tc_material_get_all_info() if item["uuid"] == material_asset.uuid)
    assert info["phase_count"] == 0 and info["version"] == version

    shader_path.write_text(
        _shader_source("float4(0.0, 1.0, 0.0, 1.0)").replace(
            "@program HotReload",
            "@program Recoverable",
        ),
        encoding="utf-8",
    )
    recovered_shader = plugin.preload(str(shader_path))
    assert recovered_shader is not None
    assert rm.reload_file(recovered_shader)

    program = rm.get_shader("Recoverable")
    assert program is not None
    assert program.uuid == "recoverable-shader"
    assert material_asset.material is material
    assert material.phase_count == 1 and material.version == version + 1
    assert material.default_phase().shader.is_valid
    assert material.shader_program_uuid == program.uuid
    assert material.shader_program_version == program.version


def test_shader_asset_round_trips_and_applies_matrix_defaults(tmp_path: Path) -> None:
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.geombase import Mat44f

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()

    shader_path = tmp_path / "HotReload.shader"
    shader_path.write_text(
        _shader_source(
            "float4(1.0, 1.0, 1.0, 1.0)",
            "@property Mat4 u_transform\n"
            "@property Vec2 u_texel_size = Vec2(0.25, 0.5)",
        ),
        encoding="utf-8",
    )
    shader_path.with_suffix(".shader.meta").write_text(
        '{"uuid": "typed-default-shader"}\n',
        encoding="utf-8",
    )

    result = ShaderImportPlugin().preload(str(shader_path))
    assert result is not None
    rm.register_file(result)

    program = rm.get_shader("HotReload")
    assert program is not None
    properties = {prop["name"]: prop for prop in program.properties}
    assert properties["u_transform"]["default"] == (
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    )
    assert properties["u_texel_size"]["default"] == (0.25, 0.5)

    material_path = tmp_path / "HotReload.material"
    material_path.write_text(
        '{"uuid": "typed-default-material", "shader": "HotReload", '
        '"shader_uuid": "typed-default-shader"}\n',
        encoding="utf-8",
    )
    material = MaterialAsset.from_file(material_path, name="TypedDefaultMaterial").material
    assert material is not None
    uniforms = material.default_phase().uniforms

    matrix = uniforms["u_transform"]
    assert isinstance(matrix, Mat44f)
    for column in range(4):
        for row in range(4):
            assert matrix[column, row] == (1.0 if column == row else 0.0)
    assert uniforms["u_texel_size"] == (0.25, 0.5)


def test_shader_update_reselects_encoding_aware_symbolic_default(
    tmp_path: Path,
) -> None:
    from termin.default_assets.render.material_asset import MaterialAsset
    from termin.default_assets.render.shader_asset import ShaderAsset, update_material_shader
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.materials import parse_shader_text

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    srgb_asset = ShaderAsset(
        parse_shader_text(
            _shader_source(
                "float4(1.0, 1.0, 1.0, 1.0)",
                '@property Texture2D u_albedo = "white" encoding(srgb)',
            )
        ),
        name="HotReload",
        uuid="hot-reload-srgb",
    )
    rm.register_shader_asset("HotReload", srgb_asset)
    material_path = tmp_path / "HotReload.material"
    material_path.write_text(
        '{"uuid": "hot-reload-encoding-material", "shader": "HotReload", '
        '"shader_uuid": "hot-reload-srgb"}\n',
        encoding="utf-8",
    )
    material = MaterialAsset.from_file(material_path, name="HotReload").material
    assert material is not None
    previous_phase_count = material.phase_count
    previous_texture_uuid = material.textures["u_albedo"].uuid
    previous_program_uuid = material.shader_program_uuid

    linear_asset = ShaderAsset(
        parse_shader_text(
            _shader_source(
                "float4(1.0, 1.0, 1.0, 1.0)",
                '@property Texture2D u_albedo = "white" encoding(linear)',
            )
        ),
        name="HotReloadLinear",
        uuid="hot-reload-linear",
    )
    assert linear_asset.program is not None

    update_material_shader(
        material,
        linear_asset.program,
        "HotReloadLinear",
        "hot-reload-linear",
    )

    assert material.phase_count == previous_phase_count
    assert material.textures["u_albedo"].uuid != previous_texture_uuid
    assert material.textures["u_albedo"].name == "__white_1x1__"
    assert material.shader_program_uuid != previous_program_uuid
    assert material.shader_program_uuid == "hot-reload-linear"
    assert material.shader_program_version == linear_asset.program.version


def test_shader_asset_releases_program_without_invalidating_live_handles(tmp_path: Path) -> None:
    import termin.graphics
    from termin.default_assets.render.shader_plugin import ShaderImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager

    DefaultResourceManager._reset_for_testing()
    rm = DefaultResourceManager.instance()
    shader_path = tmp_path / "Lifetime.shader"
    shader_path.write_text(_shader_source("float4(1.0, 1.0, 1.0, 1.0)"), encoding="utf-8")
    shader_path.with_suffix(".shader.meta").write_text(
        '{"uuid": "shader-lifetime-program"}\n', encoding="utf-8"
    )

    result = ShaderImportPlugin().preload(str(shader_path))
    assert result is not None
    rm.register_file(result)
    external = rm.get_shader("Lifetime")
    assert external is not None and external.is_valid
    retained = external.pinned()

    removed = rm.unregister_runtime_asset_by_uuid("shader", external.uuid)
    assert removed is not None
    assert removed.cached_data is None
    assert not removed.ensure_loaded() and not removed.reload()
    assert external.is_valid
    assert not termin.graphics.TcShaderProgram.find("shader-lifetime-program").is_valid

    shader_path.write_text(_shader_source("float4(0.25)"), encoding="utf-8")
    assert rm.register_file(result)
    replacement = rm.get_shader("Lifetime")
    assert replacement is not None and not replacement._same_record(external)
    assert "float4(0.25)" in replacement.find_phase("opaque")["shader"].fragment_source
    assert external.version == retained.version
    assert "float4(1.0, 1.0, 1.0, 1.0)" in external.find_phase("opaque")["shader"].fragment_source

    rm.clear_runtime_state()
    assert not termin.graphics.TcShaderProgram.find("shader-lifetime-program").is_valid
    del removed
    del external
    gc.collect()
    assert retained.is_valid
    assert "float4(1.0, 1.0, 1.0, 1.0)" in retained.find_phase("opaque")["shader"].fragment_source


def test_shader_catalog_coordinates_initial_load_and_cancels_prepared_reload(tmp_path: Path, monkeypatch) -> None:
    from concurrent.futures import ThreadPoolExecutor
    from threading import Event
    from uuid import uuid4

    from termin.default_assets.render.resource_loading import LoadStatus, request
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin_assets import PreLoadResult, set_resource_manager_factory

    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    path = tmp_path / "Coordinated.shader"
    uuid = str(uuid4())
    path.write_text(_shader_source("float4(0.25)"), encoding="utf-8")
    spec = PreLoadResult(resource_type="shader", path=str(path), content=None, uuid=uuid, spec_data={"uuid": uuid})
    try:
        assert manager.register_file(spec)
        asset = manager.get_shader_asset("Coordinated")
        record = asset.cached_data
        assert record.version == 1 and not asset.is_loaded
        prepared, release = Event(), Event()
        versions = []
        prepare_load = asset.prepare_load

        def prepare(context, catalog):
            versions.append(context.expected_version)
            publish = prepare_load(context, catalog)
            prepared.set()
            assert release.wait(10)
            return publish

        monkeypatch.setattr(asset, "prepare_load", prepare)
        with ThreadPoolExecutor(1) as pool:
            loading = pool.submit(manager.get_shader_by_uuid, uuid)
            try:
                assert prepared.wait(5)
                pending = request(asset)
                assert pending.status == LoadStatus.PENDING
                assert record.version == 1 and not asset.is_loaded
                assert asset.data is None and asset.program is None and not asset.ensure_loaded()
                assert versions == [1]
            finally:
                release.set()
            assert loading.result(timeout=5) is record
            assert pending.wait() == LoadStatus.LOADED
            assert asset.program is record and record.version == 2
            previous = record.pinned()
            path.write_text(_shader_source("float4(0.75)"), encoding="utf-8")
            prepared.clear()
            release.clear()
            reloading = pool.submit(manager.reload_file, spec)
            try:
                assert prepared.wait(5)
                pending = request(asset, reload=True)
                assert pending.status == LoadStatus.PENDING
                assert asset.program is record and record.version == previous.version
                assert versions == [1, 2]
                set_resource_manager_factory(None)
                assert pending.status == LoadStatus.CANCELLED
                assert not asset.reload()
            finally:
                release.set()
            assert not reloading.result(timeout=5)
        assert asset.is_loaded and asset.version == 0
        assert record.version == previous.version
        assert "float4(0.25)" in record.find_phase("opaque")["shader"].fragment_source
        set_resource_manager_factory(lambda: manager)
        assert manager.reload_file(spec)
        assert record.version == previous.version + 1 and asset.version == 1
        assert "float4(0.75)" in record.find_phase("opaque")["shader"].fragment_source
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def test_shader_refresh_uses_uuid_with_ambiguous_material_names() -> None:
    from types import SimpleNamespace
    from uuid import uuid4

    from termin.default_assets.render.pipeline_dependencies import sync_loaded_material_shader_version
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.materials import TcMaterial

    manager = DefaultResourceManager()
    materials = []
    for dependency in ("program-a", "program-a", "program-b"):
        material = TcMaterial.create("Shared", str(uuid4()))
        material.shader_name = "Same shader name"
        material.set_shader_program_dependency(dependency, 1)
        manager.register_material("Shared", material)
        materials.append(material)
    sync_loaded_material_shader_version(manager, "Same shader name", SimpleNamespace(uuid="program-a", version=3))
    assert [material.shader_program_version for material in materials] == [3, 3, 1]
    manager.clear_runtime_state()
